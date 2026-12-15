# DeyeReader documentation (English)

ESP32-S3 + dual MCP2515: **InterCAN** (battery) and **NPB** (charger), MQTT dashboard.  
Release: **[1.0.0](../../CHANGELOG.md)** — see [CHANGELOG.md](../../CHANGELOG.md) · [UK](../../CHANGELOG.uk.md).

| Document | Contents |
|----------|----------|
| [install.md](install.md) | **Unified install guide** (v1.0.0) + wiring |
| [case.md](case.md) | 3D-printed enclosure (`case/`) |
| [hardware.md](hardware.md) | Buses, pins, crystal |
| [intercan.md](intercan.md) | ID cheat sheet, wake, packs, cells |
| [mqtt-dashboard.md](mqtt-dashboard.md) | Topics, secrets, UI service |

Ukrainian: [../uk/](../uk/)  
Wiring: [../ref/wiring.svg](../ref/wiring.svg)  
Enclosure: [`case/`](../../case/)  
Address table (xlsx): [../ref/InterCAN_parameters_address_table.xlsx](../ref/InterCAN_parameters_address_table.xlsx)

BMS reference: [Psynosaur/esphome-deye-bms](https://github.com/Psynosaur/esphome-deye-bms).  
**PCS CAN (500k)** lives in sibling project `DeyePcsReader` — not mixed here.
