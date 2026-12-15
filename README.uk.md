# DeyeReader

ESP32-S3 + два **MCP2515**: читання батареї Deye по **InterCAN** і керування **NPB-1200** (окрема CAN). MQTT → дашборд.

**Версія:** [1.0.0](CHANGELOG.uk.md) · [CHANGELOG](CHANGELOG.uk.md) · [EN](CHANGELOG.md)  
**English:** [README.md](README.md)  
**Документація:** [docs/uk/](docs/uk/) · [docs/en/](docs/en/)

**Scope:** InterCAN 250k + NPB 250k + MQTT.  
**PCS CAN (500k)** — окремий проєкт [`../DeyePcsReader`](../DeyePcsReader).

Орієнтир BMS: [Psynosaur/esphome-deye-bms](https://github.com/Psynosaur/esphome-deye-bms).

## Шини / піни

| Модуль | Шина | CS | Роз’єм |
|--------|------|----|--------|
| MCP1 | InterCAN **250k** | **GPIO 10** | RJ45 IN/OUT **1/2** |
| MCP2 | NPB **250k** | **GPIO 9** | CN71 CANH/CANL |

SPI: SCK 12, MISO 13, MOSI 11. Кварц MCP: **8 MHz**. CS8 → HIGH. Термінатор 120 Ω.

## Прошивка вміє

- Pack U/I, SOC/SOH, min/max cell, temps, MOS, ліміти струму
- Mode / fault / cycles / balance / MOS flags
- **C01…C16** після wake `0x18A2FF80` (`00`…`03`)
- Energy kWh, лічильники захистів, FW / SN / HW
- NPB poll + cmd/settings через MQTT (без «магічного» auto-charge)

## Встановлення

Єдина інструкція (документ **v1.0.0**): **[docs/uk/install.md](docs/uk/install.md)**  
Схема підключення: **[docs/ref/wiring.svg](docs/ref/wiring.svg)** · EN: [docs/en/install.md](docs/en/install.md)  
Корпус 3D: **[case/](case/)** · опис [docs/uk/case.md](docs/uk/case.md)

Коротко:

1. Зібрати за схемою (CS10 InterCAN, CS9 NPB, SPI 11/12/13, кварц 8 MHz).
2. `include/secrets.h.example` → `include/secrets.h`.
3. `pio run -t upload -e esp32-s3-devkitc-1 --upload-port COM8`
4. Mosquitto + [`dashboard/`](dashboard/) → http://192.168.1.80:8788

Додатково: [docs/uk/intercan.md](docs/uk/intercan.md), [docs/uk/mqtt-dashboard.md](docs/uk/mqtt-dashboard.md).  
Стимпанк-нарис: [docs/uk/steampunk-stattya.md](docs/uk/steampunk-stattya.md).
