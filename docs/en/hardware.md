# Hardware

Full install: [install.md](install.md) · wiring: [../ref/wiring.svg](../ref/wiring.svg) · enclosure: [case.md](case.md)

## Buses

| Bus | Connector | Signals | Bitrate | Role |
|-----|-----------|---------|---------|------|
| **InterCAN** | IN / OUT RJ45 | pins **1 / 2** | **250 kbps** | Pack U/I/SOC, cells, status |
| **NPB** | Mean Well NPB-1200 CN71 | CANH / CANL | **250 kbps** | Charger (separate bus) |

Two MCP2515 modules share one SPI bus with different CS lines. Fit a **120 Ω** terminator at each bus end.

## ESP32-S3 (N16R8) → MCP2515

| Signal | GPIO |
|--------|------|
| SCK | 12 |
| MISO | 13 |
| MOSI | 11 |
| CS InterCAN (MCP1) | **10** |
| CS NPB (MCP2) | **9** |
| CS8 (no module) | hold **HIGH** |
| MCP VCC | 3.3 V |

MCP2515 crystal: **8 MHz** (`autowp-mcp2515`).

## Build / flash

Upload port: **COM8** (CH343 UART). In `platformio.ini`: `ARDUINO_USB_CDC_ON_BOOT=0`.

```bash
pio run -t upload -e esp32-s3-devkitc-1 --upload-port COM8
pio device monitor -b 115200
```

Close the Serial Monitor before upload if the port is busy.
