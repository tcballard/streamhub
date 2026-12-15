"""Test-only C++ receiver adapter on the private Sway seat in web_remote.py."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import select
import socket
import struct
import subprocess as sp
import tempfile
import threading
import time

from web_remote import Receiver, TEST_BRIDGES


class NativeReceiver(Receiver):
    def __init__(self, process, pipe, env, pid, timed):
        super().__init__(process)
        self.pipe, self.env, self.pid, self.timed = pipe, env, pid, timed
        self.server_pid = process.pid

    def receive_frame(self, line):
        # The controller bridge translates only the state and readiness labels.
        return b"State " + line[6:] if line.startswith(b"STATE ") else line

    def key(self):
        if not select.select([self.pipe], [], [], 3)[0]:
            raise RuntimeError("Missing receiver stroke")
        data = os.read(self.pipe, 96)
        if len(data) != 96:
            raise RuntimeError("Partial receiver stroke")
        frames = list(struct.iter_unpack('=qqHHi', data))
        code = frames[0][3]
        syn = (0, 0, 0, 0, 0)
        assert frames == [(0, 0, 1, code, 1), syn, (0, 0, 1, code, 0), syn]
        return code

    def navigate(self, button, *, deliver=None):
        def focus(node):
            return ((node.get('focused') and node.get('pid') == self.pid) or
                    any(focus(item) for item in node['nodes'] + node['floating_nodes']))
        self.send(button)
        code = self.key()
        names = {b"Left": (105, "Left"), b"Right": (106, "Right"), b"Up": (103, "Up"),
                 b"Down": (108, "Down"), b"Select": (28, "Return"), b"Back": (1, "Escape")}
        expected, name = names[button]
        assert code == expected
        assert focus(json.loads(sp.check_output(["swaymsg", "-rt", "get_tree"], env=self.env, timeout=2)))
        if deliver is not None:
            deliver(code)
            return
        stroke = ["-k", name] if self.timed else ["-s", "100", "-P", name, "-s", "55", "-p", name, "-s", "100"]
        sp.run(["/usr/bin/wtype", *stroke], env=self.env, check=True, timeout=3)

    def browser(self, expected, mask):
        flags = int(self.expect(rb"State Browser None ([0-9]+)")[1])
        assert flags & mask == expected
        # Read actual Linux input frames. A final unambiguous key is the
        # barrier for the negative checks. No events reach a browser here.
        expected_codes = []
        for action, key, required in ((b"Play", 164, 1), (b"BrowserBack", 158, 2),
                                      (b"BrowserForward", 159, 4), (b"Refresh", 63, 0),
                                      (b"Back", 1, 0), (b"Captions", 31, 64), (b"Down", 108, 0)):
            self.send(action)
            if not required or flags & required:
                expected_codes.append(key)
        assert [self.key() for _ in expected_codes] == expected_codes


@contextmanager
def private_shell(runtime, display):
    # The C++ receiver always uses wayland-0. Both names live inside the
    # disposable seat and refer to the same Sway listener.
    alias = runtime / "wayland-0"
    source = runtime / display
    assert source.parent == runtime and source.is_socket()
    if alias != source:
        os.link(source, alias)
    path = runtime / "omarchy-shell-display-wayland-0.sock"
    done = threading.Event()
    replies = {b"lock\x1fisLocked\x1e": b"false", b"shell\x1fmakaseOpen\x1e": b"no"}
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as server:
        server.bind(str(path))
        server.listen(8)
        server.settimeout(.08)

        def respond():
            while not done.is_set():
                try:
                    conn, _ = server.accept()
                except TimeoutError:
                    continue
                with conn:
                    conn.settimeout(1)
                    msg = conn.recv(100)
                    if msg in replies:
                        conn.sendall(b"OK\x1f" + replies[msg] + b"\x1e")

        thread = threading.Thread(target=respond, daemon=True)
        thread.start()
        try:
            yield
        finally:
            done.set()
            thread.join(2)
            path.unlink()
            if alias != source:
                alias.unlink()


@contextmanager
def native_session(receiver, root, env, pid, timed):
    runtime = Path(env["XDG_RUNTIME_DIR"])
    path = Path(receiver).resolve(strict=True)
    paired = path.name in TEST_BRIDGES
    program = path.with_name("native-session") if paired else path
    if (program.name != "native-session" or program.read_bytes()[:4] != b'\x7fELF'
            or b"/dev/uinput" in program.read_bytes()):
        raise RuntimeError("Use the host-only native-session helper from the remote build")
    assert root.resolve().is_relative_to('/tmp') and env['WLR_BACKENDS'] == 'headless'
    with private_shell(runtime, env["WAYLAND_DISPLAY"]), tempfile.TemporaryDirectory(dir="/tmp") as td:
        phone = Path(td)
        # Only permit the explicitly requested, disposable clocked sink.
        pulse = "unix:" + str(runtime / "pulse/native")
        audible = paired and env.get("PULSE_SERVER") == pulse and (runtime / "pulse/native").is_socket()
        isolated = dict(env, OMARCHY_TV_REMOTE_PROTOCOL="2", OMARCHY_PATH="/usr/share/omarchy",
                        WAYLAND_DISPLAY="wayland-0", PULSE_SERVER=pulse if audible else "unix:" + str(runtime / "no-pulse"))
        if paired:
            isolated.update(HOME=td, PATH=td, TV_HOME=env["HOME"], TV_RECEIVER=str(program))
            isolated.pop("OMARCHY_TV_REMOTE_PROTOCOL")
            # Check the test-only CLI before creating any synthetic fixtures.
            check = sp.run([path, "--test-transport"], stdin=sp.DEVNULL, env=isolated, cwd=td,
                           capture_output=True, timeout=3, check=True)
            if check.stdout != TEST_BRIDGES[path.name] or b'/usr/bin/ssh' in path.read_bytes():
                raise RuntimeError("Only the fake-transport bridge can enter this test")
            config = phone / ".config/omarchy-tv-remote"
            config.mkdir(parents=True)
            (config / "id_ed25519").write_text("synthetic")
            (config / "id_ed25519").chmod(0o600)
            (config / "host").write_text("192.168.25.8\n")
            (config / "known_hosts").write_text("omarchy-tv ssh-ed25519 fixture\n")
            # No network or credentials. The replacement peer checks the
            # fixed controller command and hands its stdin/stdout to the TV loop.
            (phone / "ssh").write_text('''#!/bin/bash
set -eu
[[ ${!#} == tv-remote-v2 ]]
printf '%s' "$$" > "$HOME/child"
exec 3>"$HOME/events"
# Reproduce the TV entry point. The client uses the C locale for SSH;
# the remote side explicitly switches to UTF-8 before invoking wtype.
export SSH_ORIGINAL_COMMAND=tv-remote-v2 PATH=/usr/bin:/bin HOME="$TV_HOME" LC_ALL=C.UTF-8
exec "$TV_RECEIVER" 3
''')
            (phone / "ssh").chmod(0o700)
            os.mkfifo(phone / "events", 0o600)
            reader = os.open(phone / "events", os.O_RDONLY | os.O_NONBLOCK)
            writer = os.open(phone / "events", os.O_WRONLY)
            command, fds = [path, "--ui-v2"], ()
        else:
            reader, writer = os.pipe()
            command, fds = [program, str(writer)], (writer,)
        try:
            with sp.Popen(command, cwd=root, env=isolated,
                          stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.DEVNULL, bufsize=0,
                          pass_fds=fds) as process:
                try:
                    wire = NativeReceiver(process, reader, env, pid, timed)
                    wire.expect(b"READY" if paired else b"Ready v2")
                    if paired:
                        wire.server_pid = int((phone / "child").read_text())
                        assert Path(f"/proc/{wire.server_pid}/exe").resolve() == program
                    if audible:
                        wire.sink = b"Sound"
                    yield wire
                    process.stdin.close()
                    assert process.wait(timeout=4) == 0
                    if paired:
                        assert not Path(f"/proc/{wire.server_pid}").exists()
                    assert not select.select([reader], [], [], 0)[0], "extra key"
                finally:
                    if process.poll() is None:
                        process.kill()
        finally:
            os.close(reader)
            os.close(writer)
