# Clockstar 2.0 — Reversec Passive Wi-Fi / BLE Defensive Monitor

Strictly **passive receive-only** ESP-IDF v5.2 firmware for **CircuitMess Clockstar 2.0 (ESP32-S3)** styled with the **Reversec** palette (`#1C0728`, `#2A1635`, `#911EF0`, `#A653FF`, `#E6D2FF`, `#B6F528`).

## Defensive Detections (Zero RF Transmission)
- **Wi-Fi Deauth / Disassoc Flood:** Promiscuous management-frame monitor hopping 2.4 GHz channels 1–13; alerts when deauth/disassoc rate hits `>= 8/s`.
- **Rogue / Evil-Twin AP Downgrade:** Flags when a known protected SSID appears on a second BSSID advertising open (no privacy) capability.
- **BLE Spam Flood:** Passive NimBLE observer (`passive = 1`) alerting on high advertisement floods (`>= 45/s`) or Apple Continuity spam bursts (`>= 18/s`).
- **BLE Tracker Presence:** Identifies Apple FindMy/AirTag (`0x004C` type `0x12`), Tile (`0xFEED`), and Samsung SmartTag (`0xFD5A`) advertisements with RSSI.

## Watch Controls
- **UP / DOWN:** Cycle views (`DASHBOARD`, `WIFI`, `BLE`, `ALERTS LOG`)
- **SELECT:** Toggle piezo buzzer mute (GPIO 11)
- **ALT:** Clear counters and alert log

## Build & Test
```bash
# Host unit tests
cd rf-defensive-monitor/host-tools
gcc -Wall -Wextra -Werror -I../main test_rf_detectors.c ../main/rf_detectors.c -o /tmp/test_rf_detectors && /tmp/test_rf_detectors

# ESP32-S3 build + merged binary
source ~/esp/esp-idf/export.sh
cd rf-defensive-monitor
idf.py set-target esp32s3 && idf.py build
esptool.py --chip esp32s3 merge_bin -o build/clockstar2-reversec-rf-monitor.bin \
  --flash_mode dio --flash_freq 80m --flash_size 4MB \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0x10000 build/clockstar2-rf-defensive-monitor.bin
```
