"""Local browser harness for the embedded RF433 management UI."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
INDEX = (ROOT / "main" / "web" / "index.html").read_bytes()


STATUS = {
    "provisioning": False,
    "stage": 5,
    "firmware": "ui-test",
    "device_name": "lightgw-test",
    "wifi_connected": True,
    "ip": "127.0.0.1",
    "mac": "00:00:00:00:00:00",
    "wifi_rssi": -50,
    "mdns_hostname": "lightgw-test",
    "mdns_active": True,
    "time_synced": True,
    "zigbee_ready": True,
    "pan_id": 0x1234,
    "zigbee_channel": 15,
    "pairing_remaining": 0,
    "timezone": "CST-8",
    "uptime_seconds": 100,
    "free_heap": 100000,
    "minimum_free_heap": 90000,
    "largest_free_block": 80000,
    "reset_reason": "test",
    "last_error": "none",
    "devices": [],
    "schedules": [],
    "time": {"valid": True, "source": "RTC", "local": "2026-12-02 14:00:00"},
    "scheduler": {"logs": []},
    "ir": {"slots": [], "learning": False, "candidate_ready": False},
}


RF_STATUS = {
    "ok": True,
    "gpio": 20,
    "initialized": True,
    "listening": True,
    "learning_active": False,
    "candidate_ready": False,
    "learning_repeats": 0,
    "learning_repeats_required": 3,
    "learning_remaining_seconds": 0,
    "learning_remote": -1,
    "frames_received": 3,
    "frames_decoded": 3,
    "noise_frames_dropped": 0,
    "queue_overruns": 0,
    "last_remote": -1,
    "last_gesture": "NONE",
    "last_action": "NONE",
    "last_command_id": 0,
    "last_error": "",
    "last_frame": {},
    "candidate": {},
    "remotes": [
        {
            "index": 0,
            "configured": True,
            "name": "Exp",
            "single_action": 1,
            "double_action": 2,
            "long_action": 0,
            "signature": {"code": "0x17652", "protocol": "EV1527", "pulse_count": 50},
        },
        *({"index": i, "configured": False, "signature": {}} for i in range(1, 6)),
    ],
}


class Handler(BaseHTTPRequestHandler):
    def _json(self, value, status=200):
        body = json.dumps(value, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path.startswith("/api/status"):
            return self._json(STATUS)
        if self.path.startswith("/api/rf433/status"):
            return self._json(RF_STATUS)
        if self.path.startswith("/api/extensions/status"):
            return self._json({"modules": []})
        if self.path.startswith("/api/auth/info"):
            return self._json({"configured": True, "username": "admin"})
        if self.path == "/" or self.path.startswith("/?"):
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(INDEX)))
            self.end_headers()
            self.wfile.write(INDEX)
            return
        self._json({"error": "not found"}, 404)

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        if self.path == "/api/rf433/profile":
            RF_STATUS["remotes"][body["remote"]].update(
                configured=True,
                name=body["name"],
                single_action=body["single_action"],
                double_action=body["double_action"],
                long_action=body["long_action"],
                toggle_target=body.get("toggle_target", RF_STATUS["remotes"][body["remote"]].get("toggle_target", 0)),
            )
            return self._json({"ok": True, "message": "remote profile updated"})
        self._json({"ok": True, "message": "test accepted"})

    def log_message(self, fmt, *args):
        print(fmt % args, flush=True)


if __name__ == "__main__":
    ThreadingHTTPServer(("127.0.0.1", 8766), Handler).serve_forever()
