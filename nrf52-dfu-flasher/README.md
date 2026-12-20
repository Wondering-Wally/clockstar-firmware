# Clockstar 2.0 — Reversec nRF52840 USB-Host DFU Flasher

Custom ESP-IDF v5.2 firmware that turns a **CircuitMess Clockstar 2.0 (ESP32-S3)** into a portable **USB-Host firmware library and Nordic USB Serial DFU flasher** for external nRF52840 dongles (such as the WHAD ButteRFly dongle), styled with the **Reversec** color palette (`#1C0728`, `#2A1635`, `#911EF0`, `#A653FF`, `#E6D2FF`, `#B6F528`).

## Features
- **Safe PC-flashing mode at boot:** USB stays in native ESP32-S3 USB Serial/JTAG mode on boot so `esptool` can always flash or restore stock firmware. USB-OTG Host mode starts only on demand (USB Host Probe or Flash) and exits cleanly via `ALT` reboot.
- **On-watch Firmware Library (`/fwlib`):** Dedicated **2.5 MB SPIFFS** partition (`0x180000`, size `0x280000`) storing multiple Nordic DFU packages (`.dat` + `.bin` + `manifest.txt`).
- **Reversec-branded 128×128 ST7735S TFT UI + 4 buttons + RGB LED:**
  - `UP` (GPIO 40) / `DOWN` (GPIO 38): navigate packages
  - `SELECT` (GPIO 39): open package / confirm flash / start USB Host Probe
  - `ALT` (GPIO 37): back / cancel / reboot out of USB Host mode
- **Nordic USB Serial DFU Host (`nordic_dfu.c` + `slip.c` + `usb_dfu_host.c`):**
  - Recognizes Nordic DFU (`0x1915:0x521F` / `0x520F`) and WHAD ButteRFly app mode (`0xC0FF:0xEEEE`, prompting to press the dongle reset button).
  - Full SLIP framing, CRC32 verification, MTU negotiation, command object (`.dat`) + paged data object (`.bin`) flashing with live TFT progress bar and RGB LED status.
- **Hardware Power Note:** Clockstar 2.0's USB-C port does not output 5V VBUS to power an external dongle through a passive adapter; use a **USB-C OTG Y-splitter with 5V power injection** when attaching the nRF52840 stick.

## Build (ESP-IDF v5.2.x)
```bash
source ~/esp/esp-idf/export.sh
cd nrf52-dfu-flasher
idf.py set-target esp32s3
idf.py build
esptool.py --chip esp32s3 merge_bin -o build/clockstar2-reversec-dfu.bin \
  --flash_mode dio --flash_freq 80m --flash_size 4MB \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0x10000 build/clockstar2-nrf52-dfu-flasher.bin
```

## Run Host Unit Tests (SLIP + CRC32 + Mock nRF52840 DFU Bootloader)
```bash
cd nrf52-dfu-flasher/host-tools
gcc -Wall -Wextra -Werror -I../main test_nordic_dfu.c ../main/slip.c ../main/nordic_dfu.c -o /tmp/test_nordic_dfu
/tmp/test_nordic_dfu
```

## Flash Watch & Sync nRF52840 Firmware Library (macOS / Linux)
```bash
# 1. Flash the merged Clockstar 2.0 DFU Flasher firmware
python3 host-tools/clockstar_fwlib.py flash-watch -p /dev/cu.usbmodem101 build/clockstar2-reversec-dfu.bin

# 2. Stage Nordic DFU .zip files and build the 2.5MB SPIFFS library image
python3 host-tools/clockstar_fwlib.py stage ./my-nrf52-zips ./staged_fwlib
python3 host-tools/clockstar_fwlib.py build-spiffs ./staged_fwlib ./fwlib.bin

# 3. Flash ONLY the firmware library partition (0x180000)
python3 host-tools/clockstar_fwlib.py flash-library -p /dev/cu.usbmodem101 ./fwlib.bin

# 4. Restore stock Clockstar 2.0 firmware anytime
python3 host-tools/clockstar_fwlib.py restore-stock -p /dev/cu.usbmodem101 ~/clockstar-fw-library/v2-esp32s3/00-stock-backup.bin
```
