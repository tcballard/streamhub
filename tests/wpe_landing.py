#!/usr/bin/env python3
"""Opt-in signed-out landing checks on a private Wayland seat.

Default checks send only Tab, Down, Up and Menu to a verified temporary
window. Opt in to --walk for supervised public browsing. No credentials or
real profiles. Inspect private captures before classifying a site.
"""

import argparse
import json
import os
import re
import signal
import subprocess as sp
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

from host_metrics import descendant_sample as sample, survivors_of
from web_remote import NATIVE_PROGRAMS
from wpe_wayland import evdev_key, stop, test_keymap, until

SIZES = {
    "phone": "375x667",
    "tablet": "768x1024",
    "tv": "1280x720",
    "laptop": "1366x768",
    "desktop": "1920x1080",
}

os.umask(0o077)


def interrupted(*_):
    raise RuntimeError("interrupted")


signal.signal(signal.SIGTERM, interrupted)


def run(args, root, stack, out, identity, title):
    binary = args.binary
    env = dict(
        PATH="/usr/bin",
        HOME=str(root / "h"),
        TMPDIR=str(root),
        XDG_RUNTIME_DIR=str(root),
        LC_ALL="C.UTF-8",
        LIBGL_ALWAYS_SOFTWARE="1",
        LP_NUM_THREADS="2",
        NO_AT_BRIDGE="1",
        WLR_BACKENDS="headless",
        WLR_HEADLESS_OUTPUTS="1",
        WLR_RENDERER="pixman",
        WLR_LIBINPUT_NO_DEVICES="1",
        STREAMHUB_FORM_FACTOR=args.form,
        DBUS_SESSION_BUS_ADDRESS="unix:path=" + str(root / "bus"),
        DBUS_SYSTEM_BUS_ADDRESS="unix:path=" + str(root / "no-system"),
    )
    if args.render_node:
        env.pop("LIBGL_ALWAYS_SOFTWARE")
        env.update(WLR_RENDERER="gles2", WLR_RENDER_DRM_DEVICE=str(args.render_node))
    (root / "h").mkdir(mode=0o700)
    (root / "silent.conf").touch()
    env.update(ALSA_CONFIG_PATH=str(root / "silent.conf"), PULSE_SERVER="unix:" + str(root / "no-audio"))
    for key in ("DATA_HOME", "CACHE_HOME", "CONFIG_HOME", "STATE_HOME"):
        folder = root / key
        folder.mkdir(mode=0o700)
        env["XDG_" + key] = str(folder)

    def spawn(*cmd):
        p = sp.Popen(cmd, cwd=root, env=env, stdin=sp.DEVNULL, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
        stack.callback(stop, p)
        return p

    def call(*cmd):
        return sp.check_output(cmd, cwd=root, env=env, timeout=4, stdin=sp.DEVNULL, stderr=sp.DEVNULL)

    def tree():
        def apps(node):
            if node.get("app_id"):
                yield node
            for child in node["nodes"] + node["floating_nodes"]:
                yield from apps(child)

        return list(apps(json.loads(call("swaymsg", "-rt", "get_tree"))))

    def focused():
        entries = tree()
        if (
            len(entries) == 1
            and entries[0]["app_id"] == identity
            and entries[0]["pid"] == app.pid
            and entries[0]["focused"]
        ):
            return entries[0]

    def shot(label):
        if not focused():
            raise RuntimeError("private app focus lost")
        image = call("grim", "-o", output, "-")
        if not image.startswith(b"\x89PNG"):
            raise RuntimeError("capture unavailable")
        (out / (label + ".png")).write_bytes(image)

    def key(name):
        if not focused():
            raise RuntimeError("private app focus lost")

        def deliver(code):
            evdev_key(root, display, call, code)

        if args.receiver and args.receiver.name in NATIVE_PROGRAMS:
            remote = {"Left": b"Left", "Right": b"Right", "Up": b"Up", "Down": b"Down",
                      "Escape": b"Back", "Menu": b"Back", "Return": b"Select"}
            if name in remote:
                from web_remote import receiver_session
                with receiver_session(args.receiver, root, env, app.pid) as wire:
                    wire.navigate(remote[name], deliver=deliver)
                return
        # Use the same physical keys for the supervised keyboard checks,
        # even on a page which consumes events with an unknown code.
        codes = {"Left": 105, "Right": 106, "Up": 103, "Down": 108, "Tab": 15,
                 "Escape": 1, "Return": 28, "Page_Up": 104, "Page_Down": 109,
                 "BackSpace": 14, "XF86Back": 158}
        if name in codes:
            deliver(codes[name])
            return
        call("wtype", "-s", "220", "-P", name, "-s", "60", "-p", name, "-s", "100")

    bus = spawn("dbus-daemon", "--session", "--nofork", "--address=" + env["DBUS_SESSION_BUS_ADDRESS"])
    until(lambda: (root / "bus").is_socket() or bus.poll() is not None, "private D-Bus timeout")
    if bus.poll() is not None:
        raise RuntimeError("private D-Bus unavailable")
    config = root / "sway.conf"
    config.write_text(
        f"output * mode {args.size}\nseat * hide_cursor 200\ndefault_border none\nxwayland disable\n"
    )
    spawn("sway", "-c", config)
    display = until(
        lambda: next((p for p in root.glob("wayland-*") if p.is_socket()), None),
        "private Wayland unavailable",
    )
    sock = until(
        lambda: next((p for p in root.glob("sway-ipc.*") if p.is_socket()), None),
        "private Sway IPC unavailable",
    )
    env.update(WAYLAND_DISPLAY=display.name, SWAYSOCK=str(sock))
    outputs = json.loads(call("swaymsg", "-rt", "get_outputs"))
    if len(outputs) != 1 or not outputs[0]["name"].startswith("HEADLESS-") or tree():
        raise RuntimeError("private seat verification failed")
    output = outputs[0]["name"]
    if args.http:
        response = sp.run(
            [binary, "--site-check", args.site],
            cwd=root,
            env=env,
            timeout=38,
            capture_output=True,
            stdin=sp.DEVNULL,
        )
        text = response.stdout.decode(errors="replace").strip()
        status = (
            text
            if re.fullmatch(r"WPE HTTP [0-9]+ page=(service|consent|other) title=(yes|no)", text)
            else "inconclusive"
        )
        return {"status": status, "exit_code": response.returncode}
    test_keymap(call)
    spawn("wtype", "-s", "900000" if args.walk else "96000")
    time.sleep(0.3)
    start = time.monotonic()
    app = spawn(binary, "--provider", args.site)
    first = until(focused, "no direct provider window", 20)
    report = {
        "form": args.form,
        "display": args.size,
        "mapped_ms": round((time.monotonic() - start) * 1000),
        "fullscreen": bool(first["fullscreen_mode"]),
        "title_correct": first["name"] == title,
        "rect": [first["rect"]["width"], first["rect"]["height"]],
    }
    for label, t in [
        ("01-first", 0),
        ("02-landing", max(args.settle_seconds, report["mapped_ms"] / 1000 + 3)),
    ]:
        time.sleep(max(0, start + t - time.monotonic()))
        shot(label)
    a = sample(app.pid)
    start_sample = time.monotonic()
    time.sleep(3)
    b = sample(app.pid)
    delta = time.monotonic() - start_sample
    shared = a.keys() & b.keys()
    report.update(
        processes=len(b),
        rss_sum_mib=round(sum(v[1] for v in b.values()) / 1024, 1),
        pss_sum_mib=round(sum(v[2] for v in b.values()) / 1024, 1)
        if b and all(v[2] is not None for v in b.values())
        else None,
        sampled_cpu_pct=round(
            100 * sum(b[k][0] - a[k][0] for k in shared) / os.sysconf("SC_CLK_TCK") / delta, 1
        ),
        sample_seconds=round(delta, 2),
        stable_process_set=a.keys() == b.keys(),
    )
    shot("03-settled")
    # Check the first frame separately. Mapping alone can leave a blank view.
    report["initial_png_bytes"] = (out / "01-first.png").stat().st_size
    report["settled_png_bytes"] = (out / "03-settled.png").stat().st_size

    def control_state():
        # Log only flags and a focus bit. Never log a keyboard grant.
        if args.form != "tv":
            return {}

        def read(prop):
            value = call(
                "busctl",
                "--user",
                "--json=short",
                "--auto-start=no",
                "get-property",
                "org.omarchy.StreamHub.Web",
                "/org/omarchy/StreamHub/Web",
                "org.omarchy.StreamHub.Web",
                prop,
            )
            return int(json.loads(value)["data"])

        return {"flags": read("BrowserControls"), "search": bool(read("SearchSession"))}

    if args.walk:
        # Use a human-verified step for a changing public site. Never replay a
        # recorded sequence of Select presses on a different day's page.
        print("Inspect 03-settled.png before navigating. Type done to return through history.", flush=True)
        print(json.dumps(control_state()), flush=True)
        allowed = {
            "Up",
            "Down",
            "Left",
            "Right",
            "Tab",
            "Return",
            "Escape",
            "Page_Down",
            "Page_Up",
            "XF86Back",
            "XF86AudioPlay",
            "BackSpace",
        }
        steps = []
        for index in range(1, 101):
            try:
                command = input("Navigation key, search, shot or done > ").strip()
            except EOFError:
                break
            if command == "done":
                break
            if not focused():
                raise RuntimeError("private app focus lost")
            if command in allowed:
                key(command)
            elif (command == "Play" and args.receiver and args.receiver.name in NATIVE_PROGRAMS
                  and control_state()["flags"] & 1):
                from web_remote import receiver_session

                with receiver_session(args.receiver, root, env, app.pid) as wire:
                    flags = int(wire.expect(rb"State Browser None ([0-9]+)")[1])
                    assert flags & 1, "remote playback unavailable"
                    wire.send(b"Play")
                    code = wire.key()
                    assert code == 164 and focused(), "unexpected toggle or focus loss"
                    evdev_key(root, display, call, code)
                time.sleep(.6)
            elif command == "search" and args.site == "iplayer" and args.receiver and control_state()["search"]:
                from web_remote import insert_search

                insert_search(args.receiver, root, env, app.pid, "Planet Earth")
            elif command != "shot":
                print("Command unavailable. Verify focus and search state.", flush=True)
                continue
            time.sleep(2 if command in ("Return", "XF86Back", "search") else 0.35)
            label = f"browse-{index:02d}"
            shot(label)
            step = {"shot": label, **control_state()}
            steps.append(step)
            print(json.dumps(step), flush=True)
        report["steps"] = steps
    else:
        for label, name in [("04-tab", "Tab"), ("05-down", "Down"), ("06-up", "Up")]:
            key(name)
            time.sleep(0.35)
            shot(label)
    c = sample(app.pid)
    # Some sites add a history entry while landing. Distinguish a Back
    # operation from a process that is slow to finish after its window closes.
    for press in range(1, 8 if args.walk else 4):
        key("Menu")
        report["menu_presses"] = press
        try:
            app.wait(timeout=2)
            break
        except sp.TimeoutExpired:
            if not focused():
                app.wait(timeout=4)
                break
            shot(f"07-menu-{press}")
    report["menu_closed"] = app.poll() is not None
    if not report["menu_closed"]:
        if focused():
            call("wtype", "-s", "200", "-M", "ctrl", "-k", "q", "-m", "ctrl")
        app.wait(timeout=3)
    report["exit_code"] = app.returncode
    time.sleep(0.7)
    report["windows_after_exit"] = len(tree())
    report["sampled_processes_alive_after_exit"] = survivors_of(a.keys() | b.keys() | c.keys())
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    if not __debug__:
        parser.error("Python assertions must be enabled")
    parser.add_argument("binary", type=lambda p: Path(p).resolve())
    parser.add_argument("site", help="public web launcher from --list-providers")
    parser.add_argument("--out", required=True, type=lambda p: Path(p).resolve())
    parser.add_argument("--form", choices=tuple(SIZES), default="tv")
    parser.add_argument(
        "--http", action="store_true", help="separate, muted, ephemeral landing status probe"
    )
    parser.add_argument("--render-node", type=lambda p: Path(p).resolve())
    parser.add_argument(
        "--settle-seconds", type=int, default=7, help="seconds before the first resource sample, 7 to 60"
    )
    parser.add_argument(
        "--walk", action="store_true", help="step through a public site on this private seat"
    )
    parser.add_argument(
        "--receiver",
        type=lambda p: Path(p).resolve(),
        help="trusted TV harness for supervised navigation, Play and iPlayer search",
    )
    args = parser.parse_args()
    if not 7 <= args.settle_seconds <= 60:
        parser.error("settling time must be between 7 and 60 seconds")
    if args.walk and args.http:
        parser.error("--walk requires a visible web window")
    if args.receiver and (
        not args.walk or args.form != "tv" or not args.receiver.is_file()
        or (args.site != "iplayer" and args.receiver.name not in NATIVE_PROGRAMS)
    ):
        parser.error("--receiver needs --walk in TV mode and a trusted native test helper (legacy iPlayer only)")
    args.size = SIZES[args.form]
    if args.render_node:
        n = args.render_node
        if (
            n.parent != Path("/dev/dri")
            or not re.fullmatch("renderD[0-9]+", n.name)
            or not n.is_char_device()
        ):
            parser.error("expected a render-only DRM device")
    catalog = sp.check_output([args.binary, "--list-providers"], timeout=5, text=True)
    sites = {
        key: (identity, title)
        for key, identity, title in (line.split("\t") for line in catalog.splitlines())
    }
    if args.site not in sites or args.site == "jellyfin":
        parser.error("choose a public web launcher, use wpe_wayland.py for local Jellyfin")
    out = args.out / args.site
    out.mkdir(parents=True, exist_ok=True, mode=0o700)
    with tempfile.TemporaryDirectory() as folder, ExitStack() as cleanup:
        info = run(args, Path(folder), cleanup, out, *sites[args.site])
    name = "probe.json" if args.http else "metrics.json"
    (out / name).write_text(json.dumps(info, indent=2) + "\n")
    print(args.site, json.dumps(info))
    if not args.http:
        full = args.form in ("phone", "tablet", "tv")
        if (
            not info["title_correct"]
            or info["fullscreen"] != full
            or (full and info["rect"] != [int(v) for v in args.size.split("x")])
            or not info["menu_closed"]
            or info["windows_after_exit"]
            or info["sampled_processes_alive_after_exit"]
        ):
            return 1
    return info["exit_code"]


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (RuntimeError, OSError, ValueError, sp.SubprocessError) as err:
        # Subprocess exceptions can contain URLs. Keep failures generic.
        cause = err.__traceback__
        while cause.tb_next:
            cause = cause.tb_next
        print("Landing test incomplete", type(err).__name__, getattr(err, 'errno', None),
              cause.tb_frame.f_code.co_name, cause.tb_lineno)
        raise SystemExit(1)
