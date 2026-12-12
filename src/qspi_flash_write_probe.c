// qspi_flash_write_probe: how does this board's QSPI flash chip carry out a page program?
//
// For the Raspberry Pi Pico (RP2040), Pico 2 (RP2350) and compatible boards. Runs entirely from
// RAM, so the program already in flash is not replaced. Open the USB serial port and type:
//   INFO    chip ID, size and a map of blank sectors (read-only)
//   TEST    run the test in the highest blank 4 KB sector of the upper half of the chip
//
// TEST uses 16 pages. Each page first gets 128 bytes of 00 and 128 bytes of FF. A second program
// then sends 128 bytes starting at offset 124: 4 x FF over the 00s, and 124 x 00 over the FFs. On
// 14 of the pages a software reset (66h 99h) interrupts that second program at a different moment.
// Reading back shows the page as it was part-way through:
//   - bytes 0 to 123 hold 00 and are NOT sent. If any of their bits read 1, the chip had erased
//     them inside the program operation.
//   - bytes 124 to 127 show whether programming FF over 00 leaves 00 (the result is old AND new)
//     or gives FF (the new value replaces the old).
// Cost: two programs per page and one sector erase. The sector is left blank.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#if PICO_RP2040
#include "hardware/structs/ssi.h"
#include "hardware/structs/io_qspi.h"
#else
#include "hardware/structs/qmi.h"
#endif
#if !PICO_NO_FLASH
#error "Build as no_flash (see CMakeLists.txt): the code must not run from the chip under test"
#endif

#define PAGE 256u
#define SECTOR 4096u
#define KEEP0 124u                                 // unsent bytes holding 00
#define OVER 4u                                    // FF sent over 00
#define LONG 128u                                  // bytes in the interrupted program

// ---- SPI access. The flash is taken out of XIP mode once, at start-up, and left in SPI mode.

#if PICO_RP2040
static void cs(bool high) {
    hw_write_masked(&io_qspi_hw->io[1].ctrl,
        (high ? IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_VALUE_HIGH : IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_VALUE_LOW)
            << IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_LSB,
        IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_BITS);
}
// tx NULL sends zeros, rx NULL discards. Interrupts must be off: the receive FIFO holds 16 bytes.
static void xfer(const uint8_t *tx, uint8_t *rx, size_t n) {
    size_t txr = n, rxr = n;
    while (txr || rxr) {
        uint32_t f = ssi_hw->sr;
        if ((f & SSI_SR_TFNF_BITS) && txr && rxr - txr < 14) { ssi_hw->dr0 = tx ? *tx++ : 0; --txr; }
        if ((f & SSI_SR_RFNE_BITS) && rxr) { uint8_t b = (uint8_t)ssi_hw->dr0; if (rx) *rx++ = b; --rxr; }
    }
}
#else
static void cs(bool high) {
    if (high) hw_clear_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS0N_BITS);
    else hw_set_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS0N_BITS);
}
static void xfer(const uint8_t *tx, uint8_t *rx, size_t n) {
    size_t txr = n, rxr = n;
    while (txr || rxr) {
        uint32_t f = qmi_hw->direct_csr;
        if (!(f & QMI_DIRECT_CSR_TXFULL_BITS) && txr) { qmi_hw->direct_tx = tx ? *tx++ : 0; --txr; }
        if (!(f & QMI_DIRECT_CSR_RXEMPTY_BITS) && rxr) { uint8_t b = (uint8_t)qmi_hw->direct_rx; if (rx) *rx++ = b; --rxr; }
    }
}
#endif

static void spi_start(void) {
    rom_connect_internal_flash_fn connect = (rom_connect_internal_flash_fn)rom_func_lookup(ROM_FUNC_CONNECT_INTERNAL_FLASH);
    rom_flash_exit_xip_fn exit_xip = (rom_flash_exit_xip_fn)rom_func_lookup(ROM_FUNC_FLASH_EXIT_XIP);
    uint32_t s = save_and_disable_interrupts();
    connect(); exit_xip();
#if !PICO_RP2040
    hw_set_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_EN_BITS);
#endif
    restore_interrupts(s);
}

static void command(const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx) {
    uint32_t s = save_and_disable_interrupts();
    cs(0); xfer(tx, NULL, ntx); if (nrx) xfer(NULL, rx, nrx); cs(1);
    restore_interrupts(s);
}
static void op(uint8_t opcode) { command(&opcode, 1, NULL, 0); }
static uint8_t status(void) { uint8_t c = 0x05, v; command(&c, 1, &v, 1); return v; }

static void read_page(uint32_t a, uint8_t *d) {
    const uint8_t h[4] = {0x03, (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a};
    command(h, 4, d, PAGE);
}

// Wait for the write-in-progress bit to clear; false after ms milliseconds
static bool wait_idle(uint32_t ms) {
    absolute_time_t end = make_timeout_time_ms(ms);
    while (status() & 1) if (time_reached(end)) return false;
    return true;
}

// Program len bytes at a. If cut_us is not 0, reset the chip that long after the command ends.
// Returns the time from the end of the command until the chip is ready, in microseconds.
static uint32_t program(uint32_t a, const uint8_t *d, size_t len, uint32_t cut_us) {
    const uint8_t h[4] = {0x02, (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a};
    const uint8_t r1 = 0x66, r2 = 0x99;
    op(0x06);                                                       // write enable
    uint32_t s = save_and_disable_interrupts();
    cs(0); xfer(h, NULL, 4); xfer(d, NULL, len); cs(1);
    uint32_t t0 = timer_hw->timerawl;
    if (cut_us) {
        while (timer_hw->timerawl - t0 < cut_us) tight_loop_contents();
        cs(0); xfer(&r1, NULL, 1); cs(1);
        cs(0); xfer(&r2, NULL, 1); cs(1);
        while (timer_hw->timerawl - t0 < cut_us + 1000) tight_loop_contents();   // reset recovery time
    }
    while ((status() & 1) && timer_hw->timerawl - t0 < 50000) tight_loop_contents();
    uint32_t dt = timer_hw->timerawl - t0;
    restore_interrupts(s);
    return dt;
}

// ---- Chip information

static uint8_t id[3];
static uint32_t size;                              // bytes, 0 if the ID is not understood

static void read_id(void) {
    const uint8_t c = 0x9F;
    command(&c, 1, id, 3);
    size = id[2] >= 0x12 && id[2] <= 0x18 ? 1u << id[2] : 0;        // 256 KB to 16 MB
}

static bool blank(uint32_t sector) {
    uint8_t b[PAGE];
    for (uint32_t p = 0; p < SECTOR; p += PAGE) {
        read_page(sector + p, b);
        for (unsigned i = 0; i < PAGE; i++) if (b[i] != 0xFF) return false;
    }
    return true;
}

static void print_id(void) {
    const char *who = "see the JEDEC maker list";
    if (id[0] == 0xEF) who = "Winbond";
    if (id[0] == 0xC8) who = "GigaDevice";
    if (id[0] == 0x68) who = "BYTe / Boya";
    if (id[0] == 0x85) who = "Puya";
    printf("JEDEC ID %02X %02X %02X (%s), %lu KB\n", id[0], id[1], id[2], who, (unsigned long)(size >> 10));
}

static void info(void) {
    print_id();
    printf("Map, one character per 4 KB sector: . blank, # holds data\n");
    for (uint32_t s = 0; s < size; s += SECTOR) {
        if (!(s % (64 * SECTOR))) printf("%06lX ", (unsigned long)s);
        putchar(blank(s) ? '.' : '#');
        if (s % (64 * SECTOR) == 63 * SECTOR) putchar('\n');
    }
    printf("END\n");
}

// ---- The test

typedef struct { uint32_t over, new0, keep0, keep1; } ones_t;      // bits reading 1 in each group

static ones_t count(uint32_t p, uint32_t len) {
    uint8_t b[PAGE];
    ones_t n = {0};
    read_page(p, b);
    for (uint32_t i = 0; i < PAGE; i++) {
        uint32_t k = (uint32_t)__builtin_popcount(b[i]);
        if (i < KEEP0) n.keep0 += k;
        else if (i < KEEP0 + OVER) n.over += k;
        else if (i < KEEP0 + len) n.new0 += k;
        else n.keep1 += k;
    }
    return n;
}

static bool prepare(uint32_t p) {                                   // 128 x 00, 128 x FF
    uint8_t w[PAGE], r[PAGE];
    memset(w, 0x00, 128); memset(w + 128, 0xFF, 128);
    program(p, w, PAGE, 0);
    read_page(p, r);
    return !memcmp(w, r, PAGE);
}

static void test(void) {
    print_id();
    if (!size) { printf("Chip size not recognised; not testing.\nEND\n"); return; }
    uint32_t sect = size;
    do sect -= SECTOR; while (sect > size / 2 && !blank(sect));
    if (!blank(sect)) { printf("No blank sector in the upper half of the chip; not testing.\nSee README.md for how to free one.\nEND\n"); return; }
    printf("Testing in blank sector %06lX\n", (unsigned long)sect);

    static uint8_t sent[LONG];
    memset(sent, 0x00, sizeof sent); memset(sent, 0xFF, OVER);
    for (uint32_t i = 0; i < 16; i++)
        if (!prepare(sect + i * PAGE)) { printf("Could not write the starting pattern (write protected?).\nEND\n"); return; }

    uint32_t t8 = program(sect + KEEP0, sent, 8, 0);
    uint32_t tl = program(sect + PAGE + KEEP0, sent, LONG, 0);
    ones_t done = count(sect + PAGE, LONG);
    printf("Uninterrupted: 8 bytes take %lu us, %u bytes take %lu us\n\n", (unsigned long)t8, LONG, (unsigned long)tl);
    printf("| Reset after (us) | Sent FF over 00: reading 1 (of 32) | Sent 00 over FF: reading 1 (of 992) | Not sent, holding 00: reading 1 (of 992) |\n"
           "|---|---|---|---|\n");
    uint32_t most = 0, partway = 0, moved = 0;
    for (uint32_t k = 1; k < 15; k++) {
        uint32_t p = sect + (k + 1) * PAGE, us = (tl * k + 7) / 15;
        if (!us) us = 1;
        program(p + KEEP0, sent, LONG, us);
        ones_t n = count(p, LONG);
        printf("| %lu | %lu | %lu | %lu |\n", (unsigned long)us, (unsigned long)n.over, (unsigned long)n.new0, (unsigned long)n.keep0);
        if (n.keep0 > most) most = n.keep0;
        if (n.new0 && n.new0 < (LONG - OVER) * 8) partway++;         // started but not finished
        moved += 32 - n.keep1;
    }
    printf("| not reset | %lu | %lu | %lu |\n\n", (unsigned long)done.over, (unsigned long)done.new0, (unsigned long)done.keep0);

    if (done.new0) printf("The uninterrupted write did not complete as expected.\n");
    printf("Programming FF over 00: %s\n", done.over == 0 ? "the byte stays 00 (result is old AND new)"
           : done.over == 32 ? "the byte becomes FF (new value replaces old)" : "mixed result");
    if (most) printf("Bytes not sent: ERASED AND WRITTEN BACK during the write (up to %lu of 992 bits read 1).\n"
                     "  Every program operation, however short, cycles the whole page.\n", (unsigned long)most);
    else if (partway) printf("Bytes not sent: no change seen (%lu resets landed during the write).\n", (unsigned long)partway);
    else printf("Bytes not sent: inconclusive, no reset landed during the write.\n");
    if (moved) printf("Note: %lu bits of unsent FF changed.\n", (unsigned long)moved);

    const uint8_t e[4] = {0x20, (uint8_t)(sect >> 16), (uint8_t)(sect >> 8), (uint8_t)sect};
    op(0x06); command(e, 4, NULL, 0);
    bool ok = wait_idle(5000) && blank(sect);
    printf("Sector %06lX %s\nEND\n", (unsigned long)sect, ok ? "erased again" : "could NOT be erased");
}

int main(void) {
    stdio_init_all();
    spi_start();
    read_id();
    char line[16];
    unsigned n = 0;
    for (;;) {
        int c = getchar_timeout_us(100000);
        if (c == PICO_ERROR_TIMEOUT) continue;
        if (c != '\r' && c != '\n') { if (n < sizeof line - 1) line[n++] = (char)c; continue; }
        line[n] = 0;
        if (!strcmp(line, "INFO")) info();
        else if (!strcmp(line, "TEST")) test();
        else if (n) printf("qspi_flash_write_probe: type INFO or TEST\n");
        n = 0;
    }
}
