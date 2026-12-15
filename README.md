# DeyeReader

ESP32-S3 + dual **MCP2515**: read Deye battery over **InterCAN** and control **NPB-1200** on a separate CAN. MQTT → dashboard.

**Version:** [1.0.0](CHANGELOG.md) · [CHANGELOG](CHANGELOG.md) · [UK](CHANGELOG.uk.md)  
**Українською:** [README.uk.md](README.uk.md)  
**Docs:** [docs/en/](docs/en/) · [docs/uk/](docs/uk/)

**Scope:** InterCAN 250k + NPB 250k + MQTT.  
**PCS CAN (500k)** — sibling project [`../DeyePcsReader`](../DeyePcsReader).

BMS reference: [Psynosaur/esphome-deye-bms](https://github.com/Psynosaur/esphome-deye-bms).

## Buses / pins

| Module | Bus | CS | Connector |
|--------|-----|----|-----------|
| MCP1 | InterCAN **250k** | **GPIO 10** | RJ45 IN/OUT **1/2** |
| MCP2 | NPB **250k** | **GPIO 9** | CN71 CANH/CANL |

SPI: SCK 12, MISO 13, MOSI 11. MCP crystal: **8 MHz**. Hold CS8 HIGH. 120 Ω terminator.

## Firmware features

- Pack U/I, SOC/SOH, min/max cell, temps, MOS, current limits
- Mode / fault / cycles / balance / MOS flags
- **C01…C16** after wake `0x18A2FF80` (`00`…`03`)
- Energy kWh, protection counters, FW / SN / HW
- NPB poll + MQTT cmd/settings (no magic auto-charge)

## Installation

Unified guide (document **v1.0.0**): **[docs/en/install.md](docs/en/install.md)**  
Wiring diagram: **[docs/ref/wiring.svg](docs/ref/wiring.svg)** · UK: [docs/uk/install.md](docs/uk/install.md)  
3D enclosure: **[case/](case/)** · docs [docs/en/case.md](docs/en/case.md)

Short path:

1. Wire per diagram (CS10 InterCAN, CS9 NPB, SPI 11/12/13, 8 MHz crystal).
2. Copy `include/secrets.h.example` → `include/secrets.h`.
3. `pio run -t upload -e esp32-s3-devkitc-1 --upload-port COM8`
4. Mosquitto + [`dashboard/`](dashboard/) → http://192.168.1.80:8788

Also: [docs/en/intercan.md](docs/en/intercan.md), [docs/en/mqtt-dashboard.md](docs/en/mqtt-dashboard.md).
