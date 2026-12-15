#!/usr/bin/env python3
"""Deye battery dashboard: MQTT subscriber + HTTP/SSE API + charger controls."""

from __future__ import annotations

import asyncio
import json
import os
import threading
import time
from datetime import datetime
from typing import Any
from zoneinfo import ZoneInfo

import paho.mqtt.client as mqtt
from fastapi import FastAPI, Request
from fastapi.responses import FileResponse, JSONResponse, StreamingResponse
from fastapi.staticfiles import StaticFiles

MQTT_HOST = os.environ.get("MQTT_HOST", "127.0.0.1")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
MQTT_TOPIC = os.environ.get("MQTT_TOPIC", "deye/battery/status")
MQTT_CMD_TOPIC = os.environ.get("MQTT_CMD_TOPIC", "deye/charger/cmd")
MQTT_SETTINGS_TOPIC = os.environ.get("MQTT_SETTINGS_TOPIC", "deye/charger/settings")
MQTT_USER = os.environ.get("MQTT_USER", "")
MQTT_PASS = os.environ.get("MQTT_PASS", "")
STALE_SEC = float(os.environ.get("STALE_SEC", "10"))
TZ_NAME = os.environ.get("TZ", "Europe/Kyiv")
SETTINGS_PATH = os.path.join(os.path.dirname(__file__), "settings.json")

STATIC_DIR = os.path.join(os.path.dirname(__file__), "static")

ALLOWED_TIMEZONES = (
    "Europe/Kyiv",
    "Europe/Warsaw",
    "Europe/Berlin",
    "Europe/London",
    "Europe/Paris",
    "Europe/Bucharest",
    "Europe/Athens",
    "UTC",
    "America/New_York",
    "America/Chicago",
    "America/Los_Angeles",
    "Asia/Dubai",
    "Asia/Shanghai",
    "Asia/Tokyo",
    "Australia/Sydney",
)

DEFAULT_SETTINGS: dict[str, Any] = {
    "soc_stop": False,
    "soc_limit": 92,
    "bms_guard": False,
    "cell_max": 3.55,
    "schedule": False,
    "sched_on": "23:00",
    "sched_off": "07:00",
    "timezone": TZ_NAME if TZ_NAME in ALLOWED_TIMEZONES else "Europe/Kyiv",
}


def _valid_timezone(name: str) -> bool:
    if name not in ALLOWED_TIMEZONES:
        return False
    try:
        ZoneInfo(name)
        return True
    except Exception:
        return False

_lock = threading.Lock()
_last_payload: dict[str, Any] | None = None
_last_raw: str = ""
_last_mqtt_ts: float = 0.0
_subscribers: list[asyncio.Queue[str]] = []
_loop: asyncio.AbstractEventLoop | None = None
_mqtt: mqtt.Client | None = None
_settings: dict[str, Any] = dict(DEFAULT_SETTINGS)
_sched_state: str | None = None  # "on" | "off" | None

app = FastAPI(title="Deye Battery Dashboard")


def _load_settings() -> dict[str, Any]:
    out = dict(DEFAULT_SETTINGS)
    try:
        with open(SETTINGS_PATH, "r", encoding="utf-8") as f:
            data = json.load(f)
        if isinstance(data, dict):
            out.update({k: data[k] for k in DEFAULT_SETTINGS if k in data})
    except FileNotFoundError:
        pass
    except Exception as e:
        print(f"settings load fail: {e}", flush=True)
    return out


def _save_settings(s: dict[str, Any]) -> None:
    with open(SETTINGS_PATH, "w", encoding="utf-8") as f:
        json.dump(s, f, ensure_ascii=False, indent=2)


def _esp_settings_payload(s: dict[str, Any]) -> str:
    # soc_limit як int — надійніше для ArduinoJson на ESP
    try:
        soc_lim = int(round(float(s.get("soc_limit", 92))))
    except (TypeError, ValueError):
        soc_lim = 92
    soc_lim = max(50, min(100, soc_lim))
    try:
        cell_max = round(float(s.get("cell_max", 3.55)), 3)
    except (TypeError, ValueError):
        cell_max = 3.55
    return json.dumps(
        {
            "soc_stop": bool(s.get("soc_stop")),
            "soc_limit": soc_lim,
            "bms_guard": bool(s.get("bms_guard")),
            "cell_max": cell_max,
        },
        ensure_ascii=False,
    )


def _snapshot() -> dict[str, Any]:
    with _lock:
        age = (time.time() - _last_mqtt_ts) if _last_mqtt_ts else None
        online = bool(_last_mqtt_ts and age is not None and age <= STALE_SEC)
        return {
            "online": online,
            "age_sec": round(age, 1) if age is not None else None,
            "mqtt_ts": _last_mqtt_ts or None,
            "data": _last_payload,
            "settings": dict(_settings),
        }


def _broadcast(raw: str) -> None:
    if _loop is None:
        return

    def _push() -> None:
        dead: list[asyncio.Queue[str]] = []
        for q in list(_subscribers):
            try:
                q.put_nowait(raw)
            except asyncio.QueueFull:
                dead.append(q)
        for q in dead:
            if q in _subscribers:
                _subscribers.remove(q)

    _loop.call_soon_threadsafe(_push)


def on_connect(client: mqtt.Client, userdata: Any, flags: Any, reason_code: Any, properties: Any = None) -> None:
    print(f"MQTT connected rc={reason_code}, subscribe {MQTT_TOPIC}", flush=True)
    client.subscribe(MQTT_TOPIC)
    # push retained ESP guard settings
    with _lock:
        payload = _esp_settings_payload(_settings)
    client.publish(MQTT_SETTINGS_TOPIC, payload, qos=0, retain=True)


def on_message(client: mqtt.Client, userdata: Any, msg: mqtt.MQTTMessage) -> None:
    global _last_payload, _last_raw, _last_mqtt_ts
    raw = msg.payload.decode("utf-8", errors="replace")
    try:
        payload = json.loads(raw)
    except json.JSONDecodeError:
        print(f"bad JSON on {msg.topic}: {raw[:120]}", flush=True)
        return
    with _lock:
        _last_payload = payload
        _last_raw = raw
        _last_mqtt_ts = time.time()
    snap = json.dumps(_snapshot(), ensure_ascii=False)
    _broadcast(snap)


def start_mqtt() -> None:
    global _mqtt
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="deye-dashboard")
    if MQTT_USER:
        client.username_pw_set(MQTT_USER, MQTT_PASS)
    client.on_connect = on_connect
    client.on_message = on_message
    client.connect(MQTT_HOST, MQTT_PORT, keepalive=30)
    _mqtt = client
    client.loop_start()


def _publish_cmd(payload: str) -> tuple[bool, str]:
    client = _mqtt
    if client is None:
        return False, "mqtt down"
    info = client.publish(MQTT_CMD_TOPIC, payload, qos=0)
    if info.rc != mqtt.MQTT_ERR_SUCCESS:
        return False, f"publish rc={info.rc}"
    return True, payload


def _publish_settings(s: dict[str, Any]) -> tuple[bool, str]:
    client = _mqtt
    if client is None:
        return False, "mqtt down"
    payload = _esp_settings_payload(s)
    info = client.publish(MQTT_SETTINGS_TOPIC, payload, qos=0, retain=True)
    if info.rc != mqtt.MQTT_ERR_SUCCESS:
        return False, f"publish rc={info.rc}"
    return True, payload


def _parse_hhmm(s: str) -> tuple[int, int] | None:
    try:
        parts = str(s).strip().split(":")
        h, m = int(parts[0]), int(parts[1])
        if 0 <= h <= 23 and 0 <= m <= 59:
            return h, m
    except Exception:
        return None
    return None


def _in_schedule(now: datetime, on_s: str, off_s: str) -> bool:
    on_t = _parse_hhmm(on_s)
    off_t = _parse_hhmm(off_s)
    if not on_t or not off_t:
        return False
    mins = now.hour * 60 + now.minute
    on_m = on_t[0] * 60 + on_t[1]
    off_m = off_t[0] * 60 + off_t[1]
    if on_m == off_m:
        return False
    if on_m < off_m:
        return on_m <= mins < off_m
    # overnight window, e.g. 23:00 → 07:00
    return mins >= on_m or mins < off_m


def schedule_loop() -> None:
    global _sched_state
    while True:
        try:
            with _lock:
                s = dict(_settings)
            if s.get("schedule"):
                tz_name = str(s.get("timezone") or TZ_NAME)
                if not _valid_timezone(tz_name):
                    tz_name = "Europe/Kyiv"
                tz = ZoneInfo(tz_name)
                now = datetime.now(tz)
                want_on = _in_schedule(now, str(s.get("sched_on", "23:00")), str(s.get("sched_off", "07:00")))
                want = "on" if want_on else "off"
                if _sched_state != want:
                    ok, detail = _publish_cmd(want)
                    print(f"schedule → {want} ({detail})", flush=True)
                    if ok:
                        _sched_state = want
            else:
                _sched_state = None
        except Exception as e:
            print(f"schedule error: {e}", flush=True)
        time.sleep(20)


@app.on_event("startup")
async def startup() -> None:
    global _loop, _settings
    _settings = _load_settings()
    _loop = asyncio.get_running_loop()
    threading.Thread(target=start_mqtt, name="mqtt", daemon=True).start()
    threading.Thread(target=schedule_loop, name="schedule", daemon=True).start()


@app.get("/api/status")
async def api_status() -> JSONResponse:
    return JSONResponse(_snapshot())


@app.get("/api/charger/settings")
async def api_get_settings() -> JSONResponse:
    with _lock:
        return JSONResponse({"ok": True, "settings": dict(_settings)})


@app.post("/api/charger/settings")
async def api_post_settings(request: Request) -> JSONResponse:
    global _settings, _sched_state
    try:
        body = await request.json()
    except Exception:
        body = {}
    body = body or {}
    with _lock:
        s = dict(_settings)
        if "soc_stop" in body:
            s["soc_stop"] = bool(body["soc_stop"])
        if "bms_guard" in body:
            s["bms_guard"] = bool(body["bms_guard"])
        if "schedule" in body:
            s["schedule"] = bool(body["schedule"])
        if "soc_limit" in body:
            try:
                v = float(body["soc_limit"])
                if 50 <= v <= 100:
                    s["soc_limit"] = int(round(v))
                else:
                    return JSONResponse(
                        {"ok": False, "error": "soc_limit must be 50–100", "settings": dict(_settings)},
                        status_code=400,
                    )
            except (TypeError, ValueError):
                return JSONResponse(
                    {"ok": False, "error": "soc_limit number", "settings": dict(_settings)},
                    status_code=400,
                )
        if "cell_max" in body:
            try:
                v = float(body["cell_max"])
                if 3.40 <= v <= 3.65:
                    s["cell_max"] = v
            except (TypeError, ValueError):
                pass
        if "sched_on" in body and _parse_hhmm(str(body["sched_on"])):
            s["sched_on"] = str(body["sched_on"]).strip()
        if "sched_off" in body and _parse_hhmm(str(body["sched_off"])):
            s["sched_off"] = str(body["sched_off"]).strip()
        if "timezone" in body:
            tz = str(body["timezone"]).strip()
            if _valid_timezone(tz):
                if s.get("timezone") != tz:
                    _sched_state = None  # force re-eval in new TZ
                s["timezone"] = tz
        _settings = s
        _save_settings(s)
        if not s.get("schedule"):
            _sched_state = None
    ok, detail = _publish_settings(s)
    if not ok:
        code = 503 if detail == "mqtt down" else 502
        return JSONResponse({"ok": False, "error": detail, "settings": s}, status_code=code)
    snap = json.dumps(_snapshot(), ensure_ascii=False)
    _broadcast(snap)
    return JSONResponse({"ok": True, "settings": s, "published": detail})


@app.post("/api/charger")
async def api_charger(request: Request) -> JSONResponse:
    try:
        body = await request.json()
    except Exception:
        body = {}
    body = body or {}
    op = str(body.get("op") or body.get("cmd") or "").strip().lower()

    if op in ("on", "off"):
        ok, detail = _publish_cmd(op)
        if not ok:
            code = 503 if detail == "mqtt down" else 502
            return JSONResponse({"ok": False, "error": detail}, status_code=code)
        return JSONResponse({"ok": True, "op": op, "topic": MQTT_CMD_TOPIC})

    if op in ("curve", "curve_lfp", "lfp"):
        try:
            cc = float(body.get("cc", 18.0))
            cv = float(body.get("cv", 56.0))
            fv = float(body.get("fv", 54.4))
            tc = float(body.get("tc", 1.8))
        except (TypeError, ValueError):
            return JSONResponse({"ok": False, "error": "cc/cv/fv/tc number"}, status_code=400)
        if not (1.0 <= cc <= 18.0 and 42.0 <= cv <= 58.0 and 42.0 <= fv <= 58.0 and 0.5 <= tc <= 5.0):
            return JSONResponse({"ok": False, "error": "range CC1-18 CV/FV42-58 TC0.5-5"}, status_code=400)
        if fv > cv:
            return JSONResponse({"ok": False, "error": "FV must be <= CV"}, status_code=400)
        payload = f"curve {cc:.2f} {cv:.2f} {fv:.2f} {tc:.2f}"
        ok, detail = _publish_cmd(payload)
        if not ok:
            code = 503 if detail == "mqtt down" else 502
            return JSONResponse({"ok": False, "error": detail}, status_code=code)
        return JSONResponse(
            {
                "ok": True,
                "op": "curve",
                "cc": cc,
                "cv": cv,
                "fv": fv,
                "tc": tc,
                "topic": MQTT_CMD_TOPIC,
                "payload": payload,
                "note": "2-stage = DIP SW1 ON на панелі NPB (CAN не перемикає)",
            }
        )

    return JSONResponse({"ok": False, "error": "op on|off|curve"}, status_code=400)


@app.get("/api/stream")
async def api_stream() -> StreamingResponse:
    q: asyncio.Queue[str] = asyncio.Queue(maxsize=8)
    _subscribers.append(q)

    async def gen():
        try:
            yield f"data: {json.dumps(_snapshot(), ensure_ascii=False)}\n\n"
            while True:
                try:
                    item = await asyncio.wait_for(q.get(), timeout=2.0)
                    yield f"data: {item}\n\n"
                except asyncio.TimeoutError:
                    yield f"data: {json.dumps(_snapshot(), ensure_ascii=False)}\n\n"
        finally:
            if q in _subscribers:
                _subscribers.remove(q)

    return StreamingResponse(gen(), media_type="text/event-stream")


@app.get("/")
async def index() -> FileResponse:
    return FileResponse(os.path.join(STATIC_DIR, "index.html"))


app.mount("/static", StaticFiles(directory=STATIC_DIR), name="static")
