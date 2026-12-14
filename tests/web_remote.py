"""Drive the paired receiver's keyboard and playback protocols in a disposable headless Sway seat."""

from contextlib import contextmanager
import os
from pathlib import Path
import re
import select
import subprocess as sp
import time
from urllib.parse import quote


# Support the unified controller and the older phone-only test build.
TEST_BRIDGES = {"test-link": b"TEST CONTROLLER\n", "test-phone": b"TEST PHONE\n"}
NATIVE_PROGRAMS = {"native-session", *TEST_BRIDGES}


# Use the fixture compositor in place of the TV desktop's foreground lookup.
# Keep the real grant, D-Bus and playback paths. Translate only known navigation
# key codes to wtype on the isolated display instead of opening /dev/uinput.
WIRE = r"""
import json, runpy, subprocess as sp, sys
serve = runpy.run_path(sys.argv[1])["serve"]
def active():
    def focused(node):
        if node.get("focused") and str(node.get("pid")) == sys.argv[2]:
            return node.get("app_id", "")
        for child in node["nodes"] + node["floating_nodes"]:
            item = focused(child)
            if item:
                return item
        return ""
    return focused(json.loads(sp.check_output(["swaymsg", "-rt", "get_tree"], timeout=2)))
def tap(_, keys):
    names = {(105,):"Left", (106,):"Right", (103,):"Up", (108,):"Down", (28,):"Return", (1,):"Escape"}
    if not active() or keys not in names:
        raise RuntimeError("Unexpected key or window")
    name = names[keys]
    stroke = ["-k", name] if sys.argv[3] == "timed" else [
        "-s", "100", "-P", name, "-s", "55", "-p", name, "-s", "100"
    ]
    sp.run(["/usr/bin/wtype", *stroke], check=True, timeout=3)
    print("TestTap " + name, flush=True)
serve.__globals__.update(unlocked_app=active, tap=tap, audio=lambda:"None", theme=lambda _: "",
                         osk_visible=lambda:False)
serve(None)
"""


class Receiver:
    """Read complete v2 messages without printing a grant or a draft on failure."""

    def __init__(self, proc):
        self.proc = proc
        self.pending = b""
        self.sink = b"None"

    def receive_frame(self, line):
        return line

    def send(self, line):
        if b"\n" in line or self.proc.stdin.write(line + b"\n") != len(line) + 1:
            raise RuntimeError("Incomplete receiver command")

    def expect(self, pattern):
        end = time.monotonic() + 8
        while time.monotonic() < end:
            if b"\n" in self.pending:
                line, self.pending = self.pending.split(b"\n", 1)
                line = self.receive_frame(line)
                match = re.fullmatch(pattern, line)
                if match:
                    return match
                if not line.startswith(b"State "):
                    raise RuntimeError("Unexpected remote response")
                continue
            left = end - time.monotonic()
            if left <= 0 or not select.select([self.proc.stdout], [], [], left)[0]:
                break
            chunk = os.read(self.proc.stdout.fileno(), 1024)
            if not chunk or len(self.pending) > 4096:
                break
            self.pending += chunk
        raise RuntimeError("Expected receiver response never arrived")

    def video_state(self, paused):
        flags = int(self.expect(b"State Video " + self.sink + rb" ([0-9]+)")[1])
        if not flags & 1 or bool(flags & 32) != paused:
            raise RuntimeError("Remote reported the wrong playback state")
        return flags

    def navigate(self, button):
        self.send(button)
        self.expect(b"TestTap " + {b"Select": b"Return", b"Back": b"Escape"}.get(button, button))


@contextmanager
def receiver_session(receiver, root, env, pid, *, timed=False):
    """Launch trusted receiver code only on a private fixture display and bus."""
    runtime = Path(env["XDG_RUNTIME_DIR"])
    if (
        root.resolve() not in (runtime.resolve(), runtime.resolve().parent)
        or Path(env["SWAYSOCK"]).resolve().parent != runtime.resolve()
        or Path(env["HOME"]).resolve() not in (root.resolve(), root.resolve() / "h")
        or env["WLR_BACKENDS"] != "headless"
        or not (runtime / env["WAYLAND_DISPLAY"]).is_socket()
        or env["DBUS_SESSION_BUS_ADDRESS"] != "unix:path=" + str(runtime / "bus")
    ):
        raise RuntimeError("Expected the isolated test compositor and bus")
    if Path(receiver).name in NATIVE_PROGRAMS:
        from native_wire import native_session
        with native_session(receiver, root, env, pid, timed) as wire:
            yield wire
        return
    command = [
        "python3",
        "-IB",
        "-c",
        WIRE,
        str(Path(receiver).resolve(strict=True)),
        str(pid),
        "timed" if timed else "paced",
    ]
    with sp.Popen(
        command,
        cwd=root,
        env={**env, "OMARCHY_TV_REMOTE_PROTOCOL": "2"},
        stdin=sp.PIPE,
        stdout=sp.PIPE,
        stderr=sp.DEVNULL,
        bufsize=0,
    ) as proc:
        try:
            wire = Receiver(proc)
            wire.expect(b"Ready v2")
            yield wire
            proc.stdin.close()
            if proc.wait(timeout=3) != 0:
                raise RuntimeError("Remote did not close cleanly")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except sp.TimeoutExpired:
                    proc.kill()
                    proc.wait()


def insert_search(receiver, root, env, pid, query, *, native=False, on_edit=None):
    """Submit a fixed test query only after the expected app has granted editing."""
    with receiver_session(receiver, root, env, pid) as wire:
        wire.expect(b"State Home " + wire.sink + b" 0" if native else rb"State Browser None [0-9]+")
        mode = b"search" if native else b"masked"
        key = wire.expect(rb"Keyboard ([a-f0-9]{12}) " + mode)[1]
        wire.send(b"Edit " + key)
        if on_edit:
            on_edit()
        prefix = b"Text " + key + (b" 1 " if native else b" 0 ")
        wire.send(prefix + quote(query, safe="").encode("ascii"))
        wire.expect(b"Typed")
        wire.expect(b"Keyboard off")
        if native:
            wire.send(prefix + b"late")
            wire.expect(b"Rejected")
        return key
