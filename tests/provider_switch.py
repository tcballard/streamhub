"""Alternate the real desktop entries on the private seat in provider_wayland.py."""
import json
import statistics
import time
from pathlib import Path

from host_metrics import descendant_sample, survivors_of
from wpe_wayland import until


def switch_entries(args, shortcuts, spawn, call, apps, shot, root, env):
    windows = {}
    trees = {}
    measures = []

    def focused(ident):
        active = [w for w in apps() if w["focused"]]
        if len(active) == 1 and active[0]["app_id"] == ident:
            return active[0]

    def header():
        return call("grim", "-g", "0,0 256x128", "-t", "ppm", "-")

    for index, (ident, title, command, _) in enumerate(shortcuts):
        call("swaymsg", "-q", f"workspace number {index + 1}")
        assert spawn("gtk-launch", ident).wait(8) == 0
        win = until(lambda: focused(ident), "open " + ident, 18)
        assert win["name"] == title and len(apps()) == index + 1
        assert Path(f"/proc/{win['pid']}/exe").samefile(args.build / command.split()[0])
        time.sleep(3 if index == 0 else 8)
        assert focused(ident)["pid"] == win["pid"]
        windows[ident] = win["pid"]
        trees[ident] = descendant_sample(win["pid"])
        shot("first-" + ident)

    for cycle in range(args.switch_entries):
        for ident in windows:
            old = header()
            assert not focused(ident)
            started = time.monotonic_ns()
            # A desktop launcher may still be exiting after its app is
            # visible. Observe focus and the displayed frame independently.
            launcher = spawn("gtk-launch", ident)
            while not focused(ident):
                assert time.monotonic_ns() - started < 5_000_000_000, "window did not regain focus"
                time.sleep(0.002)
            focus = time.monotonic_ns()
            while header() == old:
                assert time.monotonic_ns() - started < 5_000_000_000, "previous window still visible"
            captured = time.monotonic_ns()
            assert launcher.wait(8) == 0
            assert len(apps()) == 2 and focused(ident)["pid"] == windows[ident]
            if not cycle:
                shot("switched-" + ident)
            measures.append(dict(entry=ident, focus_ms=round((focus-started)/1e6, 3),
                                 captured_ms=round((captured-started)/1e6, 3)))
            time.sleep(0.12)

    if args.tv_shell:
        from provider_shell import check_home
        check_home(args, root, env, spawn, windows, focused, header, shot)

    for ident in reversed(windows):
        assert focused(ident)["pid"] == windows[ident]
        trees[ident].update(descendant_sample(windows[ident]))
        call("wtype", "-s", "150", "-k", "Menu" if ident.endswith("-iplayer") else "q")
        until(lambda: not survivors_of(trees[ident]), "app and worker exit", 10)
        if ident.endswith("-iplayer"):
            call("swaymsg", "-q", "workspace number 1")
    assert not apps()
    for ident in windows:
        trials = [trial for trial in measures if trial["entry"] == ident]
        print("PASS", ident, len(trials), "gtk-launch switches, same PID, clean exit, medians",
              {key: round(statistics.median(t[key] for t in trials), 2)
               for key in ("focus_ms", "captured_ms")}, flush=True)
    if args.out:
        (args.out / "switches.json").write_text(json.dumps(measures, indent=2) + "\n")
