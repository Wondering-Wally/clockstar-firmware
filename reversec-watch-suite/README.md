# Reversec Watch Suite (Artemis Watch & Clockstar 2.0)

Unified defensive RF & BLE healthcare security assessment firmware for **CircuitMess Artemis Watch** (`eFuse PID=0x0003`) and **Clockstar 2.0** (`eFuse PID=0x0008`).

## Features

1. **`RF + Med BLE` (Standalone Passive Monitor & Auditor)**
   - **BLE Healthcare Security Audit:** Passively detects Bluetooth SIG medical services — Glucose (`0x1808`), Health Thermometer (`0x1809`), Heart Rate (`0x180D`), Blood Pressure (`0x1810`), Weight Scale (`0x181D`), CGM (`0x181F`), Pulse Oximeter (`0x1822`) — and flags passive posture risks (`STATIC_MAC`, `CONNECTABLE`, `CLEAR_NAME`, `CLEAR_DATA`).
   - **Wi-Fi & BLE Defensive Detection:** Promiscuous 2.4 GHz Wi-Fi (ch 1–13) deauth/disassoc flood & evil-twin downgrade detection, plus BLE spam & AirTag/Tile/SmartTag tracker detection.
   - **PSRAM `.pcap` Capture:** Records raw 802.11 management frames (`DLT_IEEE802_11`) into 2 MB PSRAM.

2. **`nRF Sniffer` (USB-Host BLE Link-Layer Sniffer + iPhone Portal)**
   - Connects to an external nRF52840 dongle running **Nordic nRF Sniffer for Bluetooth LE** via a powered 5V USB-C OTG adapter.
   - Parses Nordic UART SLIP packets into a `DLT_NORDIC_BLE` (272) `.pcap` buffer in PSRAM for Wireshark SMP/ATT/GATT inspection.
   - Simultaneously hosts the `Reversec-RF` Wi-Fi AP so an iPhone can monitor live packet counts and download `reversec-capture.pcap`.

3. **`iPhone Portal` (Local WPA2 Web UI)**
   - SSID: `Reversec-RF` / Password: `reversec-rf` / URL: `http://192.168.4.1`
   - Mobile Safari dashboard with live BLE Healthcare Audit table, RF alerts, and one-tap `.pcap` download.

4. **`nRF DFU Flash` (Portable nRF52840 Firmware Flasher)**
   - Mounts the 2 MB `/fwlib` SPIFFS partition (holding `butterfly-v1.1` and `nrf-sniffer-5`) and flashes attached nRF52840 dongles over Nordic USB Serial DFU (`0x1915:0x521F`).

## Controls

- **UP / DOWN:** Navigate menu or cycle RF views.
- **SELECT:** Launch selected mode (or toggle buzzer `MUTE` / `BEEP` in RF Monitor; starts muted).
- **ALT (short):** Return to launcher (reboots cleanly out of USB-Host modes).
- **ALT (hold ~2s):** Clean Power Off (`DISPOFF`/`SLPIN` + backlight hold + `PWDN` / `ALT`-wake sleep). Tap **ALT** to wake back up.

## Build & Flash

```bash
. /home/ubuntu/esp/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
```

Flash merged binary to `0x0` (and optional `/fwlib` SPIFFS image to `0x1F0000`):

```bash
esptool.py --chip esp32s3 -p /dev/cu.usbmodem1101 write_flash 0x0 reversec-watch-suite.bin
```
