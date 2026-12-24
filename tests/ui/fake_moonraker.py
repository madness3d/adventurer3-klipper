# SPDX-License-Identifier: AGPL-3.0-only
"""A small Moonraker on 127.0.0.1: answers the status query, records G-code scripts, plays a manual probe."""
import json
import re
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def status():
    """A ready, homed, idle printer with a measured nozzle height, a mesh and save_variables."""
    return {
        "webhooks": {"state": "ready", "state_message": "Printer is ready"},
        "print_stats": {"state": "standby", "filename": ""},
        "extruder": {"temperature": 24.0, "target": 0},
        "heater_bed": {"temperature": 50.0, "target": 0},
        "toolhead": {"homed_axes": "xyz", "position": [79.0, 79.0, 10.0, 0.0]},
        "idle_timeout": {"state": "Ready"},
        "gcode_move": {"homing_origin": [0, 0, 0, 0], "speed_factor": 1},
        "manual_probe": {"is_active": False, "z_position": None},
        "save_variables": {"variables": {"z_offset": 0}},
        "bed_mesh": {"profiles": {"default": {"points": [[0, 0, 0], [0, 0.1, 0], [0, 0, 0]]}}},
        "gcode_macro _CALIBRATION": {"z_set": 1, "z_top": 152.0},
    }


class FakeMoonraker:
    def __init__(self):
        self.status = status()
        self.scripts = []  # every script received, in order
        self.queries = []  # the status query paths
        self.fail = None  # a script starting with this is refused
        fake = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def reply(self, code, body):
                data = json.dumps(body).encode()
                self.send_response(code)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                if self.path.startswith("/printer/objects/query"):
                    fake.queries.append(self.path)
                    self.reply(200, {"result": {"status": fake.status}})
                else:
                    self.reply(404, {})

            def do_POST(self):
                url = urllib.parse.urlsplit(self.path)
                if url.path != "/printer/gcode/script":
                    return self.reply(404, {})
                script = re.match(r"script=(.*)", url.query).group(1)
                script = urllib.parse.unquote(script)
                fake.scripts.append(script)
                if fake.fail and script.startswith(fake.fail):
                    return self.reply(400, {"error": {"message": "Move out of range"}})
                fake.run(script)
                self.reply(200, {"result": "ok"})

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def probe(self, z):
        """The manual probe is running at z, or has ended (None)."""
        self.status["manual_probe"] = {"is_active": z is not None, "z_position": z}

    def run(self, script):
        """What the probe commands of a script do."""
        for line in script.split("\n"):
            if line == "Z_ENDSTOP_CALIBRATE":
                self.probe(5.0)
            elif line == "BED_MESH_CALIBRATE METHOD=manual":
                self.probe(1.0)
            elif line.startswith("TESTZ Z="):
                self.probe(round(self.status["manual_probe"]["z_position"] + float(line[8:]), 6))
            elif line in ("ACCEPT", "ABORT"):
                self.probe(None)

    def close(self):
        self.server.shutdown()
        self.server.server_close()
