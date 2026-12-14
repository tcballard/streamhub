#!/usr/bin/env python3
"""Compare the same unencrypted 720p30 test pattern in the installed Linux player.

Uses test-headless's private compositor. This measures playback on the selected
host, including scaling and presentation. Encoding is outside the timing window.
"""

import argparse
import json
import os
from pathlib import Path
import subprocess as sp
import tempfile


ROOT = Path(__file__).resolve().parents[1]
ENCODERS = {
    "h264": ("libx264", "-preset", "veryfast"),
    "vp9": ("libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8"),
    "av1": ("libaom-av1", "-usage", "realtime", "-cpu-used", "8"),
}


def run(args):
    if not (args.build / "streamhub-youtube").is_file():
        raise SystemExit("Missing native YouTube executable")
    if (
        not args.render_node.is_char_device()
        or args.render_node.parent != Path("/dev/dri")
        or not args.render_node.name.startswith("renderD")
    ):
        raise SystemExit("Expected a render-only DRM device")
    os.umask(0o077)
    args.out.mkdir(mode=0o700, parents=True)
    with tempfile.TemporaryDirectory() as d:
        clips = {}
        for name, options in ENCODERS.items():
            clip = Path(d) / f"{name}.mkv"
            sp.run(
                [
                    "ffmpeg",
                    "-nostdin",
                    "-v",
                    "error",
                    "-f",
                    "lavfi",
                    "-i",
                    "testsrc2=size=1280x720:rate=30",
                    "-frames:v",
                    "540",
                    "-an",
                    "-pix_fmt",
                    "yuv420p",
                    "-c:v",
                    *options,
                    "-b:v",
                    "3M",
                    "-threads",
                    "3",
                    clip,
                ],
                check=True,
                timeout=240,
            )
            clips[name] = clip
            print(name, "bytes", clip.stat().st_size, flush=True)

        runs = []
        for iteration in range(args.repeats):
            out = args.out / f"run-{iteration + 1}"
            # Reverse the order every other pass to vary first-launch costs.
            for name in reversed(clips) if iteration % 2 else clips:
                print("Run", iteration + 1, name, flush=True)
                sp.run(
                    [
                        ROOT / "bin/test-headless",
                        "bench",
                        "--youtube",
                        "--threads",
                        "--build",
                        args.build,
                        "--render-node",
                        args.render_node,
                        "--clip",
                        clips[name],
                        "--out",
                        out,
                    ],
                    check=True,
                    timeout=62,
                )
                info = json.loads((out / f"{name}-0.summary.json").read_text())
                samples = [json.loads(line) for line in (out / f"{name}-0.jsonl").read_text().splitlines()]
                if not any(int(sample.get("height") or 0) == 720 for sample in samples):
                    raise RuntimeError("No 720p video observed")
                runs.append(
                    {"run": iteration + 1, "codec": name, "bytes": clips[name].stat().st_size, **info}
                )
                (args.out / "results.json").write_text(json.dumps(runs, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=lambda p: Path(p).resolve(), default=ROOT / "build/apps")
    parser.add_argument("--render-node", type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument(
        "--out", type=lambda p: Path(p).resolve(), required=True, help="new results directory"
    )
    parser.add_argument("--repeats", type=int, choices=(1, 2, 3), default=2)
    run(parser.parse_args())
