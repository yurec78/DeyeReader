# Документація DeyeReader (українською)

ESP32-S3 + два MCP2515: **InterCAN** (батарея) і **NPB** (зарядка), MQTT-дашборд.  
Реліз: **[1.0.0](../../CHANGELOG.uk.md)** — зміни версій у [CHANGELOG.uk.md](../../CHANGELOG.uk.md) · [EN](../../CHANGELOG.md).

| Документ | Зміст |
|----------|--------|
| [install.md](install.md) | **Єдина інструкція** встановлення (v1.0.0) + схема |
| [case.md](case.md) | Корпус для 3D-друку (`case/`) |
| [hardware.md](hardware.md) | Шини, піни, кварц |
| [intercan.md](intercan.md) | Шпаргалка ID, wake, packs, комірки |
| [mqtt-dashboard.md](mqtt-dashboard.md) | Топіки, secrets, сервіс UI |
| [steampunk-stattya.md](steampunk-stattya.md) | Стимпанк-нарис про проєкт |

Англійською: [../en/](../en/)  
Схема: [../ref/wiring.svg](../ref/wiring.svg)  
Корпус: [`case/`](../../case/)  
Таблиця адрес (xlsx): [../ref/InterCAN_parameters_address_table.xlsx](../ref/InterCAN_parameters_address_table.xlsx)

Орієнтир BMS: [Psynosaur/esphome-deye-bms](https://github.com/Psynosaur/esphome-deye-bms).  
**PCS CAN (500k)** — окремий проєкт `DeyePcsReader`, сюди не змішуємо.
