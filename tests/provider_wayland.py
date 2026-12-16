#!/usr/bin/env python3
"""Verify native launcher handoff on a disposable Wayland display and bus.

Performs the normal anonymous YouTube home refresh except in local fixture mode.
Never imports a browser profile, credentials or display information from the caller.
Video playback is opt-in.
"""

import argparse
import json
import os
import re
import select
import statistics
import struct
import subprocess as sp
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, nullcontext
from pathlib import Path

from provider_report import drop_window, media_failure
from host_metrics import (
    descendant_sample,
    survivors_of,
    process_sample,
    render_stats,
    thread_report,
    thread_sample,
)
from web_remote import insert_search, receiver_session
from wpe_wayland import APP_ID as LOCAL_BROWSER
from wpe_wayland import local_sites, media_fixture, stop, until

APP = "org.omarchy.streamhub-youtube"
HUB = "streamhub"
# Pixel geometry measured on the private TV seats. Width, columns, cell width
# and cell height. A source can be larger or smaller than either display.
TV_GRIDS = {720: (1280, 4, 310, 251), 1080: (1920, 6, 313, 253)}
PUBLIC_SAMPLES = {
    "mars": "NASA Perseverance landing on Mars official",
    "broadcast": "Watch NASA's Perseverance Rover Land on Mars! official NASA broadcast 2021",
    "orbit": "NASA 4K Earth Views from Space Earth Orbit one hour NASA",
    "motion": "Big Buck Bunny 60fps 4K Official Blender Foundation Short Film",
}


def test(args, root, cleanup):
    os.umask(0o077)
    env = dict(
        PATH="/usr/bin:/bin",
        HOME=str(root),
        LC_ALL="C.UTF-8",
        TMPDIR=str(root),
        XDG_RUNTIME_DIR=str(root),
        NO_AT_BRIDGE="1",
        GIO_USE_VFS="local",
        GSETTINGS_BACKEND="memory",
        XDG_DATA_HOME=str(root / "data"),
        XDG_CACHE_HOME=str(root / "cache"),
        XDG_STATE_HOME=str(root / "state"),
        XDG_CONFIG_HOME=str(root / "config"),
        DBUS_SESSION_BUS_ADDRESS="unix:path=" + str(root / "bus"),
        DBUS_SYSTEM_BUS_ADDRESS="unix:path=" + str(root / "no-system"),
        WLR_BACKENDS="headless",
        WLR_HEADLESS_OUTPUTS="1",
        WLR_RENDERER="pixman",
        WLR_LIBINPUT_NO_DEVICES="1",
        LIBGL_ALWAYS_SOFTWARE="1",
        LP_NUM_THREADS="2",
        QT_QPA_PLATFORM="wayland",
        STREAMHUB_FORM_FACTOR=args.form,
    )
    tv_width, columns, cell_width, cell_height = TV_GRIDS[args.display_height]
    tv_size = (tv_width, args.display_height)
    layout = dict(tv=f"{tv_width}x{args.display_height}", desktop="1920x1080",
                  laptop="1366x768", phone="375x667", tablet="768x1024")

    if args.render_node:
        env.pop("LIBGL_ALWAYS_SOFTWARE")
        env.update(WLR_RENDERER="gles2", WLR_RENDER_DRM_DEVICE=str(args.render_node))
    playback = args.play_public or args.controls_fps or args.web_audio
    if playback:
        null = root / "null.conf"
        # ALSA's null PCM consumes audio faster than a real clock. Test the
        # no-sink case by default. Keep the null PCM for comparisons.
        null.write_text("pcm.!default { type null }\n" if args.null_pcm else "")
        env.update(
            ALSA_CONFIG_PATH=str(null),
            PULSE_SERVER="unix:" + str(root / "silent"),
            STREAMHUB_MAX_HEIGHT=str(args.height),
        )
    samples = []
    timings = []

    def record(stream):
        # Never persist browser diagnostics, metadata or media URLs.
        with stream:
            for line in stream:
                if not line.startswith((b"streamhub-stats ", b"streamhub-event ")):
                    continue
                try:
                    sample = json.loads(line.split(b" ", 1)[1])
                    if line.startswith(b"streamhub-event "):
                        if sample["event"] in (
                            "loaded",
                            "cache-start",
                            "cache-end",
                            "save",
                            "open",
                            "open-split",
                            "open-error",
                            "audio-unavailable",
                            "playback-error",
                            "http-403",
                            "http-429",
                            "http-4xx",
                            "http-5xx",
                        ):
                            timings.append(
                                {
                                    "event": sample["event"],
                                    "elapsed_ms": int(sample["elapsed_ms"]),
                                    "duration_us": int(sample.get("duration_us", 0)),
                                }
                            )
                        continue
                    parsed = {
                        key: float(sample[key])
                        for key in (
                            "elapsed_ms",
                            "properties_ms",
                            "first_ms",
                            "frames",
                            "cpu",
                            "rss_mib",
                            "position",
                            "height",
                            "frame-drop-count",
                            "decoder-frame-drop-count",
                            "estimated-vf-fps",
                            "avsync",
                            "video-timing-offset",
                            "demuxer-cache-duration",
                            "cache-speed",
                            "total-bytes",
                            "fw-bytes",
                            "render_us",
                        )
                        if sample.get(key) not in (None, "", "-")
                    }
                    if parsed.get("height") and parsed.get("frames"):
                        for codec in ("H.264", "VP9", "AV1", "HEVC"):
                            if str(sample.get("video-codec", "")).startswith(codec):
                                parsed["codec"] = codec
                        decoder = sample.get("hwdec-current", "")
                        if decoder in ("vaapi-copy", "vaapi", "vdpau", "no", "vulkan", "vulkan-copy"):
                            parsed["decoder"] = decoder
                        samples.append(parsed)
                except (ValueError, TypeError, AttributeError, KeyError):
                    continue

    def spawn(*cmd, measure=False):
        proc = sp.Popen(
            cmd,
            cwd=root,
            env={**env, "STREAMHUB_STATS": "1"} if measure else env,
            stdin=sp.DEVNULL,
            stdout=sp.DEVNULL,
            stderr=sp.PIPE if measure else sp.DEVNULL,
        )
        if measure:
            reader = threading.Thread(target=record, args=(proc.stderr,), daemon=True)
            reader.start()
            cleanup.callback(reader.join, 2)
        cleanup.callback(stop, proc)
        return proc

    def call(*cmd):
        return sp.check_output(cmd, cwd=root, env=env, timeout=6, stderr=sp.DEVNULL)

    def prop(name):
        return (
            call(
                "busctl",
                "--user",
                "get-property",
                "org.mpris.MediaPlayer2.streamhub",
                "/org/mpris/MediaPlayer2",
                "org.mpris.MediaPlayer2",
                name,
            )
            .decode()
            .strip()
            .split('"')[1]
        )

    def apps():
        def clients(node):
            if node.get("app_id"):
                yield node
            for child in node["nodes"] + node["floating_nodes"]:
                yield from clients(child)

        return list(clients(json.loads(call("swaymsg", "-rt", "get_tree"))))

    def key(name):
        assert len(apps()) == 1 and apps()[0]["focused"]
        call("wtype", "-s", "220", "-P", name, "-s", "60", "-p", name, "-s", "120")

    def identity(expected):
        clients = apps()
        if len(clients) != 1:
            return False
        w = clients[0]
        return (
            w["app_id"] == expected
            and w["pid"] == owner.pid
            and w["focused"]
            and w["name"] == ("YouTube" if expected == APP else "StreamHub")
            and prop("DesktopEntry") == expected
            and prop("Identity") == w["name"]
        )

    def verify(expected):
        try:
            until(lambda: identity(expected), "focused launcher and MPRIS identity", 7)
        except RuntimeError:
            print(
                "Windows", [(w["app_id"], w["name"], w["focused"], w["pid"] == owner.pid) for w in apps()]
            )
            if owner.poll() is None:
                print("DesktopEntry", prop("DesktopEntry"), "Identity", prop("Identity"))
            raise

    def shot(label):
        # Default zlib compression can spend several seconds on a busy
        # Full HD video frame. Keep the lossless pixels and the deadline.
        frame = call("grim", "-l", "1", "-")
        assert frame.startswith(b"\x89PNG")
        if playback:
            assert struct.unpack_from(">II", frame, 16) == tv_size, "unexpected screenshot size"
            if label in ("playing", "controls-closed"):
                window, = apps()
                rect = window["rect"]
                assert (rect["width"], rect["height"]) == tv_size, "player did not fill the display"
        if args.out:
            args.out.mkdir(parents=True, exist_ok=True, mode=0o700)
            (args.out / ("native-" + args.form + "-" + label + ".png")).write_bytes(frame)
        return frame

    # With the private empty profile, the first row starts at y=140.
    # Sample only the default theme's solid border stripe, never thumbnail pixels.
    def column(row=0):
        ppm = call("grim", "-g", f"0,{140 + row * cell_height} {tv_width}x3", "-t", "ppm", "-")
        pixels = ppm.split(b"\n255\n", 1)[-1]
        if len(pixels) != tv_width * 3 * 3:
            raise RuntimeError("Unexpected focus capture size")
        stripe = pixels[tv_width * 3 : tv_width * 6]
        matches = [
            i for i in range(columns)
            if stripe[(50 + i * cell_width) * 3 : (292 + i * cell_width) * 3] == b"\xff\xd6\x0a" * 242
        ]
        return matches[0] if len(matches) == 1 else None

    def revisit_categories(pid):
        """Verify the actual public feed, first card and cache on a private 720p seat."""
        def title():
            # The first two title lines, excluding the duration and the
            # thumbnail. Never print the rendered text or a video identifier.
            pixels = call("grim", "-g", "28,317 292x42", "-t", "ppm", "-").split(b"\n255\n", 1)[-1]
            assert len(pixels) == 292 * 42 * 3
            return pixels

        def matches(frame, expected):
            # A few glyph-edge pixels can change when Qt rebuilds its text
            # atlas. Require at least 99% of the colour channels to agree.
            return sum(a != b for a, b in zip(frame, expected)) <= len(frame) // 100

        cache = root / "cache/streamhub/feeds.json"
        def populated(name):
            return cache.is_file() and json.loads(cache.read_bytes()).get(name) and column() == 0

        until(lambda: populated("Trending"), "first public category", 12)
        first = title()
        with receiver_session(args.receiver, root, env, pid, timed=True) as wire:
            wire.expect(b"State Home " + wire.sink + b" 0")
            def switch(direction):
                wire.navigate(b"Up")
                until(lambda: column() is None, "category row focus")
                wire.navigate(direction)
                start = time.monotonic_ns()
                wire.navigate(b"Select")
                return start

            switch(b"Right")
            until(lambda: populated("Tech") and not matches(title(), first), "second public category", 12)
            second = title()
            assert not matches(first, second)
            shot("category-tech")
            original = cache.stat()
            times = []
            for i in range(12):
                expected = first if i % 2 == 0 else second
                start = switch(b"Left" if i % 2 == 0 else b"Right")
                while not matches(title(), expected):
                    if time.monotonic_ns() - start > 2_000_000_000:
                        shot("category-failure")
                        raise RuntimeError("expected cached first card did not return")
                times.append(round((time.monotonic_ns() - start) / 1e6, 2))
                assert column() == 0
                if i == 0:
                    shot("category-trending")
            time.sleep(0.5)
            current = cache.stat()
            assert (original.st_ino, original.st_mtime_ns) == (current.st_ino, current.st_mtime_ns)
        metrics = dict(visits=len(times), samples_ms=times, median_ms=statistics.median(times),
                       max_ms=max(times), cache_unchanged=True)
        if args.out:
            (args.out / "categories.json").write_text(json.dumps(metrics, indent=2) + "\n")
        print("PASS 12 public category returns, first card, focus and stable feed file", metrics, flush=True)

    def measure_navigation(pid):
        """Time a v2 direction through the receiver to a visible 720p focus border."""

        until(lambda: column() == 0, "first focused result on a populated home page", 10)
        samples = []
        with receiver_session(args.receiver, root, env, pid, timed=True) as wire:
            wire.expect(b"State Home " + wire.sink + b" 0")
            current = 0
            for cycle in range(10):
                for step in (1, -1):
                    button = b"Right" if step > 0 else b"Left"
                    for _ in range(3):
                        start = time.monotonic()
                        wire.navigate(button)
                        current += step
                        while column() != current:
                            if time.monotonic() > start + 1.5:
                                shot("navigation-failure")
                                raise RuntimeError("One direction did not move exactly one card")
                        samples.append(round((time.monotonic() - start) * 1000, 2))
                    if cycle == 0:
                        shot(f"column-{current}")
                    wire.navigate(button)
                    time.sleep(0.05)
                    assert column() == current, "horizontal navigation wrapped at edge"
        result = dict(
            samples_ms=samples,
            boundaries=20,
            median_ms=statistics.median(samples),
            p95_ms=sorted(samples)[56],
            max_ms=max(samples),
        )
        if args.out:
            (args.out / "navigation.json").write_text(json.dumps(result, indent=2) + "\n")
        print(
            "PASS 60 receiver moves and 20 boundaries, local command to captured border in ms",
            result["median_ms"],
            result["p95_ms"],
            result["max_ms"],
            flush=True,
        )

    def check_handoff(player, props, playing, servers):
        """Launch the real TV browser on a second private workspace during playback."""
        flow = media_fixture(root, cleanup, call, servers, audio=True)
        flow.retry.set()

        def media_position():
            return int(props.Get("org.mpris.MediaPlayer2.Player", "Position")) / 1e6

        def focused_web():
            return any(
                w["pid"] == browser.pid and w["app_id"] == LOCAL_BROWSER and w["focused"] for w in apps()
            )

        call("swaymsg", "workspace number 2")
        until(lambda: not any(w["focused"] for w in apps()), "new workspace")
        time.sleep(0.5)
        assert playing() == "Playing", "workspace change interrupted the native player"
        browser = spawn(args.build / "streamhub-wpe", "--provider", "jellyfin")
        try:
            until(focused_web, "direct web app", 15)
            until(lambda: "play-ready" in flow.events, "web player ready", 12)
            print("After browser launch", playing(), flush=True)
            assert focused_web()
            call("wtype", "-s", "240", "-k", "Return", "-s", "100")
            until(lambda: flow.played or flow.error, "local web playback", 15)
            assert not flow.error and "trusted-click" in flow.events
            assert playing() == "Playing", "muted preview paused the native player"
            assert focused_web()
            call("wtype", "-s", "240", "-k", "u", "-s", "100")
            until(lambda: "unmuted" in flow.events, "web unmute")
            time.sleep(0.5)
            before, count = media_position(), len(flow.played)
            time.sleep(3)
            assert focused_web() and len(flow.played) > count
            shot("web-playing")
            tree = descendant_sample(browser.pid)
            assert len(tree) > 1
            delta = media_position() - before
            print("Native seconds advanced behind web player", round(delta, 2), playing(), flush=True)
            if playing() == "Paused":
                call("swaymsg", "workspace number 1")
                until(lambda: any(w["pid"] == owner.pid and w["focused"] for w in apps()), "native return")
                assert playing() == "Paused", "native resume without intent"
                paused = flow.events.count("paused")
                player.Play()
                until(lambda: playing() == "Playing" and media_position() > before + 0.5, "native resume")
                until(lambda: flow.events.count("paused") > paused, "inactive browser paused")
                shot("after-web")
                call("swaymsg", "workspace number 2")
                until(focused_web, "browser return")
            call("wtype", "-s", "240", "-k", "Menu", "-s", "100")
            assert browser.wait(6) == 0
        finally:
            stop(browser)
            flow.done.set()
            call("swaymsg", "workspace number 1")
            verify(APP)
        assert abs(delta) < 0.5 and playing() == "Playing" and "paused" in flow.events
        until(lambda: not survivors_of(tree), "web subprocess cleanup", 5)
        resource = process_sample(owner.pid)
        print("PASS web handoff, paused background native player, explicit resume and cleanup", flush=True)
        return {
            "native_pss_kib": resource["pss_kib"],
            "threads": resource["threads"],
            "web_processes": len(tree),
            "web_pss_kib": sum(v[2] for v in tree.values())
            if all(v[2] is not None for v in tree.values())
            else None,
            "elapsed_in_background": round(delta, 3),
            "survivors": 0,
        }

    bus_config = "--session"
    if args.desktop_entries:
        # gtk-launch can auto-start the host's document portal on a regular
        # session bus. Its FUSE mount can outlive the test directory. These
        # shortcuts only need the peers we start on this private seat.
        config = root / "launcher-bus.conf"
        config.write_text("""<busconfig>
  <type>session</type><listen>unix:tmpdir=/tmp</listen><auth>EXTERNAL</auth>
  <policy context="default">
    <allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/>
  </policy>
</busconfig>""")
        bus_config = "--config-file=" + str(config)
    spawn("dbus-daemon", bus_config, "--nofork", "--address=" + env["DBUS_SESSION_BUS_ADDRESS"])
    until(lambda: (root / "bus").is_socket(), "session bus")
    if args.clocked_audio or args.controls_fps or args.web_audio:
        # Only the policy manager is started. It has no hardware, capture or
        # Bluetooth monitors. All sockets and the isolated sink live in root.
        assert Path(env["XDG_RUNTIME_DIR"]) == root
        env.update(
            PIPEWIRE_RUNTIME_DIR=str(root),
            PIPEWIRE_REMOTE="pipewire-0",
            PULSE_SERVER="unix:" + str(root / "pulse/native"),
            PULSE_SINK="StreamHubFixture",
        )
        extra = root / "config/pipewire/pipewire.conf.d"
        extra.mkdir(parents=True, exist_ok=True)
        (extra / "streamhub.conf").write_text("""
context.objects = [
  { factory = adapter
    args = { factory.name = support.null-audio-sink
             node.name = "StreamHubFixture"
             media.class = "Audio/Sink"
             audio.position = "FL,FR" } }
]
""")
        spawn("pipewire")
        until(lambda: (root / "pipewire-0").is_socket(), "private PipeWire")
        spawn("wireplumber", "--profile", "policy")
        spawn("pipewire-pulse")
        until(lambda: (root / "pulse/native").is_socket(), "private PulseAudio socket")

        def virtual_sink():
            sinks = json.loads(call("pactl", "-f", "json", "list", "sinks"))
            assert all(s["name"] in ("StreamHubFixture", "auto_null") for s in sinks)
            return next((s for s in sinks if s["name"] == "StreamHubFixture"), None)

        def check_audio():
            sink = virtual_sink()
            assert sink and sink["state"] == "RUNNING", "private audio clock inactive"
            streams = json.loads(call("pactl", "-f", "json", "list", "sink-inputs"))
            assert any(s["sink"] == sink["index"] and not s["corked"] for s in streams), "no audio stream"
            print("PASS private PipeWire sink running with an uncorked stream", flush=True)

        until(virtual_sink, "clocked virtual sink")
    config = root / "sway.conf"
    mode = layout[args.form] + ("@60Hz" if playback else "")
    config.write_text(
        f"output * mode {mode}\nseat * hide_cursor 200\ndefault_border none\n"
        "xwayland disable\nfocus_on_window_activation focus\n"
    )
    spawn("sway", "-c", config)
    display = until(lambda: next((p for p in root.glob("wayland-*") if p.is_socket()), None), "display")
    ipc = until(lambda: next((p for p in root.glob("sway-ipc.*") if p.is_socket()), None), "compositor")
    env.update(WAYLAND_DISPLAY=display.name, SWAYSOCK=str(ipc))
    outputs = json.loads(call("swaymsg", "-rt", "get_outputs"))
    assert len(outputs) == 1 and outputs[0]["name"].startswith("HEADLESS-") and not apps()
    if playback:
        current = outputs[0]["current_mode"]
        assert (current["width"], current["height"], current["refresh"]) == (*tv_size, 60000)
        print("Private playback display", mode, flush=True)
    if args.web_audio:
        # A web page can show a real AAC track and advance its video clock
        # even when GStreamer has fallen back to a silent output.
        servers = local_sites(cleanup)
        flow = media_fixture(root, cleanup, call, servers, audio=True)
        flow.retry.set()
        browser = spawn(args.build / "streamhub-wpe", "--provider", "jellyfin")
        until(lambda: "play-ready" in flow.events, "local browser ready", 15)
        assert apps()[0]["pid"] == browser.pid and apps()[0]["app_id"] == LOCAL_BROWSER
        key("Return")
        until(lambda: flow.played or flow.error, "local web playback", 15)
        assert not flow.error and "trusted-click" in flow.events
        key("u")
        until(lambda: "unmuted" in flow.events, "web unmute")
        assert "tracks-no" not in flow.events
        before = len(flow.played)
        until(lambda: virtual_sink()["state"] == "RUNNING", "web audio reaching PipeWire", 7)
        check_audio()
        until(lambda: len(flow.played) >= before + 3, "web frames advancing with sound", 7)
        check_audio()
        shot("web-audio")
        key("Menu")
        assert browser.wait(8) == 0
        until(lambda: not apps(), "web player cleanup")
        until(lambda: not json.loads(call("pactl", "-f", "json", "list", "sink-inputs")),
              "web audio stream cleanup")
        print("PASS local WPE playback, PipeWire stream and cleanup")
        return
    if args.controls_fps:
        from playback_controls import control_clip, measure_menu
        env.update(STREAMHUB_BENCH_FILE=control_clip(root, env, args.controls_fps, height=args.height),
                   STREAMHUB_BENCH_SECONDS="20")
        spawn("wtype", "-s", "35000")
        owner = spawn(args.build / "streamhub-youtube", "--tv", "--stats", measure=True)
        until(lambda: len(samples) >= 2 and samples[-1]["frames"] > 10, "local fixture", 9)
        assert any(p.resolve() == args.render_node for p in Path(f"/proc/{owner.pid}/fd").iterdir())
        check_audio()
        measure_menu(owner, samples, call, shot, args.out, args.controls_fps,
                     height=args.height, display=tv_size)
        until(lambda: not apps(), "local player cleanup")
        return
    spawn("wtype", "-s", str(90000 + 1000 * (args.sustain_seconds + args.observe_seconds)
                             + 30000 * (args.launch_cycles - 1 + args.play_cycles - 1)))
    time.sleep(0.3)
    if args.desktop_entries:
        # Use the real .desktop files with a private registry. Only the
        # dispatcher is on PATH. It must find the players via its own prefix.
        prefix = args.build.parent
        data = root / "data"
        (data / "applications").mkdir(parents=True, exist_ok=True)
        (root / "bin").mkdir()
        icons = Path("icons/hicolor/scalable/apps")
        (data / icons).mkdir(parents=True)
        (root / "no-pcm").touch()
        env.update(
            PATH=str(root / "bin") + ":/usr/bin:/bin",
            GDK_BACKEND="wayland",
            ALSA_CONFIG_PATH=str(root / "no-pcm"),
            PULSE_SERVER="unix:" + str(root / "silent"),
        )
        checks = []
        launcher = args.build / "streamhub-open"
        if not args.previous_entries:
            assert os.access(launcher, os.X_OK)
            (root / "bin" / launcher.name).symlink_to(launcher)
        shortcuts = [
            (APP, "YouTube", "streamhub-youtube", "--youtube"),
            ("org.omarchy.streamhub-iplayer", "BBC iPlayer", "streamhub-wpe --provider iplayer", "--provider iplayer"),
        ]
        if args.hub_only:
            shortcuts = [(HUB, "StreamHub", "streamhub", "--hub")]
        for ident, _, command, options in shortcuts:
            binary = args.build / command.split()[0]
            relative = Path("applications") / (ident + ".desktop")
            entry = prefix / "share" / relative
            call("desktop-file-validate", entry)
            lines = entry.read_text().splitlines()
            managed = "X-StreamHub-Managed=true" in lines
            icon = icons / (ident + ("-managed" if managed else "") + ".svg")
            if args.previous_entries:
                assert "Exec=" + command in lines and "TryExec=" + binary.name in lines
                (root / "bin" / binary.name).symlink_to(binary)
            else:
                assert "Exec=streamhub-open " + options in lines and "TryExec=streamhub-open" in lines
            assert "Icon=" + icon.stem in lines
            assert (prefix / "share" / icon).is_file() and os.access(binary, os.X_OK)
            (data / relative).symlink_to(entry)
            (data / icon).symlink_to(prefix / "share" / icon)

        if args.switch_entries:
            from provider_switch import switch_entries
            switch_entries(args, shortcuts, spawn, call, apps, shot, root, env)
            return

        if args.reopen_cycles:
            observer = cleanup.enter_context(ThreadPoolExecutor(max_workers=1))

        def reopens(label, window, mapped, command, options):
            """Compare both Exec commands on the same running window.

            Wall times start immediately before spawn, after any settling.
            exit_ms ends at observed pidfd readiness. cpu_ms is user + system
            CPU charged by wait4 to that PID, excluding our concurrent probes.
            Independently, focus_ms ends at the first Sway query reporting
            the focused owner and captured_ms at the first changed top-left
            256x128 capture after focus. Both include observation overhead.
            None of these times measures physical panel presentation.
            """
            def capture():
                # Capture the top bar at native scale. Downsampling an entire
                # output here would time the image filter on each sample.
                return call("grim", "-g", "0,0 256x128", "-t", "ppm", "-")

            def observe(t0, empty):
                while not (current := mapped()):
                    assert time.monotonic_ns() - t0 < 4_000_000_000, "no focus"
                    time.sleep(0.002)
                focused = (time.monotonic_ns() - t0) / 1e6
                assert current["pid"] == window["pid"], "different playback owner"
                while capture() == empty:
                    assert time.monotonic_ns() - t0 < 4_000_000_000, "no visible return"
                return focused, (time.monotonic_ns() - t0) / 1e6

            trials = []
            for i in range(args.reopen_cycles):
                commands = [("direct", command.split()), ("shortcut", [launcher, *options.split()])]
                for mode, cmd in (reversed(commands) if i % 2 else commands):
                    call("swaymsg", "-q", "workspace number 2")
                    assert not mapped()
                    empty = capture()
                    if args.reopen_settle_ms:
                        time.sleep(args.reopen_settle_ms / 1000)
                        assert not mapped(), "previous activation stole focus"
                    t0 = time.monotonic_ns()
                    child = spawn(args.build / cmd[0], *cmd[1:])
                    fd = os.pidfd_open(child.pid)
                    try:
                        observation = observer.submit(observe, t0, empty)
                        assert select.select([fd], [], [], 8)[0], "second launch did not return"
                        elapsed = (time.monotonic_ns() - t0) / 1e6
                    finally:
                        os.close(fd)
                    _, status, usage = os.wait4(child.pid, 0)
                    # wait4 reaped this child. Keep Popen cleanup from waiting again.
                    child.returncode = os.waitstatus_to_exitcode(status)
                    assert child.returncode == 0
                    cpu = (usage.ru_utime + usage.ru_stime) * 1000
                    focused, visible = observation.result()
                    current = mapped()
                    assert current and current["pid"] == window["pid"], "different playback owner"
                    trials.append(dict(mode=mode, exit_ms=round(elapsed, 3), cpu_ms=round(cpu, 3),
                                       focus_ms=round(focused, 3), captured_ms=round(visible, 3)))
            # Check the actual desktop registry too, outside the timed pairs.
            call("swaymsg", "-q", "workspace number 2")
            assert not mapped()
            assert spawn("gtk-launch", window["app_id"]).wait(7) == 0
            assert until(mapped, "desktop refocus", 5)["pid"] == window["pid"]
            returned = shot(label + "-reopened")
            assert returned, "empty refocus screenshot"
            if args.out:
                (args.out / (label + "-reopens.json")).write_text(json.dumps(trials, indent=2) + "\n")
            for mode in ("direct", "shortcut"):
                values = [t for t in trials if t["mode"] == mode]
                print("PASS", label, mode, len(values), "reopens, medians",
                      {k: round(statistics.median(t[k] for t in values), 2)
                       for k in ("exit_ms", "cpu_ms", "focus_ms", "captured_ms")}, flush=True)

        def check_shortcut(ident, title, command, options, cycle):
            binary = args.build / command.split()[0]
            label = ident if cycle == 1 else f"{ident}-{cycle:02d}"
            assert not apps()
            start = time.monotonic()
            assert spawn("gtk-launch", ident).wait(7) == 0

            def mapped():
                windows = apps()
                if len(windows) == 1 and windows[0]["focused"] and windows[0]["app_id"] == ident:
                    return windows[0]

            window = until(mapped, "desktop entry to focused Wayland window", 18)
            ms = round((time.monotonic() - start) * 1000)
            assert Path(f"/proc/{window['pid']}/exe").samefile(binary)
            assert window["name"] == title
            if args.form == "tv":
                assert window["fullscreen_mode"]
            native_entry = ident in (APP, HUB)
            time.sleep(3 if native_entry else 8)
            assert mapped() and mapped()["pid"] == window["pid"]
            first_frame = shot(label)
            tree = descendant_sample(window["pid"])
            assert tree
            if args.reopen_cycles:
                reopens(label, window, mapped, command, options)
            key("slash" if native_entry else "Tab")
            time.sleep(0.35)
            assert first_frame != shot(label + "-input"), "no visible response to key"
            if native_entry:
                key("Escape")
                key("q")
            else:
                key("Menu")
            until(lambda: not apps() and not survivors_of(tree), "launcher process cleanup", 8)
            pss = sum(v[2] for v in tree.values()) if all(v[2] is not None for v in tree.values()) else None
            checks.append(
                dict(entry=ident, cycle=cycle, map_ms=ms, processes=len(tree), pss_kib=pss, survivors=0)
            )
            print("PASS desktop entry", ident, args.form, ms, "ms, visible input and exit", flush=True)

        for cycle in range(1, args.launch_cycles + 1):
            for shortcut in shortcuts:
                check_shortcut(*shortcut, cycle)
                if args.out:
                    (args.out / "entries.json").write_text(json.dumps(checks, indent=2) + "\n")
        return
    native = args.build / "streamhub-youtube"
    hub = args.build / "streamhub"
    icon = Path(env["XDG_DATA_HOME"]) / "icons/hicolor/scalable/apps/streamhub.svg"
    if args.hub_first:
        icon.parent.mkdir(parents=True, exist_ok=True)
        icon.write_bytes(b'<svg xmlns="http://www.w3.org/2000/svg"><title>Custom</title></svg>')
        before_icon = (icon.stat().st_mtime_ns, icon.read_bytes())
    first = HUB if args.hub_first else APP
    start = time.monotonic()
    owner = spawn(
        hub if args.hub_first else native,
        *(["--stats"] if args.play_public else []),
        measure=args.play_public,
    )
    verify(first)
    if args.render_node:
        drm = [p for p in Path(f"/proc/{owner.pid}/fd").iterdir() if p.resolve() == args.render_node]
        assert drm, "Qt has no open render descriptor"
        print("Qt opened", args.render_node)
    print(args.form, "first map and identity", round((time.monotonic() - start) * 1000), "ms", flush=True)
    if args.hub_first:
        assert before_icon == (icon.stat().st_mtime_ns, icon.read_bytes()), "Hub startup changed a desktop icon"
        assert spawn(native).wait(8) == 0
        verify(APP)
    if not args.hub_first:
        # The lightweight entry has no Chromium dependency or WebEngine process.
        assert "WebEngine" not in Path(f"/proc/{owner.pid}/maps").read_text()
    time.sleep(1.3)
    home = shot("home")
    status = Path(f"/proc/{owner.pid}/smaps_rollup").read_text()
    pss = next(int(line.split()[1]) for line in status.splitlines() if line.startswith("Pss:"))
    print("Home PSS MiB", round(pss / 1024, 1), flush=True)
    if args.receiver and not args.play_public:
        measure_navigation(owner.pid)
        if args.category_revisits:
            revisit_categories(owner.pid)
    key("slash")
    assert home != shot("search"), "search was invisible"
    if args.play_public:
        # One persistent bus peer owns the keyboard grant, just like the remote.
        # Don't expose queries, metadata, session numbers or media URLs.
        import dbus

        client = dbus.bus.BusConnection(env["DBUS_SESSION_BUS_ADDRESS"])
        obj = client.get_object("org.mpris.MediaPlayer2.streamhub", "/org/mpris/MediaPlayer2")
        properties = dbus.Interface(obj, "org.freedesktop.DBus.Properties")
        player = dbus.Interface(obj, "org.mpris.MediaPlayer2.Player")
        remote = dbus.Interface(obj, "org.omarchy.StreamHub")
        token = properties.Get("org.omarchy.StreamHub", "SearchSession")
        assert token

        def receiver():
            if args.receiver:
                return receiver_session(args.receiver, root, env, owner.pid)
            return nullcontext(None)

        def remote_sample(pid):
            snapshot = process_sample(pid)
            snapshot["fds"] = len(list(Path(f"/proc/{pid}/fd").iterdir()))
            return snapshot

        def editing_snapshot():
            time.sleep(0.25)
            shot("remote")

        query = PUBLIC_SAMPLES[args.public_sample or ("broadcast" if args.sustain_seconds else "mars")]
        if args.receiver:
            insert_search(args.receiver, root, env, owner.pid, query, native=True, on_edit=editing_snapshot)
            print("PASS native receiver edit, submission and stale command rejection", flush=True)
        else:
            assert remote.RemoteEditing(token, True)
            editing_snapshot()
            assert remote.SearchText(token, query, True)
        assert not remote.SearchText(token, "late", True)
        time.sleep(4)
        until(lambda: column() == 0, "first visible search result", 8)
        index = args.result_index
        if args.match_duration:
            # The ordering of public results changes. Match the visible duration
            # badges on the first two rows. Stay inside the dark rectangle or
            # a bright thumbnail can turn into spurious digits.
            picture = shot("choices")
            index = None
            badge_width = 9 * len(args.match_duration) + 8
            for i in range(columns * 2):
                row, col = divmod(i, columns)
                x = (col + 1) * cell_width + 5 - badge_width
                y = (row + 1) * cell_height + 29
                crop = f"{badge_width}x22+{x}+{y}"
                badge = sp.check_output(
                    [
                        "magick",
                        "-",
                        "-crop",
                        crop,
                        "+repage",
                        "-resize",
                        "400%",
                        "-colorspace",
                        "gray",
                        "-threshold",
                        "60%",
                        "-negate",
                        "png:-",
                    ],
                    input=picture,
                    env=env,
                    cwd=root,
                    timeout=5,
                    stderr=sp.DEVNULL,
                )
                digits = (
                    sp.check_output(
                        [
                            "tesseract",
                            "stdin",
                            "stdout",
                            "--psm",
                            "7",
                            "-c",
                            "tessedit_char_whitelist=0123456789:",
                        ],
                        input=badge,
                        env={**env, "OMP_THREAD_LIMIT": "1"},
                        cwd=root,
                        timeout=5,
                        stderr=sp.DEVNULL,
                    )
                    .decode()
                    .strip()
                )
                if digits == args.match_duration:
                    index = i
                    break
            if index is None:
                raise RuntimeError("No matching duration in the visible results")

        attempt_start = len(timings)

        def start_result(wire):
            nonlocal attempt_start
            attempt_start = len(timings)
            if wire:
                wire.navigate(b"Select")
                wire.video_state(paused=False)
            else:
                key("Return")

        def check_height():
            if args.require_height:
                for sample in samples:
                    if sample["height"] != args.height:
                        raise RuntimeError(f"Requested {args.height}p, received {sample['height']:g}p")

        playing = lambda: str(properties.Get("org.mpris.MediaPlayer2.Player", "PlaybackStatus"))
        try:
            with receiver() as wire:
                if wire:
                    wire.expect(b"State Home " + wire.sink + b" 0")
                for _ in range(index // columns):
                    wire.navigate(b"Down") if wire else key("Down")
                for _ in range(index % columns):
                    wire.navigate(b"Right") if wire else key("Right")
                # A partial row clamps focus to the last available card.
                until(lambda: column(index // columns) == index % columns, "focused requested result", 3)
                shot("results")
                start_result(wire)
            time.sleep(1)
            shot("resolving")
            until(lambda: playing() == "Playing", "public playback", 16)
            if args.match_duration:
                expected = 0
                for part in args.match_duration.split(":"):
                    expected = 60 * expected + int(part)
                meta = properties.Get("org.mpris.MediaPlayer2.Player", "Metadata")
                seconds = int(meta.get("mpris:length", 0)) / 1e6
                del meta
                if abs(seconds - expected) > 2:
                    raise RuntimeError("Selected duration did not match the visible badge")
            time.sleep(args.observe_seconds)
            shot("playing")
            assert len(samples) >= 3 and samples[-1]["position"] > samples[0]["position"], "stalled clock"
            assert samples[-1]["frames"] > samples[0]["frames"], "no advancing frames"
            check_height()
            if args.sustain_seconds:
                # Keep only counters from this private player, even if a
                # changing public results order selects an unexpected video.
                interface = "org.mpris.MediaPlayer2.Player"
                track = properties.Get(interface, "Metadata")
                if int(track.get("mpris:length", 0)) / 1e6 < args.sustain_seconds + 25:
                    raise RuntimeError("Select a longer result for this run")
                track_id = track.get("mpris:trackid")
                del track
                before = samples[-1]
                # Exercise a remote peer leaving with playback in progress.
                client.close()
                time.sleep(4)
                client = dbus.bus.BusConnection(env["DBUS_SESSION_BUS_ADDRESS"])
                obj = client.get_object("org.mpris.MediaPlayer2.streamhub", "/org/mpris/MediaPlayer2")
                properties = dbus.Interface(obj, "org.freedesktop.DBus.Properties")
                player = dbus.Interface(obj, interface)
                remote = dbus.Interface(obj, "org.omarchy.StreamHub")
                assert not remote.SearchText(token, "late", True)
                assert playing() == "Playing" and samples[-1]["position"] > before["position"] + 1
                assert samples[-1]["frames"] > before["frames"], "video stalled during disconnect"
                print(
                    "PASS progress after bus peer disconnect and stale edit rejection on reconnect",
                    flush=True,
                )
                start = time.monotonic()
                last_progress = start
                previous = samples[-1]
                resources = []
                usage = []
                next_checkpoint = 0
                with receiver() as connected:
                    if connected:
                        connected.video_state(paused=False)
                    while True:
                        time.sleep(2)
                        now = time.monotonic()
                        elapsed = now - start
                        current = samples[-1]
                        if current["position"] > previous["position"] and current["frames"] > previous["frames"]:
                            last_progress = now
                        if (
                            current["position"] < previous["position"] - 1
                            or current["frames"] < previous["frames"]
                            or now - last_progress > 15
                            or owner.poll() is not None
                        ):
                            raise RuntimeError("Unexpected reset or stall during sustained playback")
                        previous = current
                        if args.out:
                            usage.append(thread_sample(owner.pid))
                        if elapsed >= next_checkpoint or elapsed >= args.sustain_seconds:
                            check_height()
                            assert properties.Get(interface, "Metadata").get("mpris:trackid") == track_id
                            if args.clocked_audio:
                                assert virtual_sink()["state"] == "RUNNING"
                            if connected:
                                # Harmless stale text doubles as an ordered response
                                # barrier. Playback and focus must not change.
                                connected.send(b"Text 000000000000 0 stale")
                                connected.expect(b"Rejected")
                                assert playing() == "Playing"
                            print(
                                "Playback seconds",
                                round(elapsed),
                                "frames",
                                current["frames"],
                                "position",
                                round(current["position"], 1),
                                "MiB",
                                current["rss_mib"],
                                flush=True,
                            )
                            if args.out:
                                (args.out / "metrics.json").write_text(json.dumps(samples, indent=2) + "\n")
                                resource = process_sample(owner.pid)
                                resource["elapsed_s"] = round(elapsed, 3)
                                if connected:
                                    server = getattr(connected, "server_pid", connected.proc.pid)
                                    resource["receiver"] = remote_sample(server)
                                    if server != connected.proc.pid:
                                        resource["bridge"] = remote_sample(connected.proc.pid)
                                if args.render_node:
                                    resource["drm_ns"] = render_stats(owner.pid, args.render_node)
                                resources.append(resource)
                                (args.out / "resources.json").write_text(json.dumps(resources, indent=2) + "\n")
                                if next_checkpoint % 300 == 0:
                                    shot(f"sustained-{next_checkpoint:04d}")
                            next_checkpoint += 60
                        if elapsed >= args.sustain_seconds:
                            break
                if args.out:
                    (args.out / "threads.json").write_text(
                        json.dumps(thread_report(usage), indent=2) + "\n"
                    )
            print("Public playback before pause", json.dumps(samples[-1]), flush=True)
            split = drop_window(samples.copy())
            if split:
                print("Drop counters at first sample and increase since then", json.dumps(split), flush=True)
            if args.clocked_audio:
                check_audio()
            if args.out:
                (args.out / "metrics.json").write_text(json.dumps(samples, indent=2) + "\n")
                (args.out / "timings.json").write_text(json.dumps(timings, indent=2) + "\n")
            intervals = [
                (b["frames"] - a["frames"]) * 1000 / (b["elapsed_ms"] - a["elapsed_ms"])
                for a, b in zip(samples, samples[1:])
                if b["elapsed_ms"] - a["elapsed_ms"] > 750
            ]
            print(
                "Lowest sampled frame rate",
                round(min(intervals), 2) if intervals else "unavailable",
                "cache waits",
                sum(t["event"] == "cache-start" for t in timings),
                flush=True,
            )

            def position():
                return int(properties.Get("org.mpris.MediaPlayer2.Player", "Position"))

            with receiver() as wire:
                if wire:
                    # This connection has sent no commands. Playback must have
                    # advanced while detached and must stay on the same track.
                    flags = wire.video_state(paused=False)
                    assert playing() == "Playing" and flags & 2
                    wire.send(b"Play")
                    wire.video_state(paused=True)
                else:
                    player.PlayPause()
                until(lambda: playing() == "Paused", "pause")
                shot("paused")
                if properties.Get("org.mpris.MediaPlayer2.Player", "CanSeek"):
                    before = position()
                    step = 10_000_000 if wire else 5_000_000
                    for _ in range(3):
                        wire.send(b"Forward") if wire else player.Seek(dbus.Int64(step))
                        until(lambda: abs(position() - before - step) < 500_000, "seek")
                        wire.send(b"Rewind") if wire else player.Seek(dbus.Int64(-step))
                        until(lambda: abs(position() - before) < 500_000, "rewind")
                    print("PASS three forward and reverse pairs within 500 ms")
                if wire:
                    assert playing() == "Paused"
                    wire.send(b"Play")
                    wire.video_state(paused=False)
                else:
                    player.PlayPause()
                until(lambda: playing() == "Playing", "resume")
            resume_frames = samples[-1]["frames"]
            if args.receiver:
                detached = position()
                time.sleep(1.5)
                with receiver() as wire:
                    wire.video_state(paused=False)
                    assert playing() == "Playing" and position() > detached + 750_000
                    print("PASS receiver reconnect with advancing video and no repeated pause", flush=True)
            time.sleep(2)
            shot("resumed")
            assert samples[-1]["frames"] > resume_frames, "video stalled after resume"
            check_height()
            print("PASS live public start, pause, resume")
            if args.play_cycles > 1:
                # Reuse one playback owner. Traverse the first row in both
                # directions, retaining the selected card after every Back.
                runs = []
                direction = 1
                with receiver() as wire:
                    wire.video_state(paused=False)
                    for cycle in range(args.play_cycles):
                        if cycle:
                            if index in (0, columns - 1):
                                direction = 1 if index == 0 else -1
                            index += direction
                            wire.navigate(b"Right" if direction > 0 else b"Left")
                            until(lambda: column() == index, "focused next result", 3)
                            before = len(samples)
                            start_result(wire)
                            until(lambda: playing() == "Playing" and len(samples) >= before + 3
                                  and samples[-1]["frames"] > samples[before]["frames"]
                                  and samples[-1]["position"] > samples[before]["position"],
                                  "new video advancing", 12)
                        last = samples[-1]
                        shot(f"play-{cycle + 1:02}")
                        wire.navigate(b"Back")
                        wire.expect(b"State Home " + wire.sink + b" 0")
                        until(lambda: playing() == "Stopped" and column() == index, "return to card", 5)
                        time.sleep(0.6)
                        verify(APP)
                        assert column() == index, "lost selection on return"
                        shot(f"return-{cycle + 1:02}")
                        runs.append(dict(cycle=cycle + 1, column=index, last=last, idle=remote_sample(owner.pid)))
                        if args.out:
                            (args.out / "play-cycles.json").write_text(json.dumps(runs, indent=2) + "\n")
                        print("PASS playback and return", cycle + 1, "column", index, flush=True)
                assert not any(t["event"] == "playback-error" for t in timings)
            if args.switch_web:
                servers = local_sites(cleanup)
                switches = []
                for _ in range(args.cycles):
                    switches.append(check_handoff(player, properties, playing, servers))
                    if args.out:
                        (args.out / "handoffs.json").write_text(json.dumps(switches, indent=2) + "\n")
            if args.end_check:
                interface = "org.mpris.MediaPlayer2.Player"
                meta = properties.Get(interface, "Metadata")
                length = int(meta.get("mpris:length", 0))
                assert length > 15_000_000 and properties.Get(interface, "CanSeek")
                # MPRIS changes to Stopped while the Up Next card is still visible.
                # Read CanGoNext before EOF, when the player knows the current row.
                has_next = bool(properties.Get(interface, "CanGoNext"))
                loaded = sum(t["event"] == "loaded" for t in timings)
                player.SetPosition(meta["mpris:trackid"], dbus.Int64(length - 6_000_000))
                del meta
                until(lambda: position() >= length - 7_000_000, "seek near end", 10)
                until(lambda: position() >= length - 1_500_000, "final video frames", 10)
                until(lambda: not properties.Get("org.omarchy.StreamHub", "PlaybackControls"), "EOF", 6)
                time.sleep(0.35)
                assert not any(t["event"] == "playback-error" for t in timings)
                shot("end")
                if has_next:
                    with receiver() as wire:
                        if wire:
                            wire.expect(b"State Home " + wire.sink + b" 0")
                            wire.navigate(b"Back")
                        else:
                            key("Escape")
                until(lambda: column(index // columns) == index % columns, "focus on previous result after EOF", 3)
                time.sleep(5.2)
                assert playing() == "Stopped" and column(index // columns) == index % columns
                assert sum(t["event"] == "loaded" for t in timings) == loaded
                shot("returned")
                print("PASS end of video, return to results and no unwanted autoplay", flush=True)
        except (RuntimeError, AssertionError):
            shot("failure")
            if args.out:
                (args.out / "timings.json").write_text(json.dumps(timings, indent=2) + "\n")
                (args.out / "failure-metrics.json").write_text(json.dumps(samples, indent=2) + "\n")
            print("Public playback incomplete, status", playing())
            # A refused stream never enters Video state. Surface the confirmed
            # player error instead of blaming the controller for the timeout.
            failure = media_failure(timings[attempt_start:])
            if failure:
                raise RuntimeError(failure) from None
            raise
        finally:
            player.Stop()
            time.sleep(0.45)
            shot("stopped")
            client.close()
            key("q")
            assert owner.wait(8) == 0
        return
    key("Escape")
    verify(APP)
    key("c")
    assert shot("options") != home
    key("Escape")

    def corner():
        # The fixture owns the full output. A reset to the default window
        # geometry leaves the compositor's black background at the far edge.
        return call("grim", "-t", "ppm", "-")[-3:]

    for i in range(args.cycles):
        for entry, expected in [(native, APP), (hub, HUB), (native, APP)]:
            assert spawn(entry).wait(10) == 0
            verify(expected)
        if not i:
            time.sleep(0.3)
            shot("return")
            if args.form in ("laptop", "desktop"):
                assert corner() != bytes(3), "launch switch lost the compositor tile"
    if args.leave_cycles:
        # A request directed to the already focused owner must not undo a
        # subsequent manual workspace change. Probe both sides of the grace
        # period, timing the deliberate departure from launcher exit.
        def owner_focused():
            windows = apps()
            assert len(windows) == 1 and windows[0]["pid"] == owner.pid, "owner changed on leave"
            assert windows[0]["app_id"] == APP, "provider changed on leave"
            return windows[0]["focused"]

        history = []
        commands = (("direct", (native,)), ("shortcut", (args.build / "streamhub-open", "--youtube")))
        for i in range(args.leave_cycles):
            for mode, cmd in (reversed(commands) if i % 2 else commands):
                for delay in (0, 10, 25, 45, 65, 120):
                    assert identity(APP), "owner not active before reactivation"
                    start = time.monotonic_ns()
                    assert spawn(*cmd).wait(8) == 0
                    elapsed = (time.monotonic_ns() - start) / 1e6
                    if delay:
                        time.sleep(delay / 1000)
                    call("swaymsg", "-q", "workspace number 2")
                    initial = owner_focused()
                    time.sleep(0.225)
                    stolen = owner_focused()
                    history.append(dict(mode=mode, delay_ms=delay, launcher_ms=round(elapsed, 3),
                                        initial=initial, stolen=stolen))
                    if args.out:
                        (args.out / "leave.json").write_text(json.dumps(history, indent=2) + "\n")
                    call("swaymsg", "-q", "workspace number 1")
                    until(lambda: identity(APP), "same active owner after manual return", 5)
                    time.sleep(0.05)
        failed = sum(row["initial"] or row["stolen"] for row in history)
        assert not failed, f"focus reclaimed after {failed}/{len(history)} manual departures"
        print("PASS", len(history), "manual departures after direct and shortcut reactivation", flush=True)
    for n in range(args.refocus_cycles):
        call("swaymsg", "workspace number 2")
        until(lambda: apps() and not apps()[0]["focused"], "unfocused owner")
        assert spawn(native).wait(8) == 0
        verify(APP)
        if args.refocus_cycles > 1:
            print("PASS refocus", n + 1, flush=True)
    if args.form != "tv":
        # Reopening from a TV shortcut must switch the existing owner to
        # remote navigation even when the first launch was windowed.
        assert spawn(native, "--tv").wait(8) == 0
        verify(APP)
        until(lambda: apps()[0]["fullscreen_mode"] != 0, "TV activation mode")

        def editing():
            return int(
                call(
                    "busctl",
                    "--user",
                    "get-property",
                    "org.mpris.MediaPlayer2.streamhub",
                    "/org/mpris/MediaPlayer2",
                    "org.omarchy.StreamHub",
                    "SearchSession",
                ).split()[-1]
            )

        key("slash")
        until(editing, "TV keyboard grant")
        key("Escape")
        until(lambda: not editing(), "TV keyboard close")
        print("PASS explicit TV reactivation and remote keyboard", flush=True)
    key("q")
    assert owner.wait(7) == 0
    until(lambda: not apps(), "application exit")
    print("PASS", args.form, args.cycles, "switch cycles, one owner, search, options, refocus, exit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    if not __debug__:
        parser.error("Python assertions must be enabled")
    parser.add_argument("build", type=lambda p: Path(p).resolve())
    parser.add_argument("--web-audio", action="store_true",
                        help="test WPE and a private PipeWire clock using local video on loopback port 8096")
    parser.add_argument(
        "--switch-web",
        action="store_true",
        help="open a local WPE player during TV playback, requires exclusive loopback port 8096",
    )
    parser.add_argument("--form", choices=("tv", "phone", "tablet", "laptop", "desktop"), default="tv")
    parser.add_argument("--out", type=lambda p: Path(p).resolve())
    parser.add_argument(
        "--launch-cycles",
        type=int,
        choices=range(1, 21),
        metavar="1–20",
        default=1,
        help="alternating YouTube and BBC launches on one disposable profile for --desktop-entries",
    )
    parser.add_argument("--cycles", type=int, default=2)
    parser.add_argument("--reopen-cycles", type=int, default=0, choices=range(51), metavar="0–50",
                        help="paired direct and shortcut reactivation checks per open window")
    parser.add_argument("--reopen-settle-ms", type=int, default=0, choices=range(1001), metavar="0–1000",
                        help="time off-workspace before each timed reopen, defaults to immediate")
    parser.add_argument("--switch-entries", type=int, default=0, choices=range(51), metavar="0–50",
                        help="alternate installed YouTube and iPlayer shortcuts on two workspaces")
    parser.add_argument("--tv-shell", type=Path, help="Omarchy A desktop checkout for the private Home and IPC check")
    parser.add_argument("--previous-receiver", type=Path, help="trusted old receiver for the private Home check")
    parser.add_argument("--previous-entries", action="store_true",
                        help="require the previous direct Exec lines for the control run")
    parser.add_argument(
        "--receiver", type=Path, help="trusted TV receiver for search, navigation and media controls"
    )
    parser.add_argument(
        "--end-check", action="store_true", help="seek to the final seconds and cancel autoplay"
    )
    parser.add_argument("--refocus-cycles", type=int, choices=range(1, 51), metavar="1–50", default=1)
    parser.add_argument("--leave-cycles", type=int, choices=range(11), metavar="0–10", default=0,
                        help="check 12 manual departures per cycle after reactivating the focused native owner")
    parser.add_argument("--hub-first", action="store_true")
    parser.add_argument("--hub-only", action="store_true",
                        help="measure the installed StreamHub desktop entry on its own")
    parser.add_argument("--category-revisits", action="store_true",
                        help="return to two public categories twelve times with --receiver")
    parser.add_argument(
        "--desktop-entries",
        action="store_true",
        help="open both signed-out providers via gtk-launch using an installed or staged bin folder",
    )
    parser.add_argument(
        "--render-node", type=Path, help="use a render-only DRM node on the isolated compositor"
    )
    parser.add_argument(
        "--play-public",
        action="store_true",
        help="try anonymous public playback via the TV remote DBus interface",
    )
    parser.add_argument("--controls-fps", type=int, choices=(24, 25, 30, 60),
                        help="measure the TV playback menu using a local clip with private clocked audio")
    audio = parser.add_mutually_exclusive_group()
    audio.add_argument("--null-pcm", action="store_true", help="simulate an unclocked ALSA null sink")
    audio.add_argument(
        "--clocked-audio", action="store_true", help="play through an isolated timed PipeWire sink"
    )
    parser.add_argument("--height", type=int, choices=(360, 480, 720, 1080), default=720,
                        help="source quality limit for public playback or local clip height (default 720)")
    parser.add_argument("--display-height", type=int, choices=TV_GRIDS, default=720,
                        help="private 16:9 TV playback display height (default 720)")
    parser.add_argument("--public-sample", choices=PUBLIC_SAMPLES,
                        help="public search preset (default mars, or broadcast for sustained playback)")
    parser.add_argument("--play-cycles", type=int, default=1, choices=range(1, 21), metavar="1–20",
                        help="start and stop public videos across the top row using the receiver")
    choice = parser.add_mutually_exclusive_group()
    choice.add_argument("--result-index", type=int, default=0, help="zero-based index within the first two rows")
    choice.add_argument(
        "--match-duration", help="locate a public duration badge with ImageMagick and Tesseract, e.g. 3:09"
    )
    parser.add_argument(
        "--require-height", action="store_true", help="fail if the requested rendition is unavailable"
    )
    parser.add_argument(
        "--observe-seconds", type=int, default=7, help="playback sample duration, 5 to 120 seconds"
    )
    parser.add_argument(
        "--sustain-seconds",
        type=int,
        default=0,
        help="keep a long public result playing for 15–3600 seconds and reconnect the remote peer",
    )
    args = parser.parse_args()
    if args.web_audio and (args.form != "tv" or args.play_public or args.controls_fps
                           or args.desktop_entries or args.hub_first or args.receiver or args.leave_cycles
                           or args.refocus_cycles != 1 or args.cycles != 2):
        parser.error("--web-audio runs separately on the private TV display")
    if args.display_height != 720 and not (args.play_public or args.controls_fps):
        parser.error("--display-height requires --play-public or --controls-fps")
    if not 0 <= args.result_index < 2 * TV_GRIDS[args.display_height][1]:
        parser.error("--result-index must be in the first two rows of the selected display")
    if args.controls_fps and (args.form != "tv" or not args.render_node or args.play_public
                              or args.desktop_entries or args.receiver or args.hub_first
                              or args.height not in TV_GRIDS or args.cycles != 2
                              or args.leave_cycles or args.refocus_cycles != 1):
        parser.error("--controls-fps requires --render-node and runs separately with a 720p or 1080p clip")
    if args.match_duration and not re.fullmatch(
        r"(?:[0-9]{1,2}:)?[0-9]{1,2}:[0-5][0-9]", args.match_duration
    ):
        parser.error("use a visible duration such as 3:09 or 2:11:44")
    if not 5 <= args.observe_seconds <= 120:
        parser.error("sample duration must be 5–120 s")
    if args.sustain_seconds and not 15 <= args.sustain_seconds <= 3600:
        parser.error("sustained playback needs 15–3600 seconds")
    if args.play_cycles > 1 and (not args.play_public or not args.receiver or args.end_check
                                 or args.switch_web or args.sustain_seconds or args.match_duration
                                 or args.result_index or args.require_height):
        parser.error("--play-cycles needs --play-public and --receiver with the default result only")
    if (
        (args.clocked_audio and not args.controls_fps)
        or args.public_sample
        or args.null_pcm
        or args.result_index
        or args.sustain_seconds
        or args.match_duration
        or args.require_height
        or args.end_check
        or args.observe_seconds != 7
    ) and not args.play_public:
        parser.error("audio and result options require --play-public")
    if not args.desktop_entries and (args.launch_cycles != 1 or args.reopen_cycles
                                     or args.previous_entries or args.switch_entries):
        parser.error("launch and reopen cycles require --desktop-entries")
    if args.switch_entries and (args.launch_cycles != 1 or args.reopen_cycles):
        parser.error("--switch-entries is separate from launch and reopen cycles")
    if args.previous_entries and args.reopen_cycles:
        parser.error("--reopen-cycles needs the new dispatcher")
    if args.reopen_settle_ms and not args.reopen_cycles:
        parser.error("--reopen-settle-ms requires --reopen-cycles")
    if args.hub_only and (not args.desktop_entries or args.previous_entries or args.switch_entries):
        parser.error("--hub-only requires current --desktop-entries without --switch-entries")
    if args.tv_shell and not (args.switch_entries and args.receiver and args.form == "tv"):
        parser.error("--tv-shell requires --switch-entries, --receiver and --form tv")
    if args.previous_receiver and not args.tv_shell:
        parser.error("--previous-receiver requires --tv-shell")
    if args.desktop_entries and (args.play_public or args.hub_first or (args.receiver and not args.tv_shell)):
        parser.error("--desktop-entries is a standalone check")
    if args.leave_cycles and (args.desktop_entries or args.play_public):
        parser.error("--leave-cycles needs the native switch checks without playback or desktop entries")
    if args.receiver and not args.receiver.is_file():
        parser.error("expected a trusted receiver file")
    if args.category_revisits and (not args.receiver or args.play_public or args.desktop_entries):
        parser.error("--category-revisits requires --receiver without playback or desktop entries")
    if args.switch_web and (not args.play_public or not args.clocked_audio):
        parser.error("--switch-web requires --play-public --clocked-audio")
    if (args.play_public or args.receiver) and (args.form != "tv" or args.hub_first):
        parser.error("public playback and receiver tests use the standalone TV entry")
    if args.render_node:
        node = args.render_node.resolve()
        if (
            node.parent != Path("/dev/dri")
            or not node.name.startswith("renderD")
            or not node.is_char_device()
        ):
            parser.error("expected a render-only device in /dev/dri")
        args.render_node = node
    if args.cycles < 1 and not (args.cycles == 0 and args.leave_cycles):
        parser.error("cycles must be positive, or zero with --leave-cycles to test one identity")
    with tempfile.TemporaryDirectory() as root, ExitStack() as cleanup:
        test(args, Path(root), cleanup)
