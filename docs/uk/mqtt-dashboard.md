# MQTT і дашборд

## Secrets

1. Скопіюйте [`include/secrets.h.example`](../../include/secrets.h.example) → `include/secrets.h`.
2. Заповніть Wi‑Fi і MQTT (`MQTT_HOST`, опційно user/pass).
3. `secrets.h` у `.gitignore` — не комітити.

## Топіки

| Топік | Напрямок | Призначення |
|-------|----------|-------------|
| `deye/battery/status` | ESP → broker | JSON статус packs + charger (retain) |
| `deye/charger/cmd` | UI → ESP | `on` / `off` |
| `deye/charger/settings` | UI → ESP | guards / крива (JSON) |

Публікація статусу ≈ кожні **2.5 с**. Broker за замовчуванням: `192.168.1.80:1883`.

## Dashboard

Код: [`dashboard/`](../../dashboard/).

На Ubuntu:

```bash
cd ~/deye-dashboard   # або скопіюйте з репо dashboard/
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
sudo cp deye-dashboard.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now deye-dashboard
```

UI: **http://192.168.1.80:8788**
