#!/usr/bin/env python3
"""Check the XPS packet cache on one long, local 720p30 fixture.

Repeat a short synthetic Orchard clip during remuxing. The player sees a
single file longer than the run, so no EOF reset can mask a growing cache.
"""

import argparse
import json
import os
from pathlib import Path
import subprocess as sp
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--render-node", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--seconds", type=int, default=225)
    parser.add_argument("--clip", type=Path, default=Path.home() / ".local/state/orch-dev/720.mp4")
    args = parser.parse_args()
    if not 180 <= args.seconds <= 3600:
        parser.error("use 180 to 3600 seconds")
    if not args.clip.is_file() or not (args.build / "streamhub-youtube").is_file():
        parser.error("provide a local Orchard 720p fixture and native executable")
    os.umask(0o077)
    args.out.mkdir(mode=0o700, parents=True)
    with tempfile.TemporaryDirectory(dir=args.out) as work:
        movie = Path(work) / "long-fixture.mp4"
        sp.run(
            [
                "ffmpeg",
                "-nostdin",
                "-v",
                "error",
                "-protocol_whitelist",
                "file",
                "-stream_loop",
                "-1",
                "-i",
                args.clip.resolve(),
                "-map",
                "0:v:0",
                "-t",
                str(args.seconds + 90),
                "-c",
                "copy",
                "-movflags",
                "+faststart",
                movie,
            ],
            check=True,
            timeout=125,
        )
        sp.run(
            [
                ROOT / "bin/test-headless",
                "bench",
                "--youtube",
                "--build",
                args.build,
                "--clip",
                movie,
                "--render-node",
                args.render_node,
                "--threads",
                "--seconds",
                str(args.seconds),
                "--out",
                args.out,
            ],
            check=True,
            timeout=args.seconds + 65,
        )
    summary = json.loads((args.out / f"long-fixture-{args.seconds}.summary.json").read_text())
    # Allow packet rounding. MPV counts decoder-prefetched packets as well.
    if not 0 < summary.get("peak_rewind_mib", 0) <= 14:
        raise SystemExit("Expected a measured rewind cache within the 12 MiB XPS limit plus 2 MiB")
    if summary["observed_decoder_drops"] or summary["fps"] < 29.5 or summary["stalled_samples"]:
        raise SystemExit("Check 720p rendering cadence on this host")
    print("PASS sustained 720p30 and bounded rewind cache")


if __name__ == "__main__":
    main()
