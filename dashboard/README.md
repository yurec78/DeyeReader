# Deye dashboard (Ubuntu)

MQTT → FastAPI → браузер.

Повна установка системи: [../docs/uk/install.md](../docs/uk/install.md) (EN: [../docs/en/install.md](../docs/en/install.md)).

```bash
cd ~/deye-dashboard
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
# systemd:
sudo cp deye-dashboard.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now deye-dashboard
```

- UI: http://192.168.1.80:8788
- MQTT topic: `deye/battery/status`
- Pins: `fastapi==0.115.6`, `uvicorn[standard]==0.32.1`, `paho-mqtt==2.1.0`
