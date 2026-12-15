# Апаратна частина

Повна установка: [install.md](install.md) · схема: [../ref/wiring.svg](../ref/wiring.svg) · корпус: [case.md](case.md)

## Шини

| Шина | Роз’єм | Сигнали | Швидкість | Роль |
|------|--------|---------|-----------|------|
| **InterCAN** | IN / OUT RJ45 | піни **1 / 2** | **250 kbps** | Pack U/I/SOC, комірки, статуси |
| **NPB** | Mean Well NPB-1200 CN71 | CANH / CANL | **250 kbps** | Зарядка (окрема шина) |

Два MCP2515 на одному SPI — різні CS. Jumper **120 Ω** на кінці кожної шини.

## ESP32-S3 (N16R8) → MCP2515

| Сигнал | GPIO |
|--------|------|
| SCK | 12 |
| MISO | 13 |
| MOSI | 11 |
| CS InterCAN (MCP1) | **10** |
| CS NPB (MCP2) | **9** |
| CS8 (немає модуля) | тримати **HIGH** |
| VCC MCP | 3.3 V |

Кварц на модулях MCP2515: **8 MHz** (бібліотека `autowp-mcp2515`).

## Збірка / прошивка

COM порт: **COM8** (CH343 UART). У `platformio.ini`: `ARDUINO_USB_CDC_ON_BOOT=0`.

```bash
pio run -t upload -e esp32-s3-devkitc-1 --upload-port COM8
pio device monitor -b 115200
```

Перед upload закрийте Serial Monitor, якщо порт зайнятий.
