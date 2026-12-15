"""Compare saved provider_wayland runs. All times are milliseconds on the test host."""
import argparse
import json
import math
from pathlib import Path
from statistics import median

APPS = {"org.omarchy.streamhub-youtube": "YouTube", "org.omarchy.streamhub-iplayer": "iPlayer"}


def media_failure(attempt):
    """Only describe a failed open. An HTTP warning alone may be recoverable."""
    codes = {"http-403": "403", "http-429": "429", "http-4xx": "4xx", "http-5xx": "5xx"}
    status = None
    failed = False
    for record in attempt:
        event = record["event"]
        if event in ("open", "open-split", "loaded"):
            # A fresh manifest can produce more than one open per selection.
            status, failed = None, False
        elif event in codes:
            status = codes[event]
        elif event == "open-error":
            failed = True
    if failed:
        return "Media open failed" + (f" (HTTP {status})" if status else "")
    return None


def drop_window(samples):
    """Separate initial and subsequent drops on one uninterrupted counter series."""
    if len(samples) < 2:
        return None
    # mpv properties are asynchronous. elapsed_ms belongs to a later UI update.
    keys = ("properties_ms", "frame-drop-count", "decoder-frame-drop-count")
    previous = None
    for sample in samples:
        current = tuple(sample.get(k) for k in keys)
        if any(v is None or not math.isfinite(v) or v < 0 for v in current):
            return None
        if previous and (current[0] <= previous[0] or current[1] < previous[1] or current[2] < previous[2]):
            return None
        previous = current
    first, last = samples[0], samples[-1]
    result = {"first_ms": int(first["properties_ms"]), "last_ms": int(last["properties_ms"])}
    for key, kind in zip(keys[1:], ("presentation", "decoder")):
        result[kind + "_first"] = int(first[key])
        result[kind + "_later"] = int(last[key] - first[key])
    return result


def compare(description, before, after):
    if not before or len(before) != len(after):
        raise ValueError("Missing or unbalanced samples for " + description)
    if not all(math.isfinite(x) and x > 0 for x in before + after):
        raise ValueError("Invalid duration for " + description)
    left, right = median(before), median(after)
    index = math.ceil(0.95 * len(after)) - 1
    print(f"| {description} | {len(after)} | {left:.3f} | {right:.3f} | {left/right:.2f}× "
          f"| {sorted(before)[index]:.3f} | {sorted(after)[index]:.3f} |")


def switches(runs):
    result = {app: [] for app in APPS}
    for directory in runs:
        data = json.loads((directory / "switches.json").read_text())
        if not data or [item["entry"] for item in data] != list(APPS) * (len(data) // 2):
            raise ValueError(f"Expected complete alternating app pairs in {directory}")
        for item in data:
            result[item["entry"]].append(item)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, nargs="+", required=True, help="previous switch result directories")
    parser.add_argument("--after", type=Path, nargs="+", required=True, help="current switch result directories")
    parser.add_argument("--reopens", type=Path, help="paired direct and shortcut result directory")
    parser.add_argument("--shell", type=Path, help="Quickshell result with both receiver versions")
    args = parser.parse_args()
    old, new = switches(args.before), switches(args.after)
    print("| Path | Samples per version | Old median | New median | Ratio | Old p95 | New p95 |")
    print("|---|---:|---:|---:|---:|---:|---:|")
    for app, name in APPS.items():
        for key, title in (("focus_ms", "desktop focus"), ("captured_ms", "desktop frame")):
            compare(f"{name} {title}", [t[key] for t in old[app]], [t[key] for t in new[app]])
        if args.reopens:
            rows = json.loads((args.reopens / (app + "-reopens.json")).read_text())
            for key, title in (("exit_ms", "launcher exit"), ("cpu_ms", "launcher CPU"),
                               ("captured_ms", "captured frame")):
                compare(f"{name} {title}", *[[r[key] for r in rows if r["mode"] == mode]
                                            for mode in ("direct", "shortcut")])
    if args.shell:
        probes = json.loads((args.shell / "shell.json").read_text())
        compare("Foreground lookup", *[[n for app in APPS for n in probes[app][label]]
                                        for label in ("previous", "current")])
