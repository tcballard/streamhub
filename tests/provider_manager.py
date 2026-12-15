#!/usr/bin/env python3
"""Exercise the real StreamHub provider manager in disposable user and system data roots."""
import argparse
import configparser
import ctypes
import json
import os
from pathlib import Path
import shutil
import socket
import stat
import subprocess
import tempfile
import unittest
from unittest.mock import patch
from xml.etree import ElementTree


ROOT = Path(__file__).resolve().parents[1]
PROVIDERS = {
    "youtube": "YouTube", "netflix": "Netflix", "prime": "Prime Video", "disney": "Disney+",
    "max": "Max", "iplayer": "BBC iPlayer", "appletv": "Apple TV+", "twitch": "Twitch",
    "paramount": "Paramount+", "itvx": "ITVX", "plex": "Plex", "jellyfin": "Jellyfin",
}
IN_HUB = {"youtube", "netflix", "prime", "disney", "max", "iplayer"}
PREFIX = "org.omarchy.streamhub-"
PRIVATE = (b"media.invalid", b"fixture-private", b"fixture-browser")


def block_network():
    """Fail on IPv4/IPv6 socket creation in this test process and its children only."""
    try:
        lib = ctypes.CDLL("libseccomp.so.2")
    except OSError:
        print("SKIP socket guard (libseccomp unavailable)")
        return

    class Match(ctypes.Structure):
        _fields_ = [("index", ctypes.c_uint), ("op", ctypes.c_int),
                    ("value", ctypes.c_uint64), ("unused", ctypes.c_uint64)]

    lib.seccomp_init.restype = ctypes.c_void_p
    ctx = ctypes.c_void_p(lib.seccomp_init(0x7fff0000))  # SCMP_ACT_ALLOW
    assert ctx
    nr = lib.seccomp_syscall_resolve_name(b"socket")
    for family in (socket.AF_INET, socket.AF_INET6):
        eq = Match(0, 4, family, 0)  # SCMP_CMP_EQ
        kill = ctypes.c_uint32(0x80000000)  # SCMP_ACT_KILL_PROCESS
        assert lib.seccomp_rule_add_array(ctx, kill, nr, 1, ctypes.byref(eq)) == 0
    assert lib.seccomp_load(ctx) == 0
    lib.seccomp_release(ctx)
    print("IPv4 and IPv6 socket guard active", flush=True)


def put(path, data):
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    if not isinstance(data, bytes):
        data = json.dumps(data, ensure_ascii=False).encode()
    path.write_bytes(data)


def snapshot(*files):
    return [(p.stat().st_ino, p.stat().st_mode, p.stat().st_mtime_ns, p.read_bytes()) for p in files]


class Manager(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)
        self.home = self.base/"home"
        self.home.mkdir(mode=0o700)
        self.system = self.base/"system"
        self.system.mkdir()
        self.data = self.home/".local/share"
        self.config = self.home/".config"
        self.settings = self.config/"stream/services.json"
        self.import_path = self.home/"fixture-private.json"
        self.program = BUILD/"streamhub"
        run = self.home/"run"
        run.mkdir(mode=0o700)
        self.env = dict(PATH="/usr/bin:/bin", HOME=str(self.home), TMPDIR=str(self.base),
                        LC_ALL="C.UTF-8", XDG_CONFIG_HOME=str(self.config), XDG_CONFIG_DIRS=str(self.system),
                        XDG_DATA_HOME=str(self.data), XDG_DATA_DIRS=str(self.system),
                        XDG_CACHE_HOME=str(self.home/".cache"), XDG_STATE_HOME=str(self.home/".local/state"),
                        XDG_RUNTIME_DIR=str(run), DBUS_SESSION_BUS_ADDRESS="unix:path="+str(run/"no-bus"),
                        DBUS_SYSTEM_BUS_ADDRESS="unix:path="+str(run/"no-system-bus"))
        self.protected = [self.data/"omarchy-streaming/history.json", self.data/"stream/profiles/cookies",
                          self.home/".cache/streamhub/feeds.json", self.config/"omarchy/shell.json"]
        for file in self.protected:
            put(file, b"fixture-private")
        self.previous = snapshot(*self.protected)

    def tearDown(self):
        self.assertEqual(self.previous, snapshot(*self.protected))
        self.assertFalse((self.data/"stream/history.json").exists())

    def invoke(self, *args, status=0):
        result = subprocess.run(args, cwd=self.home, env=self.env, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=12)
        self.assertFalse(any(marker in result.stdout + result.stderr for marker in PRIVATE),
                         "CLI output disclosed a private field")
        self.assertEqual(result.returncode, status, f"{Path(args[0]).name} returned unexpected status")
        if status:
            self.assertFalse(result.stdout)
            self.assertTrue(result.stderr.strip())
        return result.stdout

    def apps(self, *args, status=0):
        data = self.invoke(self.program, "apps", *args, "--json", status=status)
        if status:
            return
        rows = json.loads(data)
        self.assertIsInstance(rows, list)
        by_id = {row["id"]: row for row in rows}
        self.assertEqual(len(rows), len(by_id))
        self.assertTrue(PROVIDERS.keys() <= by_id.keys())
        for key, row in by_id.items():
            self.assertEqual(set(row), {"id", "name", "custom", "enabled", "inHub", "engine"})
            self.assertIs(row["custom"], key not in PROVIDERS)
            self.assertEqual(row["engine"], "native" if key == "youtube" else "wpe")
            if key in PROVIDERS:
                self.assertEqual(row["name"], PROVIDERS[key])
            self.assertIsInstance(row["enabled"], bool)
            self.assertIsInstance(row["inHub"], bool)
        return by_id

    def entry(self, key):
        return self.data/"applications"/(PREFIX+key+".desktop")

    def icon(self, key, suffix="-managed"):
        return self.data/"icons/hicolor/scalable/apps"/(PREFIX+key+suffix+".svg")

    def check_entry(self, key, *, hidden=False, managed=True):
        path = self.entry(key)
        raw = path.read_bytes()
        self.assertFalse(any(marker in raw for marker in PRIVATE))
        config = configparser.RawConfigParser()
        config.read_string(raw.decode())
        self.assertEqual(config.sections(), ["Desktop Entry"])
        item = config["Desktop Entry"]
        self.assertEqual(item["Type"], "Application")
        self.assertEqual(item["StartupWMClass"], PREFIX+key)
        self.assertEqual(item["TryExec"], "streamhub-open")
        command = "--youtube" if key == "youtube" else "--provider "+key
        self.assertEqual(item["Exec"], "streamhub-open "+command)
        self.assertEqual(item.get("X-StreamHub-Managed"), "true" if managed else None)
        self.assertEqual(item.getboolean("Hidden", False), hidden)
        self.assertEqual(item.getboolean("NoDisplay", False), hidden)
        icon = self.icon(key, "-managed" if managed and not hidden else "")
        self.assertEqual(item["Icon"], icon.stem)
        if not hidden:
            self.assertFalse(any(marker in icon.read_bytes() for marker in PRIVATE))
            self.assertEqual(ElementTree.parse(icon).getroot().tag, "{http://www.w3.org/2000/svg}svg")
        if VALIDATOR:
            self.invoke(VALIDATOR, path)
        return item

    def test_catalog_enable_repeat_disable(self):
        rows = self.apps("list")
        self.assertEqual(set(rows), PROVIDERS.keys())
        self.assertEqual({k for k, r in rows.items() if r["inHub"]}, IN_HUB)
        self.assertFalse(any(r["enabled"] for r in rows.values()))
        self.assertFalse(self.settings.exists())
        self.assertIn(b"apps import", self.invoke(self.program, "apps", "--help"))
        self.apps("enable", "unknown", status=1)
        self.apps("enable", status=2)
        self.assertFalse(self.settings.exists())
        for key in PROVIDERS:
            with self.subTest(provider=key):
                shown = self.apps("enable", key)
                self.assertTrue(shown[key]["enabled"] and shown[key]["inHub"])
                self.check_entry(key)
                files = (self.settings, self.entry(key), self.icon(key))
                before = snapshot(*files)
                self.assertEqual(self.apps("enable", key), shown)
                self.assertEqual(snapshot(*files), before)
                hidden = self.apps("disable", key)
                self.assertFalse(hidden[key]["enabled"])
                self.assertEqual(hidden[key]["inHub"], key == "youtube")
                before = snapshot(self.settings)
                self.assertEqual(self.apps("disable", key), hidden)
                self.assertEqual(snapshot(self.settings), before)
                self.check_entry(key, hidden=True)
                self.assertFalse(self.icon(key).exists())

    def test_visibility_reads_only_main_group(self):
        key = "twitch"
        self.apps("enable", key)
        path = self.entry(key)
        original = path.read_bytes()
        command = b"Exec=streamhub-open --provider twitch"
        for data in (original + b"Hidden = true\n", original + b"NoDisplay= true\n",
                     original.replace(command, b"Exec=another-app") + b"\n[Desktop Action TV]\n" + command + b"\n"):
            put(path, data)
            before = snapshot(path)
            self.assertFalse(self.apps("list")[key]["enabled"])
            self.apps("disable", key, status=1)
            self.assertEqual(before, snapshot(path))
        put(path, original.replace(b"Exec=", b"Exec = ").replace(b"\n", b"\r\n"))
        self.assertTrue(self.apps("list")[key]["enabled"])

    def test_missing_companions_never_publish_broken_apps(self):
        private = self.home/".local/bin"
        private.mkdir(parents=True)
        self.program = private/"streamhub"
        shutil.copy2(BUILD/"streamhub", self.program)
        self.apps("enable", "youtube", status=1)
        shutil.copy2(BUILD/"streamhub-open", private)
        for key in ("youtube", "iplayer"):
            self.apps("enable", key, status=1)
            self.assertFalse(self.entry(key).exists() or self.icon(key).exists())
        self.assertFalse(self.settings.exists())
        shutil.copy2(BUILD/"streamhub-wpe", private)
        self.assertTrue(self.apps("enable", "iplayer")["iplayer"]["enabled"])
        (private/"streamhub-wpe").chmod(0o600)
        self.assertFalse(self.apps("disable", "iplayer")["iplayer"]["enabled"])
        self.apps("enable", "iplayer", status=1)
        self.check_entry("iplayer", hidden=True)
        self.assertFalse(self.icon("iplayer").exists())

    def test_custom_import_reimport_and_collisions(self):
        key = "custom-library-2"
        site = dict(id=key, name="<& Écran 東京 🎞", url="https://media.invalid/fixture-private?view=films",
                    engine="wpe", color="#83BEE1")
        put(self.import_path, site)
        rows = self.apps("import", self.import_path)
        self.assertEqual(len(rows), len(PROVIDERS)+1)
        self.assertEqual(rows[key], dict(id=key, name=site["name"], engine="wpe",
                                         enabled=True, inHub=True, custom=True))
        self.assertEqual(self.check_entry(key)["Name"], site["name"])
        self.assertIn("<&", "".join(ElementTree.parse(self.icon(key)).getroot().itertext()))
        self.assertIn(site["name"].encode(), self.invoke(self.program, "apps", "list"))
        self.assertEqual(stat.S_IMODE(self.settings.stat().st_mode), 0o600)
        files = (self.entry(key), self.icon(key), self.settings)
        before = snapshot(*files)
        self.assertEqual(self.apps("import", self.import_path), rows)
        for edit in (dict(name="Different"), dict(url="https://media.invalid/other"), dict(color="#000000")):
            put(self.import_path, {**site, **edit})
            self.apps("import", self.import_path, status=1)
        self.assertEqual(snapshot(*files), before)
        off = self.apps("disable", key)
        self.assertFalse(off[key]["enabled"] or off[key]["inHub"])
        self.assertFalse(self.entry(key).exists() or self.icon(key).exists())
        saved = json.loads(self.settings.read_bytes())["custom"]
        self.assertEqual(len(saved), 1)
        self.assertEqual(saved[0]["url"], site["url"])
        self.assertFalse(saved[0]["enabled"])
        put(self.import_path, site)
        self.assertEqual(self.apps("import", self.import_path), rows)
        self.assertEqual(len(json.loads(self.settings.read_bytes())["custom"]), 1)

        # Automatic IDs are deterministic. A collision may never replace another service.
        auto = dict(name="東京", url="media.invalid:8096/library")
        put(self.import_path, auto)
        auto_rows = self.apps("import", self.import_path)
        added, = set(auto_rows) - set(rows)
        self.assertTrue(added.startswith("custom-"))
        self.check_entry(added)
        self.assertEqual(self.apps("import", self.import_path), auto_rows)
        put(self.import_path, {**auto, "name": "大阪"})
        self.apps("import", self.import_path, status=1)
        self.assertEqual(self.apps("list"), auto_rows)

    def test_invalid_imports_and_credentials(self):
        base = dict(name="Fixture", url="https://media.invalid/catalog")
        malformed = [
            b"{", b"[]", b"\xff", json.dumps(base).encode().ljust(16385),
            b'{"name":"a","na\\u006de":"b","url":"https://media.invalid"}',
            {"name": "Missing URL"}, {"url": base["url"]},
            *({**base, **edit} for edit in (
                dict(id="youtube"), dict(id="../other"), dict(id="custom--broken"),
                dict(name=3), dict(name="Title\nExec=other"), dict(name="A"*97), dict(name="Line\u2028Break"),
                dict(name="Title\u202eABC"), dict(name="\u2067RTL\u2069"), dict(name="\u200d"),
                dict(engine="browser"), dict(color="red"), dict(exec="other"),
                dict(icon="https://media.invalid/icon.svg"), dict(token="fixture-private"),
            )),
            *({**base, "url": value} for value in (
                "file:///etc/hosts", "javascript:alert(1)", "https://", "https://media.invalid:0",
                "https://media.invalid:/video",
                "https://media.invalid/%0a", "https://media.invalid/"+"a"*8191,
                "https://user:test@media.invalid", "https://user@media.invalid",
                "https://media.invalid/?password=fixture-private",
                "https://media.invalid/?access_%74oken=fixture-private",
                "https://media.invalid/#/web?X-Plex-Token=fixture-private",
                "https://media.invalid/?q=1&AuThOrIzAtIoN=fixture-private",
            )),
        ]
        for index, data in enumerate(malformed):
            with self.subTest(case=index), tempfile.TemporaryDirectory(dir=self.base) as tmp, \
                    patch.dict(self.env, XDG_CONFIG_HOME=tmp, XDG_DATA_HOME=tmp):
                put(self.import_path, data)
                self.apps("import", self.import_path, status=1)
                self.assertFalse(any(Path(tmp).iterdir()))
        self.import_path.unlink()
        target = self.home/"valid.json"
        put(target, base)
        self.import_path.symlink_to(target)
        self.apps("import", self.import_path, status=1)
        self.import_path.unlink()
        os.mkfifo(self.import_path)
        self.apps("import", self.import_path, status=1)
        self.assertFalse(self.settings.exists())

    def test_invalid_settings_preserved(self):
        custom = dict(id="custom-name", name="TV", url="https://media.invalid")
        cases = (b"", b"{", b"[]", b'{"enabled":{},"enabled":{}}', b"{}".ljust(1024*1024+1),
                 {"custom": {}}, {"enabled": []}, {"enabled": {"netflix": "yes"}},
                 {"sponsorblock": "no"}, {"youtube_cookies": False},
                 {"custom": [custom, custom]}, {"custom": [{**custom, "name": 1234}]},
                 {"custom": [{**custom, "icon": "file:///unexpected"}]},
                 {"custom": [custom, {**custom, "id": "custom-other",
                                      "url": "https://media.invalid?token=fixture-private"}]})
        for index, body in enumerate(cases):
            with self.subTest(case=index):
                put(self.settings, body)
                original = snapshot(self.settings)
                self.apps("enable", "youtube", status=1)
                self.assertEqual(snapshot(self.settings), original)
                self.assertFalse(self.entry("youtube").exists() or self.icon("youtube").exists())
        self.settings.unlink()
        target = self.home/"unrelated.json"
        put(target, {})
        original = snapshot(target)
        self.settings.symlink_to(target)
        self.apps("enable", "youtube", status=1)
        self.assertTrue(self.settings.is_symlink())
        self.assertEqual(snapshot(target), original)
        self.settings.unlink()
        os.mkfifo(self.settings)
        self.apps("list", status=1)
        self.apps("enable", "youtube", status=1)
        self.assertTrue(self.settings.is_fifo())
        self.assertFalse(self.entry("youtube").exists() or self.icon("youtube").exists())

    def test_existing_edits_and_special_files(self):
        key = "netflix"
        self.apps("enable", key)
        entry, icon = self.entry(key), self.icon(key)
        for path, other in ((entry, icon), (icon, entry)):
            before = snapshot(self.settings, other)
            target = self.home/path.name
            path.rename(target)
            initial = snapshot(target)
            for kind in ("symlink", "fifo", "edited"):
                with self.subTest(file=path.suffix, kind=kind):
                    if kind == "symlink":
                        path.symlink_to(target)
                    elif kind == "fifo":
                        os.mkfifo(path)
                    else:
                        put(path, target.read_bytes()+b"# user edit\n")
                    self.apps("disable", key, status=1)
                    self.apps("enable", key, status=1)
                    self.assertEqual(snapshot(self.settings, other), before)
                    self.assertEqual(snapshot(target), initial)
                    if kind == "symlink":
                        self.assertEqual(path.readlink(), target)
                    elif kind == "fifo":
                        self.assertTrue(path.is_fifo())
                    else:
                        self.assertEqual(path.read_bytes(), target.read_bytes()+b"# user edit\n")
                    path.unlink()
            target.rename(path)
        self.apps("disable", key)

    def test_legacy_preferences(self):
        legacy = self.config/"omarchy-streaming/services.json"
        # A failed migration must not create a new file that shadows the original.
        put(legacy, b"{")
        broken = snapshot(legacy)
        self.apps("enable", "iplayer", status=1)
        self.assertEqual(snapshot(legacy), broken)
        self.assertFalse(self.settings.exists() or self.entry("iplayer").exists())
        custom = dict(id="custom-library", name="Library", url="https://media.invalid/fixture-private",
                      enabled=False, extension={"rating": 4})
        data = dict(enabled=dict(netflix=False, future=True), custom=[custom], sponsorblock=True,
                    youtube_cookies="fixture-browser", extension={"nested": ["untouched", 2]})
        put(legacy, data)
        original = snapshot(legacy)
        before = self.apps("list")
        self.assertFalse(before["netflix"]["inHub"] or before[custom["id"]]["inHub"])
        self.assertFalse(self.settings.exists())
        self.apps("enable", "iplayer")
        saved = json.loads(self.settings.read_bytes())
        for key in ("youtube_cookies", "sponsorblock", "extension"):
            self.assertEqual(saved[key], data[key])
        for key, value in custom.items():
            self.assertEqual(saved["custom"][0][key], value)
        self.assertTrue(saved["enabled"]["future"])
        self.assertFalse(saved["enabled"]["netflix"])
        self.assertEqual(stat.S_IMODE(self.settings.stat().st_mode), 0o600)
        self.assertEqual(snapshot(legacy), original)

    def test_inherited_launchers(self):
        for key in ("youtube", "iplayer"):
            system = self.system/"applications"/self.entry(key).name
            put(system, (ROOT/"share"/system.name).read_bytes())
            initial = snapshot(system)
            self.assertTrue(self.apps("list")[key]["enabled"])
            self.assertFalse(self.apps("disable", key)[key]["enabled"])
            self.check_entry(key, hidden=True)
            mask = snapshot(self.entry(key))
            self.apps("disable", key)
            self.assertEqual(snapshot(self.entry(key)), mask)
            self.assertTrue(self.apps("enable", key)[key]["enabled"])
            self.assertFalse(self.entry(key).exists() or self.icon(key).exists())
            self.assertEqual(snapshot(system), initial)

    def test_cmake_user_upgrade_and_distribution(self):
        if not (BUILD/"cmake_install.cmake").is_file():
            self.skipTest("Requires a CMake build directory")
        prefix = self.home/".local"
        install = ("cmake", "--install", BUILD, "--prefix", prefix)
        self.invoke(*install)
        self.program = prefix/"bin/streamhub"
        self.assertTrue(self.apps("list")["iplayer"]["enabled"])
        self.apps("disable", "iplayer")
        put(self.entry("youtube"), b"customized")
        put(self.icon("youtube", ""), b"customized artwork")
        files = (self.settings, self.entry("iplayer"), self.entry("youtube"), self.icon("youtube", ""))
        previous = snapshot(*files)
        self.invoke(*install)
        self.assertFalse(self.apps("list")["iplayer"]["enabled"])
        stage = self.base/"pkg"
        with patch.dict(self.env, DESTDIR=str(stage)):
            self.invoke(*install)
        for key in ("iplayer", "youtube"):
            path = self.entry(key)
            self.assertEqual((stage/path.relative_to("/")).read_bytes(), (ROOT/"share"/path.name).read_bytes())
        self.assertEqual(snapshot(*files), previous)

    def test_hidden_before_package_upgrade(self):
        default = self.base/"default"
        full = self.base/"full"
        for stage, flags in ((default, []), (full, ["--all-providers"])):
            self.invoke(ROOT/"bin/provider-apps", "stage", "--build", BUILD, "--out", stage, *flags)
        self.invoke(default/"provider-apps", "install")
        self.program = self.home/".local/bin/streamhub"
        key = "jellyfin"
        self.assertTrue(self.apps("enable", key)[key]["enabled"])
        self.assertFalse(self.apps("disable", key)[key]["enabled"])
        self.check_entry(key, hidden=True)
        mask = snapshot(self.entry(key))
        self.invoke(full/"provider-apps", "install")
        self.assertEqual(mask, snapshot(self.entry(key)))
        rows = self.apps("list")
        self.assertTrue(rows["plex"]["enabled"])
        self.assertFalse(rows[key]["enabled"] or rows[key]["inHub"])
        self.assertTrue(self.apps("enable", key)[key]["enabled"])
        self.check_entry(key)

    def test_packaged_opt_out_upgrade_and_rollback(self):
        stage = self.base/"package"
        self.invoke(ROOT/"bin/provider-apps", "stage", "--build", BUILD, "--out", stage, "--all-providers")
        installer = stage/"provider-apps"

        def install():
            result = self.invoke(installer, "install")
            self.assertTrue(result.startswith(b"Rollback ID update-"))
            return result.splitlines()[0].decode().split()[-1]

        original = install()
        self.program = self.home/".local/bin/streamhub"
        self.assertTrue(all(row["enabled"] for row in self.apps("list").values()))
        canonical = {key: self.entry(key).read_bytes() for key in PROVIDERS}
        for key in PROVIDERS:
            self.assertFalse(self.apps("disable", key)[key]["enabled"])
            self.check_entry(key, hidden=True)
        files = [self.settings, *(self.entry(k) for k in PROVIDERS), *(self.icon(k, "") for k in PROVIDERS)]
        hidden = snapshot(*files)
        self.assertIn(b"Already installed", self.invoke(installer, "install"))
        # Exercise a real update without making any launcher changes part of its plan.
        self.program.with_name("streamhub-open").chmod(0o700)
        update = install()
        self.assertEqual(hidden, snapshot(*files))
        self.invoke(installer, "rollback", update)
        self.assertEqual(hidden, snapshot(*files))
        self.program.with_name("streamhub-open").chmod(0o755)
        for key in PROVIDERS:
            self.assertTrue(self.apps("enable", key)[key]["enabled"])
            self.assertEqual(self.entry(key).read_bytes(), canonical[key])
            self.assertFalse(self.icon(key).exists())
        self.apps("disable", "youtube")
        mask = snapshot(self.entry("youtube"), self.icon("youtube", ""))
        self.invoke(installer, "rollback", original)
        self.assertFalse(self.program.exists() or self.entry("iplayer").exists())
        self.assertEqual(mask, snapshot(self.entry("youtube"), self.icon("youtube", "")))
        install()
        self.assertFalse(self.apps("list")["youtube"]["enabled"])
        self.assertTrue(self.apps("enable", "youtube")["youtube"]["enabled"])
        self.assertEqual(self.entry("youtube").read_bytes(), canonical["youtube"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    options, tests = parser.parse_known_args()
    if not __debug__:
        parser.error("Enable Python assertions")
    os.umask(0o077)
    BUILD = options.build.resolve(strict=True)
    VALIDATOR = shutil.which("desktop-file-validate")
    if not VALIDATOR:
        print("SKIP desktop-file-validate (not installed)")
    block_network()
    unittest.main(argv=[__file__, *tests], verbosity=2)
