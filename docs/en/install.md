# DeyeReader installation guide

| Field | Value |
|-------|--------|
| **Document version** | **1.0.0** |
| **Date** | 2026-12-15 |
| **Controller model** | ESP32-S3 N16R8 + 2× MCP2515 (8 MHz) |
| **Scope** | InterCAN 250k + NPB 250k + MQTT dashboard |

Ukrainian: [../uk/install.md](../uk/install.md)  
Wiring: [../ref/wiring.svg](../ref/wiring.svg)

---

## 0. Pinned dependency versions

| Component | Version / note |
|-----------|----------------|
| PlatformIO Core | ≥ 6.1 (current stable recommended) |
| platform `espressif32` | from `platformio.ini` (Arduino-ESP32) |
| board | `esp32-s3-devkitc-1`, 16MB flash, OPI PSRAM |
| `autowp-mcp2515` | `^1.2.1` |
| `PubSubClient` | `^2.8` |
| `ArduinoJson` | `^7.0.0` |
| Python (dashboard) | ≥ 3.10 |
| `fastapi` | `0.115.6` |
| `uvicorn[standard]` | `0.32.1` |
| `paho-mqtt` | `2.1.0` |
| Mosquitto | any 2.x on LAN (typically `:1883`) |

Bump this document’s major version (`1.x` → `2.0`) if pins, MQTT topics, or `secrets.h` layout break compatibility.

---

## 1. Hardware wiring

![DeyeReader wiring diagram](../ref/wiring.svg)

### Quick pin map

| Signal | ESP32-S3 | Goes to |
|--------|----------|---------|
| SCK | GPIO **12** | MCP1 + MCP2 |
| MISO | GPIO **13** | MCP1 + MCP2 |
| MOSI | GPIO **11** | MCP1 + MCP2 |
| CS InterCAN | GPIO **10** | MCP1 |
| CS NPB | GPIO **9** | MCP2 |
| CS unused | GPIO **8** | hold HIGH in firmware |
| VCC / GND | 3V3 / GND | both MCP modules |
| InterCAN | MCP1 CANH/L | battery RJ45 pins **1/2**, 250 kbit/s |
| NPB | MCP2 CANH/L | charger CN71, **separate** bus 250 kbit/s |

Required: **120 Ω** terminator at each bus end. MCP crystal: **8 MHz**.

3D-printed enclosure (STL / 3MF / SolidCraft): [case.md](case.md) · files in [`case/`](../../case/).

Pin details: [hardware.md](hardware.md).

---

## 2. ESP firmware

### 2.1. Tools

1. Install [PlatformIO](https://platformio.org/) (IDE or CLI).
2. Open the `DeyeReader` project folder.
3. Connect USB (CH343) — typically **COM8**.

### 2.2. Secrets

```bash
cp include/secrets.h.example include/secrets.h
```

Fill `WIFI_SSID`, `WIFI_PASSWORD`, `MQTT_HOST` (and user/pass if needed).  
Do **not** commit `secrets.h`.

### 2.3. Build and upload

```bash
pio run -e esp32-s3-devkitc-1
pio run -t upload -e esp32-s3-devkitc-1 --upload-port COM8
pio device monitor -b 115200
```

Close Serial Monitor before upload if the port is busy.  
`platformio.ini` uses `ARDUINO_USB_CDC_ON_BOOT=0` (UART0, not USB-CDC).

Expect in log: Wi‑Fi OK, MQTT connect, `MCP1 InterCAN OK`, pack / NPB traffic.

---

## 3. MQTT broker (Ubuntu / LAN)

On the dashboard host (typically `192.168.1.80`):

```bash
sudo apt update
sudo apt install -y mosquitto mosquitto-clients
sudo systemctl enable --now mosquitto
```

Check from another PC on the LAN:

```bash
mosquitto_sub -h 192.168.1.80 -t 'deye/#' -v
```

Topics: [mqtt-dashboard.md](mqtt-dashboard.md).

---

## 4. Dashboard

Repo code: [`dashboard/`](../../dashboard/).

```bash
# on Ubuntu
mkdir -p ~/deye-dashboard
cp -r /path/to/DeyeReader/dashboard/* ~/deye-dashboard/
cd ~/deye-dashboard
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
```

In `deye-dashboard.service`, replace `YOUR_USER` in `User=`, `WorkingDirectory=`, and `ExecStart=`, then:

```bash
sudo cp deye-dashboard.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now deye-dashboard
sudo systemctl status deye-dashboard
```

UI: **http://192.168.1.80:8788**

---

## 5. Acceptance checklist

- [ ] Both MCP on 3V3, distinct CS10 / CS9, 8 MHz crystals
- [ ] InterCAN on RJ45 1/2; NPB on CN71 — **not** the same bus
- [ ] 120 Ω terminators fitted
- [ ] `secrets.h` points at the correct MQTT host
- [ ] Serial: InterCAN RX > 0, packs present
- [ ] MQTT: JSON on `deye/battery/status`
- [ ] UI loads; charger ON/OFF works (if NPB is wired)

---

## Document history

| Version | Date | Changes |
|---------|------|---------|
| 1.0.0 | 2026-12-15 | First unified guide: dual MCP, MQTT, dashboard, SVG wiring |
