#!/usr/bin/env python3
# Smart Watering telemetry receiver
# ESP32 POST -> https/ http junspace.cloud/watering/telemetry -> Caddy -> 127.0.0.1:8182
# Write: /var/www/junspace/watering/latest.json + history.jsonl (served by Caddy static)
import json
import os
import time
import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DATA_DIR = "/var/www/junspace/watering"
LATEST = os.path.join(DATA_DIR, "latest.json")
HISTORY = os.path.join(DATA_DIR, "history.jsonl")
CMD = os.path.join(DATA_DIR, "cmd.json")
MAX_HISTORY = 5000  # ~41 jam @30s atau ~8 hari @5m
VALID_MODES = ("auto", "on", "off")

# Kalibrasi yang boleh disetel dari dashboard. (min, max) = batas wajar.
CAL_SPEC = {
    "tfull":  (0.5, 21.0),      # cm, jarak sensor->air saat penuh
    "tempty": (1.0, 22.0),      # cm, jarak sensor->air saat pompa kehabisan isapan
    "tarea":  (10.0, 5000.0),   # cm2, luas penampang tangki (panjang x lebar)
    "sdry":   (500.0, 4095.0),  # raw ADC probe di udara kering
    "swet":   (0.0, 4000.0),    # raw ADC probe dicelup air
    "potl":   (0.0, 200.0),     # liter, volume media pot
    "dose":   (200.0, 120000.0),# ms, total waktu pompa nyala per siraman
}
DEFAULT_CAL = {"tfull": 3.9, "tempty": 11.9, "tarea": 154.0,
               "sdry": 3500.0, "swet": 600.0, "potl": 0.0, "dose": 1200.0}

# Status poll terakhir dari ESP32 (in-memory, reset kalau service restart).
# Dipakai untuk membedakan "ESP mati/WiFi putus" vs "receiver yang bermasalah".
LAST_POLL = {"ts": None, "ip": None, "n": 0}

def save(payload):
    os.makedirs(DATA_DIR, exist_ok=True)
    payload["server_ts"] = round(time.time(), 1)
    payload["server_time"] = datetime.datetime.now().astimezone().isoformat(timespec="seconds")
    with open(LATEST, "w") as f:
        json.dump(payload, f)
    with open(HISTORY, "a") as f:
        f.write(json.dumps(payload) + "\n")
    # rotasi: potong paling tua kalau melebihi kapasitas
    try:
        lines = open(HISTORY).readlines()
        if len(lines) > MAX_HISTORY:
            with open(HISTORY, "w") as f:
                f.writelines(lines[-MAX_HISTORY:])
    except Exception:
        pass

def load_cmd():
    """Perintah terakhir. `seq` naik tiap perubahan supaya ESP32 tidak mengulang aksi."""
    try:
        with open(CMD) as f:
            d = json.load(f)
        if not isinstance(d, dict) or d.get("mode") not in VALID_MODES:
            raise ValueError("bad cmd")
        d["seq"] = int(d.get("seq", 0))
        d.pop("mute", None)   # field lama, fitur mute sudah dihapus dari firmware & dashboard
        return d
    except Exception:
        return {"mode": "auto", "seq": 0, "ts": 0}

def set_cmd(mode, off_drive=None, buz_pol=None):
    d = load_cmd()
    d["mode"] = mode
    d["seq"] = int(d.get("seq", 0)) + 1
    d["ts"] = round(time.time(), 1)
    if off_drive in ("high", "float"):
        d["off_drive"] = off_drive
    if buz_pol in ("low", "high"):
        d["buz_pol"] = buz_pol
    os.makedirs(DATA_DIR, exist_ok=True)
    with open(CMD, "w") as f:
        # compact: parser ESP32 mencari pola "mode":"..." tanpa spasi
        json.dump(d, f, separators=(",", ":"))
    return d

def buz_test():
    """Minta ESP32 membunyikan buzzer 3x untuk cek hardware.
    Counter `btest` dinaikkan; firmware hanya bereaksi saat nilainya berubah,
    jadi klik berulang tetap memicu tes baru tanpa mengubah mode pompa."""
    d = load_cmd()
    d["btest"] = int(d.get("btest", 0)) + 1
    d["btest_ts"] = round(time.time(), 1)
    os.makedirs(DATA_DIR, exist_ok=True)
    with open(CMD, "w") as f:
        json.dump(d, f, separators=(",", ":"))
    return d

def set_cal(cal):
    """Simpan kalibrasi tangki/pot. TIDAK menaikkan `seq` mode,
    supaya menyimpan kalibrasi tidak memicu ulang aksi pompa/manual."""
    if not isinstance(cal, dict):
        raise ValueError("cal harus objek")
    d = load_cmd()
    merged = {k: float(d.get(k, DEFAULT_CAL[k])) for k in CAL_SPEC}
    for k, v in cal.items():
        if k not in CAL_SPEC:
            raise ValueError("key tidak dikenal: %s" % k)
        try:
            merged[k] = float(v)
        except (TypeError, ValueError):
            raise ValueError("%s bukan angka" % k)
    for k, (lo, hi) in CAL_SPEC.items():
        if not (lo <= merged[k] <= hi):
            raise ValueError("%s harus di antara %g..%g" % (k, lo, hi))
    if merged["tempty"] <= merged["tfull"] + 1.0:
        raise ValueError("jarak kosong harus minimal 1 cm di atas jarak penuh")
    if merged["sdry"] <= merged["swet"] + 100.0:
        raise ValueError("raw kering harus minimal 100 di atas raw basah")
    d.update({k: round(v, 2) for k, v in merged.items()})
    d["cseq"] = int(d.get("cseq", 0)) + 1
    d["cal_ts"] = round(time.time(), 1)
    os.makedirs(DATA_DIR, exist_ok=True)
    with open(CMD, "w") as f:
        json.dump(d, f, separators=(",", ":"))
    return d

def send_json(h, code, obj):
    # compact: tanpa spasi. Parser ESP32 mencari pola "mode":"..." apa adanya,
    # jadi json default (yang menyisipkan spasi) tidak akan terbaca.
    body = json.dumps(obj, separators=(",", ":")).encode()
    h.send_response(code)
    h._cors()
    h.send_header("Content-Type", "application/json")
    h.send_header("Content-Length", str(len(body)))
    h.end_headers()
    h.wfile.write(body)

class H(BaseHTTPRequestHandler):
    def _cors(self):
        self.send_header("Access-Control-Allow-Origin", "*")

    def do_OPTIONS(self):
        self.send_response(204)
        self._cors()
        self.send_header("Access-Control-Allow-Methods", "POST, GET, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()

    def do_POST(self):
        path = self.path.split("?")[0].rstrip("/")

        if path == "/watering/cmd":
            try:
                n = int(self.headers.get("Content-Length", 0))
                payload = json.loads(self.rfile.read(n).decode("utf-8") or "{}")
                mode = str(payload.get("mode", "")).strip().lower()
                off_drive = str(payload.get("off_drive", "")).strip().lower()
                buz_pol = str(payload.get("buz_pol", "")).strip().lower()
                cal = payload.get("cal", None)
                if payload.get("btest"):
                    # tes buzzer saja: mode pompa tidak disentuh
                    send_json(self, 200, {"ok": True, **buz_test()})
                    return
                if cal is not None:
                    d = set_cal(cal)
                    if not mode:            # simpan kalibrasi saja: mode tidak diubah
                        send_json(self, 200, {"ok": True, **d})
                        return
                if mode not in VALID_MODES:
                    raise ValueError("mode harus auto|on|off")
            except Exception as e:
                send_json(self, 400, {"ok": False, "error": str(e)})
                return
            send_json(self, 200, {"ok": True, **set_cmd(mode, off_drive, buz_pol)})
            return

        if path != "/watering/telemetry":
            self.send_response(404); self._cors(); self.end_headers(); return
        try:
            n = int(self.headers.get("Content-Length", 0))
            payload = json.loads(self.rfile.read(n).decode("utf-8"))
            if not isinstance(payload, dict):
                raise ValueError("payload must be object")
        except Exception as e:
            self.send_response(400); self._cors(); self.end_headers()
            self.wfile.write(("bad telemetry: %s" % e).encode())
            return
        save(payload)
        self.send_response(200); self._cors(); self.end_headers()
        self.wfile.write(b'{"ok":true}')

    def do_GET(self):
        path = self.path.split("?")[0].rstrip("/")
        if path == "/watering/cmd":
            LAST_POLL["ts"] = round(time.time(), 1)
            LAST_POLL["ip"] = self.headers.get("X-Forwarded-For") or self.client_address[0]
            LAST_POLL["n"] += 1
            send_json(self, 200, load_cmd())
            return
        if path == "/watering/poll":
            now = time.time()
            d = dict(LAST_POLL)
            d["age_s"] = None if d["ts"] is None else round(now - d["ts"], 1)
            send_json(self, 200, d)
            return
        if path == "/watering/telemetry":
            self.send_response(200); self._cors(); self.end_headers()
            try:
                self.wfile.write(open(LATEST, "rb").read())
            except Exception:
                self.wfile.write(b"{}")
            return
        self.send_response(404); self._cors(); self.end_headers()

    def log_message(self, *a):
        pass

if __name__ == "__main__":
    ThreadingHTTPServer(("127.0.0.1", 8182), H).serve_forever()