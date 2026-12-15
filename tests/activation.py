#!/usr/bin/env python3
"""Test late replies and older playback owners with a throwaway session bus."""

import argparse
import fcntl
import os
from pathlib import Path
import subprocess as sp
import tempfile

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

NAME = "org.mpris.MediaPlayer2.streamhub"
OBJECT = "/org/mpris/MediaPlayer2"
CONTROL = "org.omarchy.StreamHub"


class Legacy(dbus.service.Object):
    def __init__(self, name):
        super().__init__(name, OBJECT)
        self.calls = []

    @dbus.service.method(CONTROL, in_signature="b", out_signature="")
    def Activate(self, resume):
        self.calls.append(("legacy", bool(resume)))


class PerApp(Legacy):
    @dbus.service.method(CONTROL, in_signature="bb", out_signature="")
    def ActivateApp(self, youtube, resume):
        self.calls.append(("app", bool(youtube), bool(resume)))


class SlowTV(PerApp):
    @dbus.service.method(CONTROL, in_signature="bb", out_signature="", async_callbacks=("done", "fail"))
    def ActivateTV(self, youtube, resume, done, fail):
        self.calls.append(("tv", bool(youtube), bool(resume)))
        self.late_reply = done


class SlowApp(Legacy):
    @dbus.service.method(CONTROL, in_signature="bb", out_signature="", async_callbacks=("done", "fail"))
    def ActivateApp(self, youtube, resume, done, fail):
        self.calls.append(("app", bool(youtube), bool(resume)))
        self.late_reply = done


def exercise(owner, executable, args, env, expected, status, prefix=()):
    loop = GLib.MainLoop()
    with sp.Popen([*prefix, executable, *args], env=env, stdout=sp.DEVNULL, stderr=sp.DEVNULL) as process:

        def check():
            if process.poll() is None:
                return True
            loop.quit()
            return False

        def expired():
            process.kill()
            loop.quit()
            return False

        poll = GLib.timeout_add(20, check)
        watchdog = GLib.timeout_add_seconds(6, expired)
        loop.run()
        if process.poll() is None:
            GLib.source_remove(poll)
        else:
            GLib.source_remove(watchdog)
        assert process.wait() == status, (executable.name, process.returncode, owner.calls)
        assert owner.calls == [expected], owner.calls
        if isinstance(owner, (SlowTV, SlowApp)):
            owner.late_reply()
        owner.remove_from_connection()
    print("PASS", executable.name, *args, *expected, "single request", flush=True)


def web(launcher, env, prefix):
    # No website or display. A private profile with a real lock and FIFO
    # stands in for a running browser. Never accept provider text as a path.
    runtime = Path(env["XDG_RUNTIME_DIR"])
    profile = runtime / ".local/share/streamhub/wpe/data"
    profile.mkdir(parents=True)
    st = profile.stat()
    channels = runtime / f"streamhub-wpe-{st.st_dev}-{st.st_ino}"
    channels.mkdir(mode=0o700)
    os.mkfifo(channels / "activate-iplayer", mode=0o600)
    os.mkfifo(channels / "release", mode=0o600)
    lock = os.open(profile, os.O_RDONLY | os.O_DIRECTORY)
    activation = os.open(channels / "activate-iplayer", os.O_RDWR | os.O_NONBLOCK)
    release = os.open(channels / "release", os.O_RDWR | os.O_NONBLOCK)
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        for token, expected in [("", b"\n"), ("fixture", b"fixture\n"), ("bad\nextra", b"\n")]:
            sp.run([*prefix, launcher, "--provider", "iplayer"], env={**env, "XDG_ACTIVATION_TOKEN": token},
                   check=True, timeout=5, capture_output=True)
            assert os.read(activation, 4096) == expected
        try:
            os.read(release, 4096)
            raise AssertionError("same-provider launch requested browser shutdown")
        except BlockingIOError:
            pass
    finally:
        for fd in (activation, release, lock):
            os.close(fd)
    print("PASS matching browser window, activation tokens, no profile handoff")


def main(build, sdk):
    if not __debug__:
        raise SystemExit("Enable Python assertions")
    DBusGMainLoop(set_as_default=True)
    with tempfile.TemporaryDirectory(prefix="streamhub-owner-") as root:
        address = "unix:path=" + root + "/session"
        env = dict(
            PATH="/usr/bin:/bin",
            LC_ALL="C.UTF-8",
            HOME=root,
            XDG_RUNTIME_DIR=root,
            QT_QPA_PLATFORM="minimal",
            QT_QUICK_BACKEND="software",
            DBUS_SESSION_BUS_ADDRESS=address,
            DBUS_SYSTEM_BUS_ADDRESS="unix:path=" + root + "/absent",
        )
        with sp.Popen(
            ["dbus-daemon", "--session", "--nofork", "--address=" + address, "--print-address=1"],
            env=env,
            stdout=sp.PIPE,
        ) as daemon:
            try:
                assert daemon.stdout.readline().decode().startswith(address)
                bus = dbus.bus.BusConnection(address)
                name = dbus.service.BusName(NAME, bus=bus, do_not_queue=True)
                prefix = []
                if sdk:
                    prefix = ["qemu-aarch64-static", "-cpu", "cortex-a57", "-L", sdk, "-E", "LD_BIND_NOW=1"]
                else:
                    tv = ["--tv", "--resume-latest"]
                    exercise(SlowTV(name), build / "streamhub-youtube", tv, env, ("tv", True, True), 1)
                    exercise(PerApp(name), build / "streamhub-youtube", tv, env, ("app", True, True), 0)
                    exercise(PerApp(name), build / "streamhub", [], env, ("app", False, False), 0)
                    exercise(Legacy(name), build / "streamhub", tv, env, ("legacy", True), 0)
                launcher = build / "streamhub-open"
                for flag, youtube in (("--youtube", True), ("--hub", False)):
                    for owner, code in ((PerApp, 0), (SlowApp, 1)):
                        exercise(owner(name), launcher, [flag], env, ("app", youtube, False), code, prefix)
                    if not sdk:  # The fallback exec needs a native kernel for its target ELF.
                        exercise(Legacy(name), launcher, [flag], env, ("legacy", False), 0)
                for args in ([], ["--provider", "youtube"], ["--provider", "unknown"],
                             ["--youtube", "--resume-latest"], ["--hub", "--youtube"],
                             ["--provider", "iplayer", "extra"]):
                    result = sp.run([*prefix, launcher, *args], env=env, capture_output=True, timeout=4)
                    assert result.returncode == 2, args
                web(launcher, env, prefix)
                del name
                bus.close()
            finally:
                daemon.terminate()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--sdk", type=Path, help="exercise the ARM dispatcher via QEMU and this SDK")
    args = parser.parse_args()
    main(args.build.resolve(strict=True), args.sdk.resolve(strict=True) if args.sdk else None)
