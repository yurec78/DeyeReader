# Changelog

Усі помітні зміни проєкту **DeyeReader** фіксуються тут.

Формат наближений до [Keep a Changelog](https://keepachangelog.com/uk/1.1.0/).  
Версії — [Semantic Versioning](https://semver.org/lang/uk/): `MAJOR.MINOR.PATCH`.

English: [CHANGELOG.md](CHANGELOG.md)

---

## [1.0.0] — 2026-12-15

Базова модель контролера: dual MCP, InterCAN + NPB, MQTT-дашборд, документація й корпус.

### Added

- Прошивка ESP32-S3 (N16R8): два MCP2515 на спільному SPI
  - **MCP1 CS10** — InterCAN 250 kbit/s (RJ45 піни 1/2)
  - **MCP2 CS9** — NPB-1200 250 kbit/s (CN71), окрема шина
  - кварц модулів **8 MHz**; CS8 утримується HIGH
- Декод InterCAN: U/I, SOC/SOH, temps, MOS, mode/fault/cycles/balance, energy kWh, лічильники захистів, FW/SN/HW
- Підтримка до **2 packs**; адресація з кадрів base `0x150` (без хибного перемикання від `0x110`)
- Wake комірок `0x18A2FF80` (`00`…`03`) → **C01…C16**; відсікання службових mid-кадрів
- Знак струму для UI/MQTT: **+ = заряд**, **− = розряд** (інверсія сирого InterCAN)
- MQTT: `deye/battery/status`, `deye/charger/cmd`, `deye/charger/settings`
- Керування NPB (poll + ON/OFF / крива) і **guards** без «магічного» auto-charge
- Dashboard (`dashboard/`): FastAPI + MQTT → UI :8788
- Документація UA/EN: install v1.0.0, hardware, intercan, mqtt, case
- Схема підключення [`docs/ref/wiring.svg`](docs/ref/wiring.svg)
- Корпус для 3D-друку [`case/`](case/) (STL / 3MF / SolidCraft `.sc`)
- `secrets.h.example`, `.gitignore` без секретів і артефактів `.pio`

### Notes

- **PCS CAN 500k** — поза scope; окремий проєкт `DeyePcsReader`
- Upload-порт за замовчуванням у docs: **COM8** (`CDC_ON_BOOT=0`)

---

## Unreleased

_Зміни після 1.0.0 з’являться тут перед наступним тегом._
