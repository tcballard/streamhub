"""Linux resource counters for a single, explicitly started test process."""

import os
from pathlib import Path
import re
import time


def render_stats(pid, node, *, memory=False):
    # Linux per-client DRM counters are cumulative. A duplicated FD refers
    # to the same client. Only report the benchmark process and known fields.
    proc = Path("/proc") / str(pid)
    clients = {}
    for fd in (proc / "fd").iterdir():
        if fd.resolve() != node:
            continue
        try:
            info = (proc / "fdinfo" / fd.name).read_text()
        except FileNotFoundError:
            continue
        match = re.search(r"^drm-client-id:\s+(\d+)", info, re.M)
        key = match[1] if match else fd.name
        if memory:
            clients[key] = {
                region: int(value)
                for region, value in re.findall(r"^drm-resident-([\w-]+):\s+(\d+) KiB", info, re.M)
            }
        else:
            clients[key] = {
                engine: int(value)
                for engine, value in re.findall(r"^drm-engine-([\w-]+):\s+(\d+) ns", info, re.M)
            }
    if not clients:
        raise RuntimeError("benchmark did not open the selected render node")
    return clients


def process_sample(pid):
    # Read only the test child. No command lines, environment, or media URLs.
    proc = Path("/proc") / str(pid)
    fields = (proc / "stat").read_text().rsplit(")", 1)[1].split()
    status = (proc / "status").read_text()
    memory = (proc / "smaps_rollup").read_text()
    return {
        "clock": time.monotonic(),
        "ticks": int(fields[11]) + int(fields[12]),
        "pss_kib": int(re.search(r"^Pss:\s+(\d+)", memory, re.M)[1]),
        **{key.lower() + "_kib": int(value) for key, value in re.findall(
            r"^(Pss_Anon|Pss_File|Pss_Shmem|Private_Dirty):\s+(\d+)", memory, re.M)},
        "rss_kib": int(re.search(r"^VmRSS:\s+(\d+)", status, re.M)[1]),
        "threads": int(re.search(r"^Threads:\s+(\d+)", status, re.M)[1]),
    }


def thread_sample(pid):
    # Only the child started by this test. A start tick disambiguates reused
    # TIDs. Avoid reading command lines, media paths, and the environment.
    tasks = {}
    for stat in (Path("/proc") / str(pid) / "task").glob("*/stat"):
        try:
            comm, rest = stat.read_text(errors="replace").rsplit(")", 1)
        except (FileNotFoundError, ProcessLookupError):
            continue  # mpv can retire threads at any loop boundary.
        name = comm.partition("(")[2]
        fields = rest.split()
        key = (int(stat.parent.name), int(fields[19]))
        tasks[key] = (name, int(fields[11]) + int(fields[12]))
    return time.monotonic(), tasks


def thread_report(samples):
    if len(samples) < 2:
        raise RuntimeError("insufficient thread samples")
    hz = os.sysconf("SC_CLK_TCK")
    elapsed = samples[-1][0] - samples[0][0]
    results = {}
    for (a, prev), (b, now) in zip(samples, samples[1:]):
        for key in now.keys() & prev.keys():
            name, ticks = now[key]
            use = (ticks - prev[key][1]) / hz
            entry = results.setdefault(key, dict(name=name, cpu_seconds=0, peak_pct=0))
            entry["cpu_seconds"] += use
            entry["peak_pct"] = max(entry["peak_pct"], round(100 * use / (b - a), 2))
    if not results or elapsed < 1:
        raise RuntimeError("no sustained thread CPU data")
    for entry in results.values():
        entry["mean_pct"] = round(entry["cpu_seconds"] * 100 / elapsed, 2)
        entry["cpu_seconds"] = round(entry["cpu_seconds"], 3)
    return dict(
        seconds=round(elapsed, 3),
        samples=len(samples),
        max_threads=max(len(s) for _, s in samples),
        threads=sorted(results.values(), key=lambda e: e["mean_pct"], reverse=True),
    )


def descendant_sample(pid):
    # Only descendants of the private WPE process. No command lines or URLs.
    queue = [pid]
    out = {}
    while queue:
        child = queue.pop()
        proc = Path("/proc") / str(child)
        try:
            fields = (proc / "stat").read_text().rsplit(")", 1)[1].split()
            if fields[0] == "Z":
                continue
            key = (child, fields[19])
            if key in out:
                continue
            pss = None
            try:
                for line in (proc / "smaps_rollup").read_text().splitlines():
                    if line.startswith("Pss:"):
                        pss = int(line.split()[1])
            except OSError:
                pass
            out[key] = (
                int(fields[11]) + int(fields[12]),
                int(fields[21]) * os.sysconf("SC_PAGE_SIZE") // 1024,
                pss,
            )
            for f in (proc / "task").glob("*/children"):
                try:
                    queue.extend(int(n) for n in f.read_text().split())
                except OSError:
                    pass
        except (OSError, IndexError):
            pass
    return out


def survivors_of(processes):
    survivors = 0
    for pid, born in processes:
        try:
            fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
            if fields[19] == born and fields[0] != "Z":
                survivors += 1
        except (OSError, IndexError):
            pass
    return survivors
