#!/usr/bin/env python3
"""Check an ARM archive against Orchard Sync in a scratch home.

Simulate the architecture and USB board check locally. With --sdk, also run the
staged ARM entry points via QEMU. No SSH, real home or running TV is involved.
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


def check(build, sync, all_providers, sdk):
    # Generate the trusted archive locally. Do not unpack a user-supplied installer.
    helper = runpy.run_path(str(ROOT / "bin/tv-provider-apps"))
    data = helper["payload"](build, all_providers=all_providers)
    with tempfile.TemporaryDirectory() as folder, patch.dict(os.environ, {
            "HOME": folder, "XDG_DATA_HOME": folder+"/.local/share", "XDG_DATA_DIRS": folder+"/system"}):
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

        @contextlib.contextmanager
        def verified():
            with patch("platform.machine", return_value="aarch64"), patch.dict(
                    installer["install"].__globals__, orchard_root=lambda: home.stat().st_dev):
                yield

        def apply():
            capture = io.StringIO()
            with verified(), contextlib.redirect_stdout(capture):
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
        assert len(entries) == (13 if all_providers else 3)
        hub = prefix / "share/applications/streamhub.desktop"
        icon = prefix / "share/icons/hicolor/scalable/apps/streamhub.svg"
        assert hub.read_bytes() == (ROOT/"share/streamhub.desktop").read_bytes()
        assert icon.read_bytes() == (ROOT/"share/streamhub.svg").read_bytes()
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
        with verified(), contextlib.redirect_stdout(io.StringIO()):
            installer["rollback"](SimpleNamespace(id=restore_id))
        assert not wrapper.exists() and not launcher.exists() and all(not entry.exists() for entry in entries)
        assert not icon.exists()
        detect(base)
        for target, original in programs.items():
            assert (target.stat().st_ino, target.read_bytes()) == original
        print(
            "PASS", len(entries), "ARM entries, build guard, unchanged core, Sync dock, repeat and rollback"
        )
        if sdk:
            run = subprocess.run
            probes = []

            def emulate(argv, **kwargs):
                assert argv[0].parent == stage/"bin"
                probes.append(argv[0].name)
                kwargs["env"]["QEMU_CPU"] = "cortex-a57"
                return run(["qemu-aarch64-static", "-L", sdk, *argv], **kwargs)

            # Start from a genuinely empty installation this time.
            for target in programs:
                target.unlink()
            options = SimpleNamespace(orchard_tv=True, launchers_only=False, check=True)
            with verified(), patch("subprocess.run", emulate):
                installer["install"](options)
                assert not any(target.exists() for target in programs)
                options.check = False
                capture = io.StringIO()
                with contextlib.redirect_stdout(capture):
                    installer["install"](options)
                ticket = capture.getvalue().splitlines()[0].split()[-1]
                assert ticket.startswith("tv-")
                assert probes == ["streamhub", "streamhub-wpe", "streamhub-open"]*2
                assert hub.read_bytes() == (ROOT/"share/streamhub.desktop").read_bytes()
                assert icon.read_bytes() == (ROOT/"share/streamhub.svg").read_bytes()
                for target, (_, original) in programs.items():
                    assert target.read_bytes() == original and os.access(target, os.X_OK)
                detect(expected)
                installer["rollback"](SimpleNamespace(id=ticket))
                assert not any(target.exists() for target in (*programs, *entries, icon, wrapper, launcher))
                detect(base)
            print("PASS verified ARM64 app probes via QEMU, complete install, dock and full rollback")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--build", type=Path, default=ROOT / "build/arm")
    cli.add_argument("--sync", type=Path, default=ROOT.parent / "orchard-sync")
    cli.add_argument("--sdk", type=Path, help="also run the complete installer with this j42d sysroot and QEMU")
    args = cli.parse_args()
    if not __debug__:
        cli.error("Enable assertions")
    for complete in (False, True):
        check(args.build.resolve(strict=True), args.sync.resolve(strict=True), complete,
              args.sdk.resolve(strict=True) if args.sdk else None)
