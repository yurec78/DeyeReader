# MQTT and dashboard

## Secrets

1. Copy [`include/secrets.h.example`](../../include/secrets.h.example) → `include/secrets.h`.
2. Fill in Wi‑Fi and MQTT (`MQTT_HOST`, optional user/pass).
3. `secrets.h` is gitignored — do not commit it.

## Topics

| Topic | Direction | Purpose |
|-------|-----------|---------|
| `deye/battery/status` | ESP → broker | JSON packs + charger status (retain) |
| `deye/charger/cmd` | UI → ESP | `on` / `off` |
| `deye/charger/settings` | UI → ESP | guards / curve (JSON) |

Status publish ≈ every **2.5 s**. Default broker: `192.168.1.80:1883`.

## Dashboard

Code: [`dashboard/`](../../dashboard/).

On Ubuntu:

```bash
cd ~/deye-dashboard   # or copy dashboard/ from this repo
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
sudo cp deye-dashboard.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now deye-dashboard
```

UI: **http://192.168.1.80:8788**
