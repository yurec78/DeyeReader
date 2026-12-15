# Інструкція встановлення DeyeReader

| Поле | Значення |
|------|----------|
| **Версія документа** | **1.0.0** |
| **Дата** | 2026-12-15 |
| **Модель контролера** | ESP32-S3 N16R8 + 2× MCP2515 (8 MHz) |
| **Scope** | InterCAN 250k + NPB 250k + MQTT dashboard |

English: [../en/install.md](../en/install.md)  
Схема: [../ref/wiring.svg](../ref/wiring.svg)

---

## 0. Версії залежностей (зафіксовані)

| Компонент | Версія / примітка |
|-----------|-------------------|
| PlatformIO Core | ≥ 6.1 (рекомендовано актуальний stable) |
| platform `espressif32` | з `platformio.ini` (Arduino-ESP32) |
| board | `esp32-s3-devkitc-1`, flash 16MB, OPI PSRAM |
| `autowp-mcp2515` | `^1.2.1` |
| `PubSubClient` | `^2.8` |
| `ArduinoJson` | `^7.0.0` |
| Python (dashboard) | ≥ 3.10 |
| `fastapi` | `0.115.6` |
| `uvicorn[standard]` | `0.32.1` |
| `paho-mqtt` | `2.1.0` |
| Mosquitto | будь-який 2.x на LAN (типово `:1883`) |

Зміна мажорної версії цього документа (`1.x` → `2.0`) — якщо ламаються піни, топіки MQTT або формат `secrets.h`.

---

## 1. Апаратне підключення

![Схема підключення DeyeReader](../ref/wiring.svg)

### Коротка таблиця

| Сигнал | ESP32-S3 | Куди |
|--------|----------|------|
| SCK | GPIO **12** | MCP1 + MCP2 |
| MISO | GPIO **13** | MCP1 + MCP2 |
| MOSI | GPIO **11** | MCP1 + MCP2 |
| CS InterCAN | GPIO **10** | MCP1 |
| CS NPB | GPIO **9** | MCP2 |
| CS unused | GPIO **8** | підтягнути / тримати HIGH у прошивці |
| VCC / GND | 3V3 / GND | обидва MCP |
| InterCAN | MCP1 CANH/L | RJ45 батареї **піни 1/2**, 250 kbit/s |
| NPB | MCP2 CANH/L | CN71 зарядки, **окрема** шина 250 kbit/s |

Обов’язково: jumper **120 Ω** на кінці кожної шини. Кварц MCP — **8 MHz**.

Корпус під 3D-друк (STL / 3MF / SolidCraft): [case.md](case.md) · файли в [`case/`](../../case/).

Деталі пінів: [hardware.md](hardware.md).

---

## 2. Прошивка ESP

### 2.1. Інструменти

1. Встановіть [PlatformIO](https://platformio.org/) (IDE або CLI).
2. Відкрийте каталог проєкту `DeyeReader`.
3. Підключіть плату USB (CH343) — типово **COM8**.

### 2.2. Secrets

```bash
cp include/secrets.h.example include/secrets.h
```

Заповніть `WIFI_SSID`, `WIFI_PASSWORD`, `MQTT_HOST` (і user/pass за потреби).  
Файл `secrets.h` **не** комітити.

### 2.3. Збірка і upload

```bash
pio run -e esp32-s3-devkitc-1
pio run -t upload -e esp32-s3-devkitc-1 --upload-port COM8
pio device monitor -b 115200
```

Перед upload закрийте Serial Monitor, якщо порт зайнятий.  
У `platformio.ini`: `ARDUINO_USB_CDC_ON_BOOT=0` (UART0, не USB-CDC).

Очікувано в логу: Wi‑Fi OK, MQTT connect, `MCP1 InterCAN OK`, трафік packs / NPB.

---

## 3. MQTT broker (Ubuntu / LAN)

На хості дашборду (типово `192.168.1.80`):

```bash
sudo apt update
sudo apt install -y mosquitto mosquitto-clients
sudo systemctl enable --now mosquitto
```

Перевірка з ПК у тій же мережі:

```bash
mosquitto_sub -h 192.168.1.80 -t 'deye/#' -v
```

Топіки: [mqtt-dashboard.md](mqtt-dashboard.md).

---

## 4. Dashboard

Код у репо: [`dashboard/`](../../dashboard/).

```bash
# на Ubuntu
mkdir -p ~/deye-dashboard
cp -r /path/to/DeyeReader/dashboard/* ~/deye-dashboard/
cd ~/deye-dashboard
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
```

У `deye-dashboard.service` замініть `YOUR_USER` у `User=`, `WorkingDirectory=` та `ExecStart=`, потім:

```bash
sudo cp deye-dashboard.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now deye-dashboard
sudo systemctl status deye-dashboard
```

UI: **http://192.168.1.80:8788**

---

## 5. Чеклист приймання

- [ ] Обидва MCP на 3V3, CS10 / CS9 різні, кварц 8 MHz
- [ ] InterCAN на RJ45 1/2; NPB на CN71 — **не** одна шина
- [ ] Термінатори 120 Ω
- [ ] `secrets.h` з правильним MQTT host
- [ ] Serial: RX InterCAN > 0, packs present
- [ ] MQTT: JSON у `deye/battery/status`
- [ ] UI відкривається, ON/OFF зарядки (якщо NPB підключено)

---

## Історія документа

| Версія | Дата | Зміни |
|--------|------|--------|
| 1.0.0 | 2026-12-15 | Перша єдина інструкція: dual MCP, MQTT, dashboard, схема SVG |
