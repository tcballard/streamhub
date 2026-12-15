"""Measure Down and Back on the private TV seat used by provider_wayland."""
import json
import math
from statistics import fmean, median
import subprocess as sp
import time

from provider_report import drop_window


def control_clip(root, env, fps, *, height=720, seconds=28, audio=True):
    # A moving, unencrypted local movie. Keep one small patch white so that
    # appearance of the dark menu can be detected independently of the frame.
    path = root / f"controls-{fps}.mp4"
    tone = ["-f", "lavfi", "-i", "sine=frequency=330:sample_rate=48000"] if audio else []
    encoding = ["-c:a", "aac", "-b:a", "96k"] if audio else []
    sp.run([
        "ffmpeg", "-nostdin", "-v", "error", "-filter_threads", "1",
        "-f", "lavfi", "-i", f"testsrc2=size={height * 16 // 9}x{height}:rate={fps}",
        *tone, "-t", str(seconds),
        "-vf", "drawbox=x=iw/2-90:y=ih/2-20:w=160:h=120:color=white:t=fill",
        "-c:v", "libx264", "-threads:v", "1", "-preset", "ultrafast", "-g", str(fps),
        "-crf", "25", "-pix_fmt", "yuv420p", *encoding, path,
    ], env=env, cwd=root, timeout=90, check=True)
    return str(path)


def summary(rows, fps, height=720):
    """Check video progression independently of the audio clock and the menu."""
    assert len(rows) >= 15 and all(r["height"] == height for r in rows), "incomplete clip or wrong rendition"
    for key in ("position", "frames", "elapsed_ms"):
        assert all(b[key] > a[key] for a, b in zip(rows, rows[1:])), f"stalled {key}"
    first, last = rows[0], rows[-1]
    rate = (last["frames"] - first["frames"]) * 1000 / (last["elapsed_ms"] - first["elapsed_ms"])
    assert math.isclose(last["estimated-vf-fps"], fps, abs_tol=0.1), "unexpected source rate"
    assert abs(rate - fps) <= .05 * fps, "rendering did not keep up with source"
    drops = drop_window(rows)
    assert drops is not None, "missing or reset drop counters"
    result = {
        "source_height": height, "source_fps": fps, "rendered_fps": round(rate, 3), "drops": drops,
        "codec": last.get("codec"), "decoder": last.get("decoder"),
        "median_cpu": median(r["cpu"] for r in rows),
    }
    # Older binaries didn't report avsync. Never treat a missing reading as zero.
    sync = sorted(abs(r["avsync"]) * 1000 for r in rows if math.isfinite(r.get("avsync", math.nan)))
    result["avsync_samples"] = len(sync)
    if any("avsync" in r for r in rows):
        assert len(sync) >= len(rows) - 2, "incomplete A/V offset sample"
        result["p95_abs_avsync_ms"] = round(sync[math.ceil(.95 * len(sync)) - 1], 3)
    if "video-timing-offset" in last:
        result["timing_offset_ms"] = round(1000 * last["video-timing-offset"], 3)
    return result


def measure_menu(owner, samples, call, shot, out, fps, *, height, display):
    # Keep the probe on the central white patch even when the player scales it.
    probe = f"{display[0] // 2 - 40},{display[1] // 2 + 25} 24x18"

    def menu_visible():
        data = call("grim", "-g", probe, "-t", "ppm", "-")
        header = b"P6\n24 18\n255\n"
        assert data.startswith(header) and len(data) == len(header) + 24*18*3
        return fmean(data[len(header):]) < 145

    shot("controls-closed")
    assert not menu_visible(), "missing white test patch"
    trials = {"Down": [], "Escape": []}
    # Vary the phase of presses relative to both the video and monitor clocks.
    delays = (.242, .271, .291, .213, .259)
    for i in range(14):
        for key, opened in (("Down", True), ("Escape", False)):
            time.sleep(delays[(2*i + int(opened)) % len(delays)])
            start = time.perf_counter()
            call("wtype", "-k", key)
            while menu_visible() != opened:
                if time.perf_counter() - start > 1.8 or owner.poll() is not None:
                    shot("controls-failure")
                    raise RuntimeError(f"No visible response to {key}")
            trials[key].append(round((time.perf_counter() - start)*1000, 3))
            if i == 0 and opened:
                shot("controls-visible")
    assert owner.wait(25) == 0, "incomplete local playback"
    rows = samples.copy()
    report = {
        **summary(rows, fps, height),
        "display_height": display[1],
        "median_ms": {k: round(median(values), 2) for k, values in trials.items()},
        "max_ms": {k: max(values) for k, values in trials.items()},
    }
    presses = sorted(trials["Down"] + trials["Escape"])
    report["p95_ms"] = presses[math.ceil(.95 * len(presses)) - 1]
    if out:
        (out/"metrics.json").write_text(json.dumps(rows, indent=2) + "\n")
        (out/"controls.json").write_text(json.dumps({**report, "keys_ms": trials}, indent=2) + "\n")
    print("PASS 14 playback menu open and close pairs", report, flush=True)
