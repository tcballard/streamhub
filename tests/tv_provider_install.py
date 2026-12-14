#!/usr/bin/env python3
"""Check the ARM provider archive with Orchard Sync in a scratch home.

No connection, host verification, privileged command or target execution. The
only simulated system property is platform.machine() inside the local installer.
"""

import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tarfile
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


def check(build, sync, all_providers):
    # Generate the trusted archive locally. Do not unpack a user-supplied installer.
    helper = runpy.run_path(str(ROOT / "bin/tv-provider-apps"))
    data = helper["payload"](build, all_providers=all_providers)
    with tempfile.TemporaryDirectory() as folder, patch.dict(os.environ, {"HOME": folder}):
        home = Path(folder)
        prefix = home / ".local"
        stage = home / "stage"
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
            assert all(m.isfile() for m in archive)
            archive.extractall(stage, filter="data")
        subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=stage, check=True)
        manifest = json.loads((stage / "manifest.json").read_text())
        assert manifest["arch"] == "aarch64"
        installer = runpy.run_path(str(stage / "provider-apps"))
        assert installer["PREFIX"] == prefix
        assert installer["architecture"](stage / "bin/streamhub") == "aarch64"
        sync_api = runpy.run_path(str(sync / "patches/apply-shell-patches.py"))
        configure = sync_api["tv_home_config"]
        configure.__globals__.update(HOME=folder, LOCAL_BIN=home / "usr/local/bin")
        base = [
            "streamhub",
            "folder:AI",
            "folder:Omarchy",
            "folder:Games",
            "folder:System",
            "folder:General",
        ]
        defaults = dict(dock=base, folders=[])
        state = {}

        def detect(expected):
            configure(state, defaults, [])
            assert state["dock"] == expected
            custom = dict(dock=["custom-app", "streamhub"])
            configure(custom, defaults, [])
            assert custom["dock"] == ["custom-app", "streamhub"]

        def apply():
            capture = io.StringIO()
            with patch("platform.machine", return_value="aarch64"), contextlib.redirect_stdout(capture):
                installer["install"](SimpleNamespace(launchers_only=True))
            return capture.getvalue()

        detect(base)
        (prefix / "bin").mkdir(parents=True)
        programs = {}
        for name in ("streamhub", "streamhub-wpe"):
            target = prefix / "bin" / name
            shutil.copy2(build / name, target)
            programs[target] = (target.stat().st_ino, target.read_bytes())
        web = prefix / "bin/streamhub-wpe"
        web.write_bytes(b"previous build")
        try:
            apply()
        except RuntimeError as error:
            assert "does not match" in str(error)
        else:
            raise AssertionError("Accepted an unmatched TV browser")
        assert not (prefix / "bin/streamhub-youtube").exists()
        detect(base)
        web.write_bytes(programs[web][1])
        result = apply()
        assert result.startswith("Rollback ID update-")
        restore_id = result.splitlines()[0].split()[-1]
        assert "Already installed" in apply()
        wrapper = prefix / "bin/streamhub-youtube"
        launcher = prefix / "bin/streamhub-open"
        assert os.access(launcher, os.X_OK) and installer["architecture"](launcher) == "aarch64"
        assert os.access(wrapper, os.X_OK) and b'--youtube "$@"' in wrapper.read_bytes()
        entries = sorted((prefix / "share/applications").glob("*.desktop"))
        assert len(entries) == (12 if all_providers else 2)
        subprocess.run(["desktop-file-validate", *entries], check=True)
        expected = [
            "streamhub",
            "org.omarchy.streamhub-youtube",
            "org.omarchy.streamhub-iplayer",
            *base[1:],
        ]
        detect(expected)
        detect(expected)
        launcher.chmod(0o600)
        detect(base)
        launcher.chmod(0o755)
        detect(expected)
        with contextlib.redirect_stdout(io.StringIO()):
            installer["rollback"](SimpleNamespace(id=restore_id))
        assert not wrapper.exists() and not launcher.exists() and all(not entry.exists() for entry in entries)
        detect(base)
        for target, original in programs.items():
            assert (target.stat().st_ino, target.read_bytes()) == original
        print(
            "PASS", len(entries), "ARM entries, build guard, unchanged core, Sync dock, repeat and rollback"
        )


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--build", type=Path, default=ROOT / "build/arm")
    cli.add_argument("--sync", type=Path, default=ROOT.parent / "orchard-sync")
    args = cli.parse_args()
    if not __debug__:
        cli.error("Enable assertions")
    for complete in (False, True):
        check(args.build.resolve(strict=True), args.sync.resolve(strict=True), complete)
