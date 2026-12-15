# Changelog

All notable changes to **DeyeReader** are documented in this file.

Format inspired by [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).  
Versioning follows [Semantic Versioning](https://semver.org/): `MAJOR.MINOR.PATCH`.

Українською: [CHANGELOG.uk.md](CHANGELOG.uk.md)

---

## [1.0.0] — 2026-12-15

Base controller model: dual MCP, InterCAN + NPB, MQTT dashboard, docs, and enclosure.

### Added

- ESP32-S3 (N16R8) firmware with two MCP2515 on shared SPI
  - **MCP1 CS10** — InterCAN 250 kbit/s (RJ45 pins 1/2)
  - **MCP2 CS9** — NPB-1200 250 kbit/s (CN71), separate bus
  - modules use **8 MHz** crystal; CS8 held HIGH
- InterCAN decode: U/I, SOC/SOH, temps, MOS, mode/fault/cycles/balance, energy kWh, protection counters, FW/SN/HW
- Up to **2 packs**; addressing learned from base `0x150` only (no false flip from `0x110`)
- Cell wake `0x18A2FF80` (`00`…`03`) → **C01…C16**; service mid-frames ignored
- UI/MQTT current sign: **+ = charge**, **− = discharge** (inverted from raw InterCAN)
- MQTT topics: `deye/battery/status`, `deye/charger/cmd`, `deye/charger/settings`
- NPB control (poll + ON/OFF / curve) and **guards** without magic auto-charge
- Dashboard (`dashboard/`): FastAPI + MQTT → UI :8788
- Docs UA/EN: install v1.0.0, hardware, intercan, mqtt, case
- Wiring diagram [`docs/ref/wiring.svg`](docs/ref/wiring.svg)
- 3D enclosure [`case/`](case/) (STL / 3MF / SolidCraft `.sc`)
- `secrets.h.example`, `.gitignore` excluding secrets and `.pio` artifacts

### Notes

- **PCS CAN 500k** is out of scope — sibling project `DeyePcsReader`
- Default upload port in docs: **COM8** (`CDC_ON_BOOT=0`)

---

## Unreleased

_Post-1.0.0 changes will be listed here before the next tag._
