**English** | [中文](README.zh-CN.md)

# How QSPI flash page writes work on Raspberry Pi Pico (RP2040, RP2350) and compatible boards

Raspberry Pi's own Pico (RP2040) and Pico 2 (RP2350) boards use Winbond QSPI flash chips; compatible boards from other makers use a range of chips. All the chips we tested store data correctly when used as their datasheets describe, but they do not all write a page in the same way. On the Winbond and GigaDevice chips, a write changes only the bytes sent. On the BYTe BY25Q16AW, every write erases the whole 256-byte page and writes it back, regardless of how many or few bytes the command contains, and the datasheet does not mention it. A companion wear test on one BYTe chip, [by25q16aw-flash-wear](https://github.com/NickRHill/by25q16aw-flash-wear), found that each write uses about a sixth as much of the page's endurance as a full erase-and-write cycle. Here you will find the measurements, design advice that works on all three chips, and a small program that tests your own board.

## Who needs to know

This matters only to firmware that writes to flash regularly at run time.

- **You can ignore it** if flash only holds your program, or settings that change now and then.
- **Read on** if you log data to flash, add small records to a partly filled page, design wear levelling, or must keep earlier data safe when power is lost.

## The chips

We tested three chips, and from here on each goes by a short name.

| Short name | Full part | JEDEC ID | Tested on |
|---|---|---|---|
| **Winbond** | Winbond W25Q16 | `EF 40 15` | 1 Raspberry Pi Pico |
| **GD** | GigaDevice GD25Q32 | `C8 40 16` | 1 Pico 2 compatible board |
| **BYTe** | BYTe Semiconductor BY25Q16AW | `68 10 15` | 2 Pico compatible boards |

The short names mean these parts only. Other chips from the same makers may behave differently.

## Measured behaviour

We began by timing ordinary writes (the page program command, `02h`), left to finish normally, and by writing `FF` over bytes that already held `00`.

| | Winbond | GD | BYTe |
|---|---|---|---|
| Time to write 8 bytes | 0.02 ms | 0.02 to 0.03 ms | 1.82 to 1.90 ms |
| Time to write 128 bytes | 0.18 ms | 0.13 ms | 1.77 to 1.85 ms |
| Writing `FF` over `00` | stays `00` | stays `00` | becomes `FF` |

The BYTe chip takes about as long to write 8 bytes as 128, which suggests that it works on a whole page each time, regardless of how many or few bytes the command contains. To find out what happens during that time, we interrupted writes part-way through and read back what the page held at that moment.

Each test page started with 128 bytes of `00` followed by 128 bytes of `FF`. A second write then sent a few bytes in the middle of the page, and a software reset (`66h`, `99h`) stopped it after a chosen delay. The bytes that were not sent show what else the chip does during the operation.

All three chips accept the reset command during a write, and this proved very useful. It stops the operation at a precisely chosen moment, so we could see each stage without building hardware to interrupt the power supply. It also lets anyone repeat the test with nothing more than a USB cable.

This is what we found on the BYTe chip during an 8-byte write. Each number is how many of the 992 bits that held 0, and were not part of the write, read back as 1.

| Reset after | Board 1 | Board 2 | State of the page |
|---|---|---|---|
| 0.10 ms | 0 | 0 | original contents |
| 0.15 ms | – | 1 | erase starting |
| 0.20 ms | 722 | 822 | erasing |
| 0.25 ms | – | 990 | almost blank |
| 0.30 ms | 992 | 992 | blank |
| 0.50 ms | 992 | 992 | blank |
| 0.55 ms | – | 424 | contents being written back |
| 0.60 ms | 0 | 0 | new contents in place |
| 0.90 ms | 0 | 0 | new contents in place |

As expected, the Winbond and GD chips never turned a 0 into a 1. The full output is in `data/`.

The BYTe chip's sequence (read the page, erase it, write it back) is like that of a page-write EEPROM; we call the erase in the middle the write's erase step. The sequence keeps the datasheet's promise that bytes not sent are unaffected once the operation has finished.

## Endurance accounting

On a chip that erases the page during every write, the number of writes matters as well as the number of erase commands.

The BYTe datasheet gives "Typical 10k Program-Erase cycles on any sector". It does not say how several writes between two erase commands should be counted. The usual assumption is that filling a page in small steps and then erasing it once costs one cycle. On the BYTe chip, though, every step puts the page through the write's erase step:

| How a 256-byte page is filled | Writes | Erase commands | Erase steps in writes | Wear, in full cycles (one chip) |
|---|---|---|---|---|
| one write of 256 bytes | 1 | 1 | 1 | 1 |
| 16 writes of 16 bytes | 16 | 1 | 16 | about 3.4 |
| 128 writes of 2 bytes | 128 | 1 | 128 | about 21 |

**A wear test has since measured this on one BYTe chip** ([by25q16aw-flash-wear](https://github.com/NickRHill/by25q16aw-flash-wear)). A write used about a sixth as much of the page's endurance as a full erase-and-write cycle, whether it carried 2 bytes or 256, and an erase command about five times as much as a write. The last column of the table comes from those figures.

For a log, that changes the budget a great deal. Filling a page 2 bytes at a time costs about 21 cycles per fill (15 to 28), so 10,000 cycles last roughly 470 fills. If every write counted as a full cycle they would last only 78 fills (10,000 ÷ 128), and if only erase commands counted, 10,000.

These figures come from one chip, cycled quickly, so allow a margin. Guidance from the manufacturer would still be very welcome, and we will add it here.

## Power loss during a write

On the BYTe chip the whole page is briefly erased during each write, partly or fully, from about 0.1 to 0.6 ms after the command.

If the write is cut short in that window, records written to the page earlier can be lost along with the new one. The chance is small for occasional writes, but firmware that must never lose committed data should keep a second copy of it in another page. We interrupted writes with a reset command; a falling supply may behave differently.

## Overwriting without an erase

The chips seem to use two different kinds of memory cell, and they behave differently when a byte is written twice. This affects how portable firmware that logs data to flash at run time needs to work.

- **Winbond and GD:** bits can only go from 1 to 0, so the result is old AND new. Many logging schemes rely on this.
- **BYTe:** the new value replaces the old, as a side effect of the write's erase step. The cell design probably needs that step in order to rewrite the page. That step is much shorter than an erase command, so it is not a substitute for one: an occasional bit may stay at 0, or reach 1 only marginally. In the wear test such bits became more common as the page wore, from almost none on fresh pages to 4.7% after a million full cycles. Erasing then writing never produced an error.

Writing to a byte that already holds data goes beyond what the datasheets describe. The BYTe datasheet describes writing only to "previously erased (FFh) memory locations", and the GD datasheet does not mention the case. Firmware that erases before writing again gets the same result on all three chips.

The Pico SDK's `flash_range_program()` writes whole 256-byte pages. Filling the unused part with `FF` to append a record works on the Winbond and GD chips, but on the BYTe chip it nearly always replaces the page's earlier records with `FF`.

## Portable design advice

These rules work on all three chips.

1. **Write each page once per erase where you can.** Collect records in RAM and write a full page. This costs one cycle on any of the three chips.
2. **Keep committed data out of the page being written.** If you must append small records, keep a second copy of earlier records in another page, so a power cut during an append cannot lose both.
3. **Erase before you write again.** Do not rely on AND behaviour, or on overwriting.
4. **Never pad with `FF` over existing data.**
5. **Budget for 10,000 cycles** unless your firmware reads the JEDEC ID and knows the chip's rating. On the BYTe chip, count writes as well as erases: about six writes used as much endurance as one full cycle.
6. **Consider an EEPROM or FRAM** for small values that change often.

## Test your own board

`qspi_flash_write_probe` runs from RAM on an RP2040 or RP2350 board and reports how its flash chip behaves.

Ready-built files are in `uf2/`: use `qspi_flash_write_probe-pico.uf2` for RP2040 boards and `qspi_flash_write_probe-pico2.uf2` for RP2350 boards. To build it yourself:

```sh
export PICO_SDK_PATH=/path/to/pico-sdk
cmake -S . -B build -DPICO_BOARD=pico      # or pico2
cmake --build build
```

1. Hold BOOTSEL while connecting the board, then copy the `.uf2` file to the drive that appears. It loads into RAM and does not replace the program in flash.
2. Open the board's USB serial port in a terminal.
3. Type `INFO` for the chip ID and a map of blank sectors. This only reads.
4. Type `TEST` to run the test. It uses one blank 4 KB sector in the upper half of the chip, costs that sector one erase and two writes per page, and leaves it blank.

If the tool finds no blank sector, erase one that holds nothing you need, for example with `picotool erase -r 101E0000 101E1000` on a 2 MB board in BOOTSEL mode. That permanently deletes the 4 KB at that address.

The program measures the chip's write time first, then spreads 14 resets across it. The write time alone is a good clue: on the BYTe chip, writing 8 bytes takes almost as long as writing 128.

## Limits of these results

These are measurements of a few boards, not a specification.

- We tested two boards with the BYTe chip and one each with the GD and Winbond chips, at room temperature and the boards' own 3.3 V supply. Other batches and parts may differ.
- Chips were identified by JEDEC ID, and on one BYTe board and the GD board by the package marking too.
- The Pico 2's own chip, which its datasheet gives as a Winbond W25Q32RV, was not tested.
- No endurance test was done on these boards. A separate test wore out two sectors of one BYTe chip ([by25q16aw-flash-wear](https://github.com/NickRHill/by25q16aw-flash-wear)); nothing in it shows the chip falling short of its rating.

## Contributing results

Results from other boards are welcome, especially for chips not listed here. Please include the complete output of `TEST`, the board's name and the chip's package marking. Corrections and clarification from chip and board makers are equally welcome.

## Licence

The program, text and data are released under the MIT licence; see `LICENSE`. `pico_sdk_import.cmake` comes from the Raspberry Pi Pico SDK and carries its own BSD licence.

## References

Every source cited above is listed here, with the companion wear test.

- Raspberry Pi, [Pico datasheet](https://datasheets.raspberrypi.com/pico/pico-datasheet.pdf) (flash: Winbond W25Q16JV) and [Pico 2 datasheet](https://datasheets.raspberrypi.com/pico/pico-2-datasheet.pdf) (flash: Winbond W25Q32RV).
- BYTe Semiconductor, BY25Q16AW datasheet, Rev 2.0: https://www.byte-semi.com/wp-content/uploads/BY25Q16AW.pdf (features list; section 7.4.1, Page Program).
- GigaDevice, GD25Q32E datasheet, Rev 1.3 (section 7.13, Page Program).
- [by25q16aw-flash-wear](https://github.com/NickRHill/by25q16aw-flash-wear): the companion wear test of the BY25Q16AW, with its plan, firmware, data and analysis.
- ESP8266 Arduino core, discussion of Puya flash, which also differs from the AND assumption: https://github.com/esp8266/Arduino/issues/5493
