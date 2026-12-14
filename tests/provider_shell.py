"""Private Quickshell and real Sway foreground checks for provider_switch.py.

Use only trusted local sources. Home's window lookup and activation run on
the two existing windows. The test shell has no app-launch or lock service.
"""
import json
import os
from pathlib import Path
import shutil
import socket
import statistics
import subprocess as sp
import sys
import time

from web_remote import TEST_BRIDGES
from wpe_wayland import until

SHELL = r"""
import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Wayland
import "HomeModel.js" as HomeModel

ShellRoot {
    id: root
    property var appLibrary: null
    property bool locked: false
    property string pending: ""
    readonly property int appCount: DesktopEntries.applications.values.length
    readonly property int windowCount: ToplevelManager.toplevels.values.length
    // Match the TV's temporary keyboard layer. Quickshell needs a real
    // input event to know which wl_seat to use for Toplevel.activate().
    PanelWindow {
        id: keys
        visible: root.pending !== "" && !root.locked
        implicitWidth: 1
        implicitHeight: 1
        color: "transparent"
        mask: Region {}
        WlrLayershell.layer: WlrLayer.Top
        WlrLayershell.keyboardFocus: visible ? WlrKeyboardFocus.Exclusive : WlrKeyboardFocus.None
        exclusionMode: ExclusionMode.Ignore
        Item {
            id: input
            focus: true
            Keys.onPressed: function(event) {
                if (event.isAutoRepeat || event.key !== Qt.Key_Return || root.locked) return
                event.accepted = true
                const entry = DesktopEntries.byId(root.pending)
                root.pending = ""
                if (entry && root.windowFor(entry)) root.launch(entry)
            }
        }
    }
    // HOME_FUNCTIONS
    SocketServer {
        active: true
        path: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-shell-display-wayland-0.sock"
        handler: Socket {
            id: channel
            parser: SplitParser {
                splitMarker: "\u001e"
                onRead: function(record) {
                    const fields = String(record).split("\u001f")
                    let result = "missing"
                    if (fields[0] === "lock" && fields[1] === "isLocked")
                        result = root.locked ? "true" : "false"
                    else if (fields[0] === "shell" && fields[1] === "makaseOpen")
                        result = "no"
                    else if (fields[0] === "fixture" && fields[1] === "locked") {
                        root.locked = fields[2] === "true"
                        result = "ok"
                    } else if (fields[0] === "fixture" && fields[1] === "input") {
                        result = input.activeFocus && root.pending === fields[2] ? "ok" : "waiting"
                    } else if (fields[0] === "fixture" && ["ready", "select"].includes(fields[1])
                               && !root.locked && ["org.omarchy.streamhub-youtube",
                                   "org.omarchy.streamhub-iplayer"].includes(fields[2])) {
                        const entry = DesktopEntries.byId(fields[2])
                        if (entry && root.windowFor(entry)) {
                            if (fields[1] === "select") root.pending = fields[2]
                            result = "ok"
                        } else result = (entry ? "window" : "entry") + "-" + root.windowCount + "-" + root.appCount
                    }
                    channel.write("OK\u001f" + result + "\u001e")
                    channel.flush()
                    channel.connected = false
                }
            }
        }
    }
}
"""

CHECK = r"""
import json, runpy, sys, time
probe = runpy.run_path(sys.argv[1])['serve'].__globals__['unlocked_app']
values = []
for i in range(int(sys.argv[3])+1):
    begin = time.monotonic_ns()
    app = probe()
    elapsed = (time.monotonic_ns()-begin) / 1e6
    if app != sys.argv[2]:
        raise SystemExit("receiver reported an unexpected foreground window")
    if i: values.append(round(elapsed, 4))
print(json.dumps(values))
"""


def check_home(args, root, env, spawn, windows, focused, header, shot):
    assert root == Path(env["XDG_RUNTIME_DIR"]) == Path(env["HOME"])
    assert env["WLR_BACKENDS"] == "headless"
    display = root / env["WAYLAND_DISPLAY"]
    assert display.parent == root and display.is_socket()
    if display.name != "wayland-0":
        os.link(display, root / "wayland-0")
    source = args.tv_shell.resolve(strict=True)
    home = source / "shell/shell/plugins/home"
    text = (home / "Home.qml").read_text()
    functions = text[text.index("  function windowFor(entry)"):text.index("  function iconFor(entry)")]
    assert "open.activate()" in functions and "function launch(entry)" in functions
    shutil.copyfile(home / "HomeModel.js", root / "HomeModel.js")
    config = root / "shell.qml"
    config.write_text(SHELL.replace("// HOME_FUNCTIONS", functions))
    server = root / "omarchy-shell-display-wayland-0.sock"
    shell = spawn("qs", "-p", config)
    until(server.is_socket, "private Quickshell fixture", 8)
    assert shell.poll() is None

    # No fallback to the active user's shell or to a command on the host PATH.
    tools = root / "probe-bin"
    tools.mkdir()
    receivers = {"current": args.receiver}
    if args.previous_receiver:
        receivers["previous"] = args.previous_receiver
        for cmd in ("md5sum", "timeout"):
            (tools / cmd).symlink_to("/usr/bin/" + cmd)
        client = tools / "native-ipc"
        sp.run(["/usr/bin/cc", "-O2", source / "ipc/client.c", "-o", client], env=env, check=True, timeout=12)
        wrapper = (source / "shell/bin/omarchy-shell").read_text()
        assert "/usr/libexec/omarchy-shell-ipc" in wrapper
        command = tools / "omarchy-shell"
        command.write_text(wrapper.replace("/usr/libexec/omarchy-shell-ipc", str(client)))
        command.chmod(0o700)
    probe_env = dict(env, WAYLAND_DISPLAY="wayland-0", OMARCHY_PATH="/usr/share/omarchy", PATH=str(tools))

    def control(method, value):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
            sock.settimeout(2)
            sock.connect(str(server))
            sock.sendall(f"fixture\x1f{method}\x1f{value}\x1e".encode())
            with sock.makefile("rb") as reply:
                value = reply.read(128)
                if method == "input":
                    assert value in (b"OK\x1fok\x1e", b"OK\x1fwaiting\x1e")
                    return value == b"OK\x1fok\x1e"
                if method == "ready":
                    if value != b"OK\x1fok\x1e":
                        assert value.startswith((b"OK\x1fwindow-", b"OK\x1fentry-")), "invalid fixture reply"
                        return False
                    return True
                assert value == b"OK\x1fok\x1e", method

    def probe(receiver, expected, count):
        program = receiver.resolve(strict=True)
        if program.name in TEST_BRIDGES:
            program = program.with_name("native-session")
        command = ([program, "--probe"] if program.name == "native-session" else
                   [sys.executable, "-IB", "-c", CHECK, program])
        data = sp.check_output([*command, expected, str(count)], cwd=root, env=probe_env, timeout=20)
        return json.loads(data)

    metrics = {}
    for ident in windows:
        until(lambda: control("ready", ident), "Home lookup for " + ident, 5)
    for i in range(5):
        for ident, pid in windows.items():
            control("select", ident)
            until(lambda: control("input", ident), "active Home keyboard layer", 4)
            before = header()
            start = time.monotonic_ns()
            assert spawn("wtype", "-k", "Return").wait(3) == 0
            while not focused(ident):
                assert time.monotonic_ns() - start < 3_000_000_000, "Home activation did not focus " + ident
                time.sleep(0.002)
            while header() == before:
                assert time.monotonic_ns() - start < 3_000_000_000, "Home activation did not show " + ident
            elapsed = (time.monotonic_ns() - start) / 1e6
            assert focused(ident)["pid"] == pid
            record = metrics.setdefault(ident, dict(visible_ms=[]))
            record["visible_ms"].append(round(elapsed, 2))
            if not i:
                shot("home-selected-" + ident)
                for label, receiver in receivers.items():
                    record[label] = probe(receiver, ident, 30)
                    print("PASS", ident, label, "30 foreground probes, median ms",
                          statistics.median(record[label]), flush=True)
                control("locked", "true")
                probe(args.receiver, "", 2)
                control("locked", "false")
            probe(args.receiver, ident, 1)
    if args.out:
        (args.out / "shell.json").write_text(json.dumps(metrics, indent=2) + "\n")
    print("PASS Home activation, live foreground, simulated lock and recovery", flush=True)
