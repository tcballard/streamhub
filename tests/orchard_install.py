#!/usr/bin/env python3
"""Offline safety and recovery tests. No Orchard tree, credentials, network or TV needed."""
import contextlib
import io
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
PROGRAM = ROOT/"bin/provider-apps"
MOUNT = ("21 1 43:227 / / rw,relatime - ext4 /dev/nbd7p3 rw\n"
         "22 2 0:31 / /dev/usb-ffs/disk rw - functionfs disk rw\n")


class TV(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.home = Path(folder.name)
        self.prefix = self.home/".local"
        self.device = self.home.stat().st_dev
        build = self.home/"build"
        build.mkdir()
        self.stage = self.home/"stage"
        # Inert ELF identifiers. The runtime test is mocked here and exercises
        # the real ARM programs in tv_provider_install.py with the SDK.
        header = b"\x7fELF\x02\x01\x01" + bytes(11) + b"\xb7\0"
        for name in ("streamhub", "streamhub-open", "streamhub-wpe"):
            (build/name).write_bytes(header + name.encode() + b" --hub --youtube --list-providers")
        self.system = self.home/"system"
        self.env = dict(HOME=str(self.home), PATH="/usr/bin:/bin", LC_ALL="C",
                        XDG_DATA_DIRS=str(self.system))
        self.build = build
        self.package()
        with patch.dict(os.environ, self.env, clear=True):
            mod = runpy.run_path(str(self.stage/"provider-apps"))
        self.fn = mod["install"].__globals__
        self.assertEqual(self.fn["PREFIX"], self.prefix)
        self.store = self.fn["STORE"]
        self.bin = self.prefix/"bin"
        self.hub = self.bin/"streamhub"
        self.web = self.bin/"streamhub-wpe"
        self.desk = self.prefix/"share/applications"
        self.icons = self.prefix/"share/icons/hicolor/scalable/apps"
        self.verified = dict(orchard_root=lambda: self.device, tv_runtime=lambda: None)
        self.options = dict(orchard_tv=True, launchers_only=False, check=False)

    def package(self, *additional):
        subprocess.run([PROGRAM, "stage", "--build", self.build, "--out", self.stage, *additional],
                       env=self.env, stdout=subprocess.DEVNULL, check=True, timeout=10)

    def call(self, method, **args):
        out = io.StringIO()
        with patch.dict(os.environ, self.env, clear=True), \
                patch("platform.machine", return_value="aarch64"), patch.dict(self.fn, self.verified), \
                contextlib.redirect_stdout(out):
            self.fn[method](SimpleNamespace(**args))
        return out.getvalue()

    def install(self, **options):
        msg = self.call("install", **{**self.options, **options})
        return msg.splitlines()[0].split()[-1] if msg.startswith("Rollback ID ") else msg

    def rollback(self, ticket):
        return self.call("rollback", id=ticket)

    def test_dynamic_usb_identity(self):
        check = self.fn["check_tv"]
        args = ["aarch64", b"apple,j42d\0apple,t7000\0", b"Apple TV HD\0", os.makedev(43,227), MOUNT]
        check(*args)
        for pos, value in ((0, "x86_64"), (1, b"apple,n61\0"), (1, b"apple,j42disk\0"),
                           (2, b"iPhone 6\0"), (3, os.makedev(43,2)), (4,""), (4, MOUNT*2),
                           (4, MOUNT.splitlines()[0]), (4, MOUNT.replace("disk rw", "other rw")),
                           (4, MOUNT.replace("nbd7p3", "nvme0n1p3")), (4, MOUNT.replace("ext4","apfs")),
                           (4, MOUNT.replace("rw,", "ro,")), (4, MOUNT.replace("p3 rw", "p3 ro")),
                           (4, MOUNT.replace("/ / rw", "/sub / rw"))):
            with self.subTest(pos=pos, value=value), self.assertRaises(RuntimeError):
                check(*args[:pos], value, *args[pos+1:])

    def test_actual_host_refuses_forced_tv_install(self):
        result = subprocess.run([self.stage/"provider-apps", "install", "--orchard-tv"], env=self.env,
                                capture_output=True, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.prefix.exists())

    def test_guard_for_install_and_rollback(self):
        def reject():
            raise RuntimeError("wrong root")
        with patch.dict(self.verified, orchard_root=reject):
            with self.assertRaisesRegex(RuntimeError, "wrong root"):
                self.install()
        self.assertFalse(self.prefix.exists())
        ticket = self.install()
        with patch.dict(self.verified, orchard_root=reject):
            with self.assertRaisesRegex(RuntimeError, "wrong root"):
                self.rollback(ticket)
        with self.assertRaisesRegex(RuntimeError, "original Apple TV"):
            with patch("platform.machine", return_value="x86_64"):
                self.fn["rollback"](SimpleNamespace(id=ticket))
        self.assertTrue(self.hub.exists())
        self.rollback(ticket)

    def test_check_without_writes_and_explicit_mode(self):
        with self.assertRaisesRegex(RuntimeError, "Choose"):
            self.install(orchard_tv=False)
        with self.assertRaisesRegex(RuntimeError, "only on"):
            self.install(launchers_only=True)
        self.assertIn("Files to change 10", self.install(check=True))
        self.assertFalse(self.prefix.exists())
        self.verified["orchard_root"] = lambda: self.device+1
        with self.assertRaisesRegex(RuntimeError, "Unsafe"):
            self.install()
        self.assertFalse(self.prefix.exists())

    def test_stale_dispatcher(self):
        old = self.build/"streamhub-open"
        old.write_bytes(old.read_bytes().replace(b" --hub", b""))
        dest = self.home/"incompatible"
        probe = subprocess.run([PROGRAM, "stage", "--build", self.build, "--out", dest],
                               env=self.env, capture_output=True, timeout=10)
        self.assertNotEqual(probe.returncode, 0)
        self.assertIn(b"Rebuild streamhub-open", probe.stderr)
        self.assertFalse(dest.exists())

    def test_early_link_checks_and_low_space(self):
        self.verified.pop("tv_runtime")
        result = SimpleNamespace(returncode=127, stdout=b"loader failure")
        with patch("subprocess.run", return_value=result) as run, self.assertRaisesRegex(RuntimeError, "runtime"):
            self.install()
        self.assertEqual(run.call_args.kwargs["env"], dict(PATH="/usr/bin:/bin", HOME="/nonexistent",
                                                           LC_ALL="C", LD_BIND_NOW="1"))
        with patch("subprocess.run", side_effect=subprocess.TimeoutExpired("probe", 20)), \
                self.assertRaisesRegex(RuntimeError, "runtime check"):
            self.install()
        self.verified["tv_runtime"] = lambda: None
        with patch("shutil.disk_usage", return_value=SimpleNamespace(free=1)), \
                self.assertRaisesRegex(RuntimeError, "Insufficient"):
            self.install()
        self.assertFalse(self.hub.exists())
        self.assertFalse(self.store.exists())

    def test_elf_wrapper_and_mode(self):
        for name, payload, message in (("streamhub-wpe", b"invalid", "Invalid binary"),
                                       ("streamhub-youtube", b"unexpected", "Unexpected YouTube"),
                                       ("streamhub-open", None, "executable")):
            path = self.stage/"bin"/name
            original = path.read_bytes()
            manifest = self.stage/"manifest.json"
            old = manifest.read_bytes()
            if payload is None:
                path.chmod(0o644)
                data = json.loads(old)
                data["files"]["bin/"+name]["mode"] = 0o644
                manifest.write_text(json.dumps(data))
            else:
                path.write_bytes(payload)
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, message):
                self.install()
            self.assertFalse(self.hub.exists())
            path.write_bytes(original)
            path.chmod(0o755)
            manifest.write_bytes(old)

    def test_no_redirects(self):
        outside = self.home/"elsewhere"
        outside.mkdir()
        for path in (self.prefix, self.bin, self.desk, self.store, self.store.parent/"streamhub-rollbacks"):
            path.parent.mkdir(parents=True, exist_ok=True)
            if path.exists():
                self.assertTrue(path.is_dir() and not list(path.iterdir()))
                path.rmdir()
            path.symlink_to(outside)
            with self.subTest(path=path), self.assertRaisesRegex(RuntimeError, "Unsafe"):
                self.install()
            path.unlink()
            self.assertEqual(list(outside.iterdir()), [])
        self.assertFalse(self.hub.exists())

    def test_no_special_files_in_package(self):
        for name in ("manifest.json", "bin/streamhub", "bin/streamhub-youtube"):
            path = self.stage/name
            preserved = self.stage/"previous"
            path.rename(preserved)
            for kind in ("fifo", "symlink"):
                if kind == "fifo":
                    os.mkfifo(path)
                else:
                    path.symlink_to(preserved)
                with self.subTest(name=name, kind=kind), self.assertRaisesRegex(RuntimeError, "regular"):
                    self.install(check=True)
                path.unlink()
            preserved.rename(path)
        self.assertFalse(self.prefix.exists())

    def test_backup_and_destination_changes(self):
        self.bin.mkdir(parents=True)
        self.hub.write_bytes(b"earlier")
        self.hub.chmod(0o711)
        ticket = self.install()
        backup = self.store/ticket/"bin"
        backup.rename(self.home/"unrelated")
        backup.symlink_to(self.home/"unrelated")
        with self.assertRaisesRegex(RuntimeError, "Unsafe"):
            self.rollback(ticket)
        backup.unlink()
        (self.home/"unrelated").rename(backup)
        self.web.write_bytes(b"edited")
        with self.assertRaisesRegex(RuntimeError, "preserving"):
            self.rollback(ticket)
        self.assertEqual(self.web.read_bytes(), b"edited")
        self.assertNotEqual(self.hub.read_bytes(), b"earlier")
        self.web.write_bytes((self.stage/"bin/streamhub-wpe").read_bytes())
        self.rollback(ticket)
        self.assertEqual(self.hub.read_bytes(), b"earlier")
        self.assertEqual(self.hub.stat().st_mode & 0o777, 0o711)
        self.assertFalse(self.web.exists())
        self.assertIn("verified 0", self.rollback(ticket))

    def test_inactive_tv_ticket_preserves_external_install(self):
        ticket = self.install()
        external = self.hub.read_bytes()
        self.rollback(ticket)
        self.hub.write_bytes(external)
        self.hub.chmod(0o755)
        with self.assertRaisesRegex(RuntimeError, "no longer active"):
            self.rollback(ticket)
        self.assertEqual(self.hub.read_bytes(), external)

    def install_launchers(self):
        self.bin.mkdir(parents=True)
        for path in (self.hub, self.web):
            path.write_bytes((self.stage/"bin"/path.name).read_bytes())
            path.chmod(0o755)
        return self.install(orchard_tv=False, launchers_only=True)

    def test_replayed_launcher_rollback_preserves_reenabled_entry(self):
        ticket = self.install_launchers()
        self.assertTrue(ticket.startswith("update-"))
        entry = self.desk/"org.omarchy.streamhub-youtube.desktop"
        canonical = entry.read_bytes()
        entry.write_bytes(canonical + b"X-StreamHub-Managed=true\nHidden=true\nNoDisplay=true\n")
        self.rollback(ticket)
        self.assertIn("verified 0", self.rollback(ticket))
        entry.write_bytes(canonical)
        with self.assertRaisesRegex(RuntimeError, "no longer active"):
            self.rollback(ticket)
        self.assertEqual(entry.read_bytes(), canonical)
        self.assertTrue((self.icons/(entry.stem+".svg")).exists())

    def test_legacy_launcher_plans_without_history_still_restore(self):
        self.desk.mkdir(parents=True)
        (self.desk/"streamhub.desktop").write_bytes(b"existing")
        ticket = self.install_launchers()
        plan = self.store/ticket/"plan.json"
        flat = json.loads(plan.read_text())["files"]
        self.assertEqual(len(flat), 6)
        plan.write_text(json.dumps(flat))
        (self.store/"history.json").unlink()
        self.assertIn("verified 6", self.rollback(ticket))
        self.assertTrue(self.hub.exists() and self.web.exists())
        self.assertEqual((self.desk/"streamhub.desktop").read_bytes(), b"existing")
        self.assertFalse((self.desk/"org.omarchy.streamhub-youtube.desktop").exists())

    def test_package_changes_during_install(self):
        read = self.fn["verified_bytes"]

        def intervene(path, info):
            if path == self.stage/"bin/streamhub-wpe":
                self.assertTrue(self.hub.is_file())
                path.write_bytes(b"changed after planning")
            return read(path, info)

        self.verified["verified_bytes"] = intervene
        with self.assertRaisesRegex(RuntimeError, "Changed during update"):
            self.install()
        self.assertFalse(self.web.exists())
        self.assertFalse(self.hub.exists())
        self.assertEqual(self.fn["history"](), ([], False))

    def test_interrupt_after_replace(self):
        self.bin.mkdir(parents=True)
        self.hub.write_bytes(b"previous")
        write = self.fn["write"]
        interrupted = False

        def stop(path, *args, **kwargs):
            nonlocal interrupted
            write(path, *args, **kwargs)
            if path == self.hub and not interrupted:
                self.assertTrue(kwargs["durable"])
                interrupted = True
                raise KeyboardInterrupt()

        self.verified["write"] = stop
        with self.assertRaises(KeyboardInterrupt):
            self.install()
        self.assertEqual(self.hub.read_bytes(), b"previous")
        self.assertFalse(self.web.exists())
        self.assertEqual(self.fn["history"](), ([], False))

    def test_rollback_order_and_history(self):
        ticket = self.install()
        self.assertRegex(ticket, "^tv-[a-z0-9_]{8}$")
        inode = self.hub.stat().st_ino
        self.assertIn("Already installed", self.install())
        self.stage = self.home/"more"
        self.package("--also", "jellyfin")
        self.verified["HERE"] = self.stage
        additions = self.install()
        with self.assertRaisesRegex(RuntimeError, "newest"):
            self.rollback(ticket)
        self.assertTrue((self.desk/"org.omarchy.streamhub-jellyfin.desktop").exists())
        self.rollback(additions)
        self.assertEqual(self.hub.stat().st_ino, inode)
        self.rollback(ticket)
        self.assertFalse(self.hub.exists())

    def test_active_install_and_interrupted_restore(self):
        with self.fn["transaction"](False):
            with self.assertRaises(BlockingIOError):
                self.install()
        ticket = self.install()
        restore = self.fn["restore"]

        def stop(plan, folder, names):
            restore(plan, folder, names[-1:])
            raise InterruptedError()

        with patch.dict(self.verified, restore=stop), self.assertRaises(InterruptedError):
            self.rollback(ticket)
        self.assertEqual(self.fn["history"](), ([ticket], True))
        with self.assertRaisesRegex(RuntimeError, ticket):
            self.install()
        self.rollback(ticket)
        self.assertFalse(self.hub.exists())
        self.assertEqual(self.fn["history"](), ([], False))

    def test_pairing_and_settings_untouched(self):
        paths = [self.home/name for name in (".ssh/authorized_keys", ".config/omarchy-tv-remote/receive",
                 ".config/omarchy/shell.json", ".local/share/streamhub/history.db",
                 ".local/share/applications/streamhub.desktop")]
        for p in paths:
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"fixture")
        stamp = [(p.stat().st_ino, p.read_bytes()) for p in paths]
        ticket = self.install()
        self.assertFalse((self.icons/"streamhub.svg").exists())
        self.assertEqual(stamp, [(p.stat().st_ino, p.read_bytes()) for p in paths])
        self.rollback(ticket)
        self.assertEqual(stamp, [(p.stat().st_ino, p.read_bytes()) for p in paths])

    def test_system_entries_and_separately_supplied_icons(self):
        for source in (self.system/"applications/streamhub.desktop",
                       self.system/"applications/org.omarchy.streamhub-iplayer.desktop",
                       self.system/"pixmaps/org.omarchy.streamhub-youtube.png"):
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_bytes(b"fixture")
        ticket = self.install()
        self.assertEqual([p.name for p in self.desk.iterdir()], ["org.omarchy.streamhub-youtube.desktop"])
        self.assertFalse(self.icons.exists())
        self.rollback(ticket)
        (self.system/"applications/streamhub.desktop").unlink()
        icon = self.prefix/"share/icons/hicolor/128x128/apps/streamhub.png"
        icon.parent.mkdir(parents=True)
        icon.write_bytes(b"custom")
        ticket = self.install()
        self.assertTrue((self.desk/"streamhub.desktop").exists())
        self.assertFalse((self.icons/"streamhub.svg").exists())
        self.rollback(ticket)
        self.assertEqual(icon.read_bytes(), b"custom")

    def test_rollback_after_provider_opt_out(self):
        ticket = self.install()
        preserved = {}
        for provider in ("youtube", "iplayer"):
            name = "org.omarchy.streamhub-" + provider
            entry = self.desk/(name+".desktop")
            entry.write_bytes(entry.read_bytes() + b"X-StreamHub-Managed=true\nHidden=true\nNoDisplay=true\n")
            for path in (entry, self.icons/(name+".svg")):
                preserved[path] = (path.stat().st_ino, path.read_bytes())
        self.assertIn("Already installed", self.install())
        self.rollback(ticket)
        self.assertFalse(self.hub.exists())
        self.assertFalse((self.desk/"streamhub.desktop").exists())
        self.assertIn("verified 0", self.rollback(ticket))
        self.rollback(self.install())
        self.assertEqual(preserved, {p: (p.stat().st_ino, p.read_bytes()) for p in preserved})

    def test_rollback_after_reenabling_with_managed_icon(self):
        name = "org.omarchy.streamhub-iplayer"
        shared = self.system/"pixmaps"/(name+".png")
        shared.parent.mkdir(parents=True)
        shared.write_bytes(b"original")
        ticket = self.install()
        self.assertFalse((self.icons/(name+".svg")).exists())
        entry = self.desk/(name+".desktop")
        art = self.icons/(name+"-managed.svg")
        art.write_bytes(b"managed")
        shown = entry.read_text().replace("Icon="+name, "Icon="+art.stem) + "X-StreamHub-Managed=true\n"
        entry.write_text(shown)
        self.rollback(ticket)
        self.assertEqual(entry.read_text(), shown)
        self.assertEqual(art.read_bytes(), b"managed")
        self.assertEqual(shared.read_bytes(), b"original")
        self.assertFalse(self.hub.exists())

    def test_unrecognized_provider_edits_block_rollback(self):
        ticket = self.install()
        entry = self.desk/"org.omarchy.streamhub-youtube.desktop"
        original = entry.read_bytes()
        valid = original + b"X-StreamHub-Managed=true\nHidden=true\nNoDisplay=true\n"
        for old, new in ((b"--youtube", b"--provider iplayer"), (b"TryExec=streamhub-open", b"TryExec=other"),
                         (b"StartupWMClass=org.", b"StartupWMClass=other."),
                         (b"Name=YouTube", b"Name=Custom"),
                         (b"Hidden=true", b"Hidden=false"), (b"Hidden=true", b"Hidden=false\nHidden=true"),
                         (b"X-StreamHub-Managed", b"[Other]\nX-StreamHub-Managed"),
                         (b"X-StreamHub-Managed=true", b"X-StreamHub-Managed=false")):
            changed = valid.replace(old, new)
            entry.write_bytes(changed)
            with self.subTest(field=old), self.assertRaisesRegex(RuntimeError, "preserving"):
                self.rollback(ticket)
            self.assertEqual(entry.read_bytes(), changed)
            self.assertTrue(self.hub.exists())
        entry.write_bytes(original)
        self.rollback(ticket)

    def test_entry_created_while_installing(self):
        entry = self.desk/"streamhub.desktop"
        link = os.link

        def intervene(src, dst):
            if dst == entry:
                entry.write_bytes(content)
                entry.chmod(0o644)
            link(src, dst)

        for content in (b"new user shortcut", (self.stage/entry.relative_to(self.prefix)).read_bytes()):
            with patch("os.link", intervene), self.assertRaises(FileExistsError):
                self.install()
            self.assertEqual(entry.read_bytes(), content)
            self.assertFalse(self.hub.exists())
            self.assertFalse((self.desk/"org.omarchy.streamhub-youtube.desktop").exists())
            self.assertEqual(self.fn["history"](), ([], False))
            entry.unlink()


if __name__ == "__main__":
    unittest.main()
