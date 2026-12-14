#!/usr/bin/env python3
"""Run the real image network manager against a stalled loopback CDN."""

import argparse
import http.server
import json
from pathlib import Path
import subprocess
import tempfile
import threading
import time


def check(binary, root):
    elapsed = []
    refused = threading.Event()
    sentinel = "fixture-private-query"

    class Images(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            if self.path.startswith("/missing?"):
                refused.set()
                self.send_error(404)
                return
            if self.path != "/stall":
                self.send_error(400)
                return
            self.connection.settimeout(14)
            begin = time.monotonic()
            try:
                while self.connection.recv(128):
                    pass
            except TimeoutError:
                return
            except ConnectionResetError:
                pass
            elapsed.append(time.monotonic() - begin)

    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Images) as server:
        task = threading.Thread(target=server.serve_forever, daemon=True)
        task.start()
        try:
            cards = []
            for i, path in enumerate(("stall", "missing?test=" + sentinel)):
                video = f"TEST{i:07d}"
                cards.append(
                    {
                        "id": video,
                        "title": "Offline artwork test",
                        "url": f"https://www.youtube.com/watch?v={video}",
                        "thumbnail": f"http://127.0.0.1:{server.server_port}/{path}",
                    }
                )
            feed = root / ".cache/streamhub/feeds.json"
            feed.parent.mkdir(parents=True)
            feed.write_text(json.dumps({"Trending": cards}))
            shot = root / "screen.png"
            env = {
                "LANG": "C.UTF-8",
                "HOME": str(root),
                "PATH": "/usr/bin:/bin",
                "XDG_RUNTIME_DIR": str(root),
                "DBUS_SESSION_BUS_ADDRESS": "unix:path=" + str(root / "no-bus"),
                "QT_QPA_PLATFORM": "offscreen",
                "QT_QUICK_BACKEND": "software",
                "QT_FORCE_STDERR_LOGGING": "1",
                "STREAMHUB_FORM_FACTOR": "tv",
                "OMARCHY_LOOK_SIZE": "1280x720",
                "OMARCHY_LOOK_DELAY_MS": "13000",
                "OMARCHY_LOOK_SCREENSHOT": str(shot),
            }
            process = subprocess.run(
                [binary], cwd=root, env=env, timeout=23, capture_output=True, check=True
            )
            if not shot.is_file() or not refused.is_set() or len(elapsed) != 1 or not 8 < elapsed[0] < 12.5:
                raise RuntimeError(f"Expected one bounded timeout and one failed image, got {elapsed}")
            print(f"PASS stalled thumbnail released after {elapsed[0]:.2f}s")
            if sentinel.encode() in process.stdout + process.stderr:
                raise RuntimeError("Fixture query string was present in thumbnail diagnostics")
            print("PASS failed image query kept out of diagnostics")
        finally:
            server.shutdown()
            task.join(2)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=lambda value: Path(value).resolve())
    with tempfile.TemporaryDirectory() as folder:
        check(parser.parse_args().binary, Path(folder))
