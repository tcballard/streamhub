#!/usr/bin/env python3
"""Zero-dependency Linux hidraw -> uinput daemon for Apple Siri Remote (004C:026D / 05AC:026D).

Works identically on x86_64 Omarchy and aarch64 Omarchy A (Apple TV HD).
Run with --inspect to print raw HID packets for verifying button/touch offsets.
"""

import argparse
import errno
import fcntl
import glob
import os
import select
import shlex
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path

# Linux input event constants
EV_SYN = 0x00
EV_KEY = 0x01
EV_REL = 0x02
SYN_REPORT = 0x00

REL_X = 0x00
REL_Y = 0x01

KEY_ESC = 1
KEY_ENTER = 28
KEY_UP = 103
KEY_LEFT = 105
KEY_RIGHT = 106
KEY_DOWN = 108
KEY_VOLUMEDOWN = 114
KEY_VOLUMEUP = 115
KEY_PLAYPAUSE = 164
KEY_HOMEPAGE = 172
KEY_F13 = 183
BTN_LEFT = 0x110
BTN_RIGHT = 0x111

# uinput ioctls (Linux generic, same on x86_64 & aarch64)
UI_SET_EVBIT = 0x40045564
UI_SET_KEYBIT = 0x40045565
UI_SET_RELBIT = 0x40045566
UI_DEV_SETUP = 0x405C5503
UI_DEV_CREATE = 0x5501
UI_DEV_DESTROY = 0x5502

BUS_BLUETOOTH = 0x05

# 1st-gen Apple Siri Remote BLE HID button bitmask (Report ID 0x01)
BUTTON_MAP = {
    0x0001: ("menu", KEY_ESC),
    0x0002: ("home", KEY_HOMEPAGE),
    0x0004: ("siri", KEY_F13),
    0x0008: ("vol_up", KEY_VOLUMEUP),
    0x0010: ("vol_down", KEY_VOLUMEDOWN),
    0x0020: ("click", BTN_LEFT),
    0x0040: ("play_pause", KEY_PLAYPAUSE),
}


def find_siri_remote() -> str | None:
    for uevent in sorted(glob.glob("/sys/class/hidraw/hidraw*/device/uevent")):
        try:
            text = Path(uevent).read_text(encoding="utf-8", errors="ignore").upper()
        except OSError:
            continue
        if "026D" in text and ("004C" in text or "05AC" in text):
            return f"/dev/{Path(uevent).parent.parent.name}"
    return None


class UInputDevice:
    """Minimal pure-Python /dev/uinput virtual mouse + keyboard."""

    def __init__(self, name: str = "Apple Siri Remote (Omarchy)"):
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_KEY)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_REL)
        for key in (
            BTN_LEFT,
            BTN_RIGHT,
            KEY_ESC,
            KEY_ENTER,
            KEY_UP,
            KEY_DOWN,
            KEY_LEFT,
            KEY_RIGHT,
            KEY_VOLUMEUP,
            KEY_VOLUMEDOWN,
            KEY_PLAYPAUSE,
            KEY_HOMEPAGE,
            KEY_F13,
        ):
            fcntl.ioctl(self.fd, UI_SET_KEYBIT, key)
        for rel in (REL_X, REL_Y):
            fcntl.ioctl(self.fd, UI_SET_RELBIT, rel)

        # struct uinput_setup { struct input_id id (4x u16); char name[80]; u32 ff_effects_max; }
        setup = struct.pack(
            "<HHHH80sI",
            BUS_BLUETOOTH,
            0x05AC,
            0x026D,
            0x0001,
            name.encode("utf-8")[:79],
            0,
        )
        fcntl.ioctl(self.fd, UI_DEV_SETUP, setup)
        fcntl.ioctl(self.fd, UI_DEV_CREATE)

    def _write_event(self, ev_type: int, code: int, value: int) -> None:
        # 64-bit Linux struct input_event: (tv_sec: q, tv_usec: q, type: H, code: H, value: i)
        ev = struct.pack("<qqHHi", 0, 0, ev_type, code, value)
        os.write(self.fd, ev)

    def key(self, code: int, pressed: bool) -> None:
        self._write_event(EV_KEY, code, 1 if pressed else 0)
        self._write_event(EV_SYN, SYN_REPORT, 0)

    def move(self, dx: int, dy: int) -> None:
        if dx == 0 and dy == 0:
            return
        if dx:
            self._write_event(EV_REL, REL_X, dx)
        if dy:
            self._write_event(EV_REL, REL_Y, dy)
        self._write_event(EV_SYN, SYN_REPORT, 0)

    def close(self) -> None:
        try:
            fcntl.ioctl(self.fd, UI_DEV_DESTROY)
        except OSError:
            pass
        try:
            os.close(self.fd)
        except OSError:
            pass


class SiriRemoteParser:
    def __init__(self, uinput: UInputDevice | None, voice_cmd: str | None, sensitivity: float):
        self.uinput = uinput
        self.voice_cmd = voice_cmd
        self.sensitivity = sensitivity
        self.prev_buttons = 0
        self.last_touch: tuple[int, int] | None = None

    def handle_packet(self, data: bytes) -> None:
        if not data:
            return
        report_id = data[0]

        # Report 0x01: button bitmask (2 bytes little-endian)
        if report_id == 0x01 and len(data) >= 3:
            mask = struct.unpack_from("<H", data, 1)[0]
            changed = mask ^ self.prev_buttons
            if changed:
                for bit, (name, keycode) in BUTTON_MAP.items():
                    if changed & bit:
                        pressed = bool(mask & bit)
                        if name == "siri" and self.voice_cmd:
                            if pressed:
                                subprocess.Popen(
                                    shlex.split(self.voice_cmd),
                                    stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL,
                                    start_new_session=True,
                                )
                        elif self.uinput:
                            self.uinput.key(keycode, pressed)
                self.prev_buttons = mask
            return

        # Apple Siri Remote multi-touch trackpad report (length >= 13, 12-bit signed X/Y)
        if len(data) >= 13 and report_id in (0x02, 0x31, 0xF7):
            # Contact state byte & first finger coordinates (standard Apple MT packet)
            touch_state = data[1]
            if touch_state == 0:
                self.last_touch = None
                return
            raw_x = struct.unpack_from("<h", data, 2)[0]
            raw_y = struct.unpack_from("<h", data, 4)[0]
            if self.last_touch is not None and self.uinput:
                dx = int((raw_x - self.last_touch[0]) * self.sensitivity)
                dy = int((self.last_touch[1] - raw_y) * self.sensitivity)
                if abs(dx) < 200 and abs(dy) < 200:
                    self.uinput.move(dx, dy)
            self.last_touch = (raw_x, raw_y)


def run_loop(args) -> int:
    running = True

    def stop(_sig, _frame):
        nonlocal running
        running = False

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)

    uinput = None
    if not args.inspect:
        try:
            uinput = UInputDevice()
        except PermissionError:
            print("error: cannot open /dev/uinput (install remote/99-apple-siri-remote.rules or add user to input group)", file=sys.stderr)
            return 1

    parser = SiriRemoteParser(uinput, args.voice_cmd, args.sensitivity)
    print(f"siri-remote-daemon started (inspect={args.inspect}, sensitivity={args.sensitivity})", flush=True)

    try:
        while running:
            dev_path = args.device or find_siri_remote()
            if not dev_path:
                time.sleep(2.0)
                continue
            try:
                fd = os.open(dev_path, os.O_RDONLY | os.O_NONBLOCK)
            except OSError as e:
                print(f"waiting on {dev_path}: {e}", file=sys.stderr, flush=True)
                time.sleep(2.0)
                continue

            print(f"connected to Siri Remote at {dev_path}", flush=True)
            try:
                while running:
                    r, _, _ = select.select([fd], [], [], 1.0)
                    if not r:
                        continue
                    try:
                        pkt = os.read(fd, 64)
                    except OSError as e:
                        if e.errno in (errno.EAGAIN, errno.EWOULDBLOCK):
                            continue
                        print(f"remote disconnected ({e})", flush=True)
                        break
                    if not pkt:
                        break
                    if args.inspect:
                        print(f"id=0x{pkt[0]:02x} len={len(pkt):2d} hex={pkt.hex(' ')}", flush=True)
                    else:
                        parser.handle_packet(pkt)
            finally:
                os.close(fd)
                parser.last_touch = None
    finally:
        if uinput:
            uinput.close()
    return 0


def main() -> int:
    p = argparse.ArgumentParser(description="Apple Siri Remote hidraw -> uinput daemon for Omarchy")
    p.add_argument("--device", help="Explicit /dev/hidrawX path (auto-detects 004C:026D by default)")
    p.add_argument("--inspect", action="store_true", help="Print raw HID packets without creating /dev/uinput")
    p.add_argument("--voice-cmd", default=None, help="Command to run when Siri button is pressed (e.g. superwhisper trigger)")
    p.add_argument("--sensitivity", type=float, default=0.15, help="Trackpad cursor sensitivity")
    return run_loop(p.parse_args())


if __name__ == "__main__":
    raise SystemExit(main())
