# Test output

These files are the unedited measurements behind the article, apart from removed chip serial numbers and duplicate status lines. Files ending `qspi_flash_write_probe` come from the tool in this repository. The others come from an earlier version of the same test, which used fixed delays.

## Reading the earlier files

Each entry gives the page address, when the reset was sent, the status register over time, and the bits reading 1.

- `SR1 03@202 00@208` means the status register read `03` (busy) at 202 µs and `00` (ready) at 208 µs after the program command ended.
- `/4`, `/6`, `/16` and `/64` are SPI clock dividers; each page was read at more than one speed.
- `sent 0->1` or `sent FF over 00` counts the bits sent as 1 over 0. `sent 1->0` or `sent 00 over FF` is the reverse. `unsent` bits were not part of the command.
- `page_erase` files erased each page separately. `sector_erase` files used one blank 4 KB sector.
