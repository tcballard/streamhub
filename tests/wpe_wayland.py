#!/usr/bin/env python3
"""Run an installed WPE executable in a private headless Sway session.

Use a temporary Jellyfin stand-in on the fixed built-in loopback endpoint.
Abort if that port is in use. Never contact an existing server or session.
"""
import argparse
import base64
from contextlib import ExitStack
from functools import lru_cache
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import select
import shutil
import socket
import statistics
import struct
import subprocess as sp
import tempfile
import threading
import time

from web_remote import NATIVE_PROGRAMS, insert_search, receiver_session

APP_ID = "org.omarchy.streamhub-jellyfin"
HUB_ID = "org.omarchy.streamhub-wpe"
CUSTOM_ID = "custom-library-2"
CUSTOM_APP = "org.omarchy.streamhub-" + CUSTOM_ID
CUSTOM_NAME = "Local Library"
seen = []
reused = []
notice = []
search_events = []
card_events = []
rail_events = []


MOCK_PLAYER = r"""
import dbus, dbus.service, dbus.mainloop.glib
from gi.repository import GLib
from pathlib import Path
dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
class Player(dbus.service.Object):
    @dbus.service.method('org.mpris.MediaPlayer2.Player', in_signature='', out_signature='')
    def Pause(self):
        with open('pauses', 'ab') as f:
            f.write(b'P')
bus = dbus.SessionBus()
name = dbus.service.BusName('org.mpris.MediaPlayer2.streamhub', bus, do_not_queue=True)
service = Player(name, '/org/mpris/MediaPlayer2')
Path('pauses').touch()
Path('player-ready').touch()
GLib.MainLoop().run()
"""


def media_environment(args, root, env):
    # Optional, trusted package directories supply just the selected test plugins.
    # Keep the browser sandbox, home, cache and plugin registry isolated.
    overrides = {}
    if args.gst_plugins:
        plugins = root/"DATA_HOME"/"gstreamer-1.0"/"plugins"
        plugins.mkdir(mode=0o700, parents=True)
        for name in ("libgstisomp4.so", "libgstlibav.so", "libgstautodetect.so", "libgstaudioparsers.so",
                     "libgstpulseaudio.so"):
            for directory in args.gst_plugins:
                candidate = directory / name
                if candidate.is_file() and not candidate.is_symlink():
                    shutil.copyfile(candidate, plugins/name)
                    (plugins/name).chmod(0o500)
                    break
        overrides.update(GST_PLUGIN_PATH_1_0=str(plugins), GST_PLUGIN_PATH=str(plugins))
    if args.recovery or args.media_probe or args.audio_focus:
        # The browser must not inherit the preflight's cached registry.
        registry = str(root/"inspect-registry.bin")
        inspect = {**env, **overrides, "GST_REGISTRY_1_0": registry, "GST_REGISTRY": registry}
        bundled = args.binary.parent.parent/"lib"/"streamhub"/"gstreamer-1.0"
        if not args.gst_plugins and (bundled/"VERSION").is_file():
            # Only gst-inspect needs a hint. Verify discovery by the app
            # without exporting any GStreamer search path to it.
            inspect["GST_PLUGIN_PATH_1_0"] = str(bundled)
        missing = []
        for element in ("qtdemux", "avdec_h264", "autoaudiosink", "aacparse"):
            result = sp.run(["gst-inspect-1.0", element], cwd=root, env=inspect, timeout=12,
                            stdin=sp.DEVNULL, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
            if result.returncode:
                missing.append(element)
        if missing:
            raise RuntimeError("Unavailable GStreamer elements: " + ", ".join(missing))
    return overrides


class Recovery:
    """A stalled main frame, then a playing video with a stalled subresource."""
    def __init__(self, clip):
        self.connected = threading.Event()
        self.retry = threading.Event()
        self.asset = threading.Event()
        self.done = threading.Event()
        self.played = []
        self.events = []
        self.error = None
        self.code = "0"
        self.details = "no media report"
        self.loads = 0
        self.clip = base64.b64encode(clip)

    def respond(self, handler):
        if handler.path == "/" and not self.retry.is_set():
            self.connected.set()
            self.done.wait(80)
            return
        if handler.path == "/asset":
            self.asset.set()
            self.done.wait(80)
            return
        if handler.path == "/playing":
            self.played.append(time.monotonic())
        elif handler.path in ("/play-ready", "/trusted-click", "/running", "/started", "/paused", "/no-focus",
                              "/detached", "/reattached", "/unmuted", "/tracks-unknown", "/tracks-yes", "/tracks-no",
                              "/media-session", "/media-unavailable", "/session-play", "/session-pause",
                              "/key-Play", "/key-Pause", "/key-Toggle", "/code-Toggle", "/key-Unknown", "/repeated"):
            self.events.append(handler.path[1:])
        elif handler.path.startswith("/check/"):
            # Accept only fixed error classes and bounded numeric diagnostics.
            # Never emit a URI, request header or DOMException message.
            fields = handler.path.split("/")[2:]
            names = ("Ready", "Playing", "MediaError", "Rejected", "AbortError", "NotAllowedError",
                     "NotSupportedError", "SecurityError", "NetworkError", "InvalidStateError",
                     "NotReadableError", "EncodingError", "TypeError")
            if len(fields) == 9 and fields[0] in names and all(n in ("0","1","2","3","4") for n in fields[1:]):
                kind, code, avc, aac, mp4, visible, muted, ready, network = fields
                if kind not in ("Ready", "Playing") and (kind != "MediaError" or not self.error):
                    self.error = kind
                if code != "0":
                    self.code = code
                self.details = (f"code={self.code} mse-avc={avc} mse-aac={aac} file-avc={mp4} "
                                f"visible={visible} muted={muted} ready={ready} network={network}")
        if handler.path != "/":
            handler.send_response(204)
            handler.send_header("Cache-Control", "no-store")
            handler.end_headers()
            return
        self.loads += 1
        handler.send_response(200)
        handler.send_header("Content-Type", "text/html; charset=utf-8")
        handler.send_header("Cache-Control", "no-store")
        handler.end_headers()
        handler.wfile.write(b"""<!doctype html><title>Local playback</title>
<style>body{background:#172234;color:white;font:22px sans-serif;padding:5vw}
button{font:inherit;padding:.5em 1em;background:white;color:#172234}video{position:fixed;inset:0;margin:auto}</style>
<button autofocus>Play</button><video muted loop playsinline width="256" height="144"></video>
<div id="second-view"></div>
<img src="/asset" alt="">
<script>
const v = document.querySelector("video");
const button = document.querySelector("button");
const send = id => fetch("/" + id, {cache:"no-store"});
const bytes = Uint8Array.from(atob('""" + self.clip + b"""'), c => c.charCodeAt(0));
const avc = 'video/mp4; codecs="avc1.42E01E"';
const aac = 'audio/mp4; codecs="mp4a.40.2"';
const mse = type => +(!!window.MediaSource && MediaSource.isTypeSupported(type));
const names = ["AbortError", "NotAllowedError", "NotSupportedError", "SecurityError", "NetworkError",
               "InvalidStateError", "NotReadableError", "EncodingError", "TypeError"];
const report = kind => fetch("/check/" + [kind, v.error ? v.error.code : 0, mse(avc), mse(aac),
    +!!v.canPlayType(avc), +!document.hidden, +v.muted, v.readyState, v.networkState].join("/"), {cache:"no-store"});
let last = 0, position = 0;
v.muted = true;
v.addEventListener("error", () => report("MediaError"));
v.addEventListener("timeupdate", () => {
  if (v.paused || !v.videoWidth || v.currentTime === position || performance.now() - last < 900) return;
  last = performance.now();
  position = v.currentTime;
  fetch("/playing", {cache:"no-store"});
});
const url = URL.createObjectURL(new Blob([bytes], {type:"video/mp4"}));
function play() {
  if (!v.getAttribute("src")) v.src = url;
  v.play().then(() => report("Playing"), e => report(names.includes(e.name) ? e.name : "Rejected"));
}
button.addEventListener("click", e => {
  if (!e.isTrusted) return;
  if (v.paused) play(); else v.pause();
  send("trusted-click");
});
v.addEventListener("play", () => send("started"));
v.addEventListener("playing", () => { button.textContent = "Pause"; send("running"); });
v.addEventListener("pause", () => { button.textContent = "Play"; send("paused"); });
if (navigator.mediaSession) {
  try {
    navigator.mediaSession.setActionHandler("play", () => { play(); send("session-play"); });
    navigator.mediaSession.setActionHandler("pause", () => { v.pause(); send("session-pause"); });
    send("media-session");
  } catch { send("media-unavailable"); }
}
// Observe delivery without implementing the browser's media keys in JS.
addEventListener("keydown", e => {
  if (e.key === "u" && e.isTrusted && !v.paused) {
    v.muted = false;
    send(!v.audioTracks ? "tracks-unknown" : v.audioTracks.length ? "tracks-yes" : "tracks-no");
    send("unmuted");
  }
  // Split a provider view change into two trusted events. The harness
  // checks remote capabilities while the paused video is out of the DOM.
  if (e.isTrusted && !e.repeat && v.paused && v.played.length) {
    if (e.key === "d" && v.isConnected) {
      v.remove();
      send("detached");
    } else if (e.key === "r" && !v.isConnected) {
      document.getElementById("second-view").append(v);
      send("reattached");
    }
  }
  if (e.key === "MediaPlayPause") send("key-Toggle");
  if (e.key === "MediaPlay") send("key-Play");
  if (e.key === "MediaPause") send("key-Pause");
  if (e.code === "MediaPlayPause") send("code-Toggle");
  if (e.key === "Unidentified") send("key-Unknown");
  if (e.repeat) send("repeated");
});
requestAnimationFrame(() => {
  button.focus();
  report("Ready");
  requestAnimationFrame(() => send(document.activeElement === button ? "play-ready" : "no-focus"));
});
</script>""")


class ProgrammeRetry:
    """Fail a selected programme, stall the first Retry, then serve it."""
    def __init__(self):
        self.stage = "fail"
        self.requests = []
        self.stalled = threading.Event()
        self.cancelled = threading.Event()
        self.delay = None

    def respond(self, handler):
        stage = self.stage
        self.requests.append(stage)
        if stage == "fail":
            # End the connection before sending any headers. Keep failing
            # automatic HTTP retries until the real Retry page is visible.
            handler.close_connection = True
            return
        if stage == "stall":
            # The old Retry document can stay visible behind a provisional
            # navigation. Require cancellation of the actual stalled request.
            started = time.monotonic()
            self.stalled.set()
            handler.connection.settimeout(32)
            try:
                if handler.connection.recv(1):
                    return
            except TimeoutError:
                return
            except ConnectionResetError:
                pass
            self.delay = time.monotonic() - started
            self.cancelled.set()
            return
        handler.send_response(200)
        handler.send_header("Content-Type", "text/html; charset=utf-8")
        handler.send_header("Cache-Control", "no-store")
        handler.end_headers()
        handler.wfile.write(b"""<!doctype html><title>Programme</title>
<style>body{background:#46304c;color:white;font:22px sans-serif;padding:5vw}</style>
<h1>Programme ready</h1>""")


class Fixture(BaseHTTPRequestHandler):
    def log_message(self, *unused):
        pass

    def do_GET(self):
        if self.server.recovery:
            return self.server.recovery.respond(self)
        if self.path == "/next" and self.server.programme:
            return self.server.programme.respond(self)
        if self.path == "/iplayer/library":
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.end_headers()
            self.wfile.write(Path(__file__).with_name("wpe_rails.html").read_bytes())
            return
        if self.path in ("/rail-modal", "/rail-manage", "/rail-choice",
                         "/rail-ready", "/rail-detail", "/rail-account", "/rail-restored",
                         "/rail-next", "/rail-blocked", "/rail-owned", "/rail-pending", "/rail-pager",
                         "/rail-unexpected"):
            rail_events.append(self.path.removeprefix("/rail-"))
            self.send_response(204)
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            return
        if self.path in ("/card-ready", "/episode-loaded", "/card-restored", "/card-next", "/card-return",
                         "/card-clipped", "/card-unexpected"):
            card_events.append(self.path)
            self.send_response(204)
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            return
        if self.path in ("/iplayer/search", "/iplayer/episodes/selected"):
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            if self.path.endswith("/selected"):
                self.wfile.write(b"<!doctype html><title>Episode</title><script>onload=()=>fetch('/episode-loaded')</script>")
                return
            # Recreate the results on Back, in a different order. Restoring
            # the offset or the numerical index alone selects the wrong card.
            self.wfile.write(b"""<!doctype html><title>Search</title>
<style>body{padding:80px;background:#172234}
section{display:flex;gap:32px;width:420px;overflow-x:auto;scrollbar-width:none;padding:16px}
a{flex:none;padding:36px;font:28px sans-serif;background:#29394f;color:white}a:focus-visible{outline:5px solid cyan}</style>
<body><script>
onpagehide = () => document.body.replaceChildren();
onpageshow = e => {
  const returning = e.persisted || RETURNING;
  if (returning) fetch('/card-return');
  setTimeout(() => {
    const rail = document.createElement('section');
    document.body.append(rail);
    for (const name of returning ? ['first','added','selected','next'] : ['selected','next']) {
      const a = document.createElement('a');
      a.href = '/iplayer/episodes/' + name;
      a.textContent = name;
      a.onfocus = () => setTimeout(() => {
        if (document.activeElement !== a) return;
        if (!returning) fetch('/card-ready');
        else if (a.matches(':focus-visible')) {
          const rect = a.getBoundingClientRect();
          const bounds = rail.getBoundingClientRect();
          // The delayed search preview is outside the anchor. The focus
          // ring can fit even when the description below it is clipped.
          const preview = document.createElement('div');
          preview.style = 'position:fixed;pointer-events:none;background:#24334c;color:white;padding:10px';
          preview.style.left = rect.left + 'px';
          preview.style.top = rect.bottom + 8 + 'px';
          preview.textContent = 'Programme details';
          document.body.append(preview);
          a.onblur = () => preview.remove();
          if (preview.getBoundingClientRect().bottom > innerHeight || rect.top < 5 ||
              rect.left - 5 < bounds.left || rect.right + 5 > bounds.right) fetch('/card-clipped');
          else fetch(name === 'selected' ? '/card-restored' : name === 'next' ? '/card-next' : '/card-unexpected');
        }
      }, 260);
      rail.append(a);
      if (!returning && name === 'selected') a.focus();
    }
    // The box fits, but its ring extends below the viewport and beyond
    // the scrolling rail after the order changes.
    if (returning) {
      document.body.style.paddingTop = (innerHeight - rail.lastChild.offsetHeight - 24) + 'px';
      document.body.style.paddingBottom = '50vh';
    }
  }, returning ? 180 : 0);
};
</script>""".replace(b"RETURNING", b"true" if "/episode-loaded" in card_events else b"false"))
            return
        if self.path in ("/submitted", "/wrong-text", "/password-input"):
            search_events.append(self.path)
            self.send_response(204)
            self.end_headers()
            return
        if self.path in ("/uncovered", "/uncovered-synthetic", "/hidden"):
            notice.append(self.path)
            self.send_response(204)
            self.end_headers()
            return
        if self.path in ("/seen-home", "/seen-next", "/seen-library", "/seen-episode", "/no-focus"):
            seen.append(self.path)
            self.send_response(204)
            self.end_headers()
            return
        page = {"/": "home", "/next": "next", "/library": "library", "/episode": "episode"}.get(self.path)
        if not page:
            self.send_response(404)
            self.end_headers()
            return
        reused.append("streamhub_fixture=1" in self.headers.get("Cookie", ""))
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Set-Cookie", "streamhub_fixture=1; Max-Age=300; Path=/; SameSite=Lax")
        self.end_headers()
        background = {"library": "#24443a", "episode": "#46304c"}.get(page, "#172234")
        destination = "/episode" if page == "library" else "/next"
        self.wfile.write(f"""<!doctype html><title>Fixture</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>body{{background:{background};color:#fff;font:22px sans-serif;padding:5vw}}
button{{font:inherit;padding:1em}}</style><h1>{page}</h1>
<button autofocus onclick="location.href='{destination}'">Select</button>
<input type="search" placeholder="Search"><input type="password" placeholder="Password">
<script>
const [query, password] = document.querySelectorAll("input");
query.addEventListener("keydown", e => {{
  if (e.key === "Enter") fetch(query.value === "Café 夢 & Mars!" ? "/submitted" : "/wrong-text");
}});
password.addEventListener("input", () => fetch("/password-input"));
// Reproduce a site's TV focus target hidden behind a fixed bottom notice.
addEventListener("keydown", function cover(event) {{
  if (event.key !== "ArrowDown") return;
  removeEventListener("keydown", cover);
  event.preventDefault();
  document.body.style.height = "160vh";
  const target = document.createElement("button"), bar = document.createElement("aside");
  target.style = "position:absolute;left:6vw;bottom:20px;height:76px";
  target.textContent = "Play episode";
  target.onclick = () => location.href = "/next";
  bar.textContent = "Fixed notice";
  bar.style = "position:fixed;inset:auto 0 0;background:#394555;height:20vh;padding:16px";
  document.body.append(target, bar);
  target.focus({{preventScroll: true}});
  setTimeout(() => {{
    const visible = target.getBoundingClientRect().bottom + 4 < bar.getBoundingClientRect().top;
    const result = event.isTrusted && event.key === event.code ? "/uncovered" : "/uncovered-synthetic";
    fetch(document.activeElement === target && visible && bar.isConnected ? result : "/hidden");
  }}, 300);
}});
addEventListener("pageshow", () => requestAnimationFrame(() => {{
  const button = document.querySelector("button");
  button.focus();
  requestAnimationFrame(() => fetch(document.activeElement === button ? "/seen-{page}" : "/no-focus"));
}}));
</script>""".encode())


class V6Server(ThreadingHTTPServer):
    address_family = socket.AF_INET6

    def server_bind(self):
        self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
        super().server_bind()


def until(check, name, timeout=8):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        result = check()
        if result:
            return result
        time.sleep(.05)
    raise RuntimeError("Timed out waiting for " + name)


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(3)
        except sp.TimeoutExpired:
            process.kill()
            process.wait(3)


@lru_cache(maxsize=1)
def test_keymap(run):
    """Compile once per fixture, using its private environment and PATH."""
    try:
        try:
            data = run("xkbcli", "compile-keymap", "--output-format", "1", "--layout", "us")
        except sp.CalledProcessError:
            # Older xkbcommon releases produce v1 without a format switch.
            data = run("xkbcli", "compile-keymap", "--layout", "us")
    except (FileNotFoundError, sp.CalledProcessError) as exc:
        raise RuntimeError("Physical key tests need xkbcli with a US keymap") from exc
    return data + b"\0"


def evdev_key(root, display, run, code, *, hold=False):
    """Send a physical key code on the fixture's private Wayland seat.

    wtype assigns arbitrary physical codes to keysyms. Some sites check
    KeyboardEvent.code as well as key. Play and Toggle also share XF86AudioPlay.
    """
    assert (display.parent in (root/"RUNTIME_DIR", root) and display.is_socket()
            and root.resolve().is_relative_to(Path(tempfile.gettempdir()).resolve()) and not display.is_symlink())
    keymap = test_keymap(run)

    def words(*values):
        return struct.pack("=" + "I"*len(values), *values)

    def request(obj, opcode, payload):
        return words(obj, ((len(payload) + 8) << 16) | opcode) + payload

    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(3)
        client.connect(str(display))
        # wl_display.get_registry, sync. Bind v1 interfaces on the test
        # connection only. IDs 1..6 belong to this client.
        client.sendall(request(1, 1, words(2)) + request(1, 0, words(3)))
        globals_ = {}
        with client.makefile("rb") as messages:
            while True:
                obj, header = struct.unpack("=II", messages.read(8))
                payload = messages.read((header >> 16) - 8)
                if obj == 3:
                    break
                if obj == 2 and header & 0xffff == 0:
                    name, size = struct.unpack("=II", payload[:8])
                    globals_[payload[8:8+size-1]] = name
        for interface, obj in ((b"zwp_virtual_keyboard_manager_v1", 4), (b"wl_seat", 5)):
            encoded = interface + bytes(4 - len(interface) % 4)
            info = words(globals_[interface], len(interface) + 1) + encoded + words(1, obj)
            client.sendall(request(2, 0, info))
        client.sendall(request(4, 0, words(5, 6)))  # create_virtual_keyboard
        with tempfile.TemporaryFile(dir=root) as fd:
            fd.write(keymap)
            fd.seek(0)
            message = request(6, 0, words(1, len(keymap)))  # XKB_V1 keymap + file descriptor
            sent = client.sendmsg([message], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, words(fd.fileno()))])
            assert sent == len(message), "failed to send test keymap"
        client.sendall(request(6, 2, words(0, 0, 0, 0)))
        time.sleep(.24)
        for state in (1, 0):
            client.sendall(request(6, 1, words(int(time.monotonic()*1000) & 0xffffffff, code, state)))
            time.sleep(.9 if state and hold else .08)
        client.sendall(request(6, 3, b""))


# Execute only a trusted checkout of the receiver, in the disposable bus.
# Its real state reader and key selection run against the browser. Never
# create an input device or deliver an event to the host.
CHECK_RECEIVER = """
import runpy, sys
receiver = runpy.run_path(sys.argv[1])
identity = sys.argv[2]
expected, mask = map(int, sys.argv[3:])
owner, session, flags = receiver["snapshot"](identity)
assert (owner, session) == (identity, 0) and isinstance(flags, int) and flags & mask == expected
assert receiver["snapshot"]("org.omarchy.streamhub-iplayer") == ("", 0, 0)
dispatch = receiver["dispatch"]
sent = []
dispatch.__globals__.update(unlocked_app=lambda: identity, tap=lambda fd, keys: sent.append(keys))
for name, key, required in (("Play", 164, 1), ("BrowserBack", 158, 2), ("BrowserForward", 159, 4),
                            ("Refresh", 63, 0), ("Back", 1, 0), ("Captions", 31, 64)):
    sent.clear()
    dispatch(None, name)
    assert sent == ([(key,)] if not required or flags & required else []), (name, flags, sent)
"""


# A known synthetic query on the isolated Sway seat. Send the temporary
# search generation on stdin. No fields or window titles are read from WPE.
CHECK_BROWSER_TEXT = """
import runpy, sys
from urllib.parse import quote
receiver = runpy.run_path(sys.argv[1])
identity = sys.argv[2]
session = int(input())
send = receiver["type_text"]
send.__globals__["unlocked_app"] = lambda: identity
body = "Text 0123456789ab 0 " + quote("Café 夢 & Mars!?", safe="")
assert not send(body.encode(), "0123456789ab", identity, session, True)
"""


def local_sites(cleanup):
    """Own all loopback endpoints before navigating to the built-in Jellyfin URL."""
    addresses = socket.getaddrinfo("localhost", 8096, type=socket.SOCK_STREAM)
    if any(item[4][0] not in ("127.0.0.1", "::1") for item in addresses):
        raise RuntimeError("Unexpected localhost mapping")
    families = {item[0] for item in addresses}
    servers = []
    for family in families:
        cls = V6Server if family == socket.AF_INET6 else ThreadingHTTPServer
        addr = "::1" if family == socket.AF_INET6 else "127.0.0.1"
        server = cleanup.enter_context(cls((addr, 8096), Fixture))
        server.recovery = None
        server.programme = None
        servers.append(server)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        cleanup.callback(server.shutdown)
    if not families:
        raise RuntimeError("No localhost loopback addresses")
    return servers


def media_fixture(root, cleanup, run, servers, *, audio=False):
    sound = ["-f", "lavfi", "-i", "anullsrc=r=48000:cl=stereo", "-c:a", "aac"] if audio else ["-an"]
    movie = root/("with-audio.mp4" if audio else "clip.mp4")
    if not movie.exists():
        # Alternate every two frames. A static poster or an advancing media
        # clock behind a black surface must not count as presented video.
        pattern = "color=c=blue:s=128x72:r=4,drawbox=c=red:t=fill:enable='lt(mod(t,1),0.5)'"
        run("ffmpeg", "-v", "error", "-nostdin", "-filter_threads", "1", "-f", "lavfi",
            "-i", pattern, *sound, "-t", "5", "-c:v", "libx264",
            "-threads", "1", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-movflags", "+faststart", movie.name)
    flow = Recovery(movie.read_bytes())
    cleanup.callback(flow.done.set)
    for server in servers:
        server.recovery = flow
    return flow


def video_colour(ppm):
    # The fixture centres the video even after detaching and reattaching
    # it. Sample a patch well inside the frame, allowing for YUV conversion.
    magic, size, depth, rgb = ppm.split(b"\n", 3)
    width, height = map(int, size.split())
    assert magic == b"P6" and depth == b"255" and len(rgb) == width * height * 3
    assert width >= 32 and height >= 24
    colour = None
    for y in range(height // 2 - 12, height // 2 + 12, 4):
        for x in range(width // 2 - 16, width // 2 + 16, 4):
            offset = (y * width + x) * 3
            r, g, b = rgb[offset:offset + 3]
            if g > 60 or max(r, b) < 190 or min(r, b) > 60:
                return None
            current = "red" if r > b else "blue"
            if colour and colour != current:
                return None
            colour = current
    return colour


def prepare_entries(binary, root, env):
    """Generate both entries using the same CLI a user would run."""
    hub = binary.with_name("streamhub")
    launcher = binary.with_name("streamhub-open")
    for executable in (binary, hub, launcher):
        assert executable.is_file(), "Build streamhub, streamhub-open and streamhub-wpe together"
    # Do not discover a real desktop entry on this host, even on a system
    # with a copy of Jellyfin installed globally.
    bindir = root/"bin"
    bindir.mkdir()
    (bindir/launcher.name).symlink_to(launcher)
    (root/"empty-share").mkdir()
    (root/"no-alsa.conf").touch()
    env.update(PATH=str(bindir)+":/usr/bin:/bin", GDK_BACKEND="wayland",
               XDG_DATA_DIRS=str(root/"empty-share"), GSETTINGS_SCHEMA_DIR="/usr/share/glib-2.0/schemas",
               GSETTINGS_BACKEND="memory", GIO_USE_VFS="local", TMPDIR=str(root),
               ALSA_CONFIG_PATH=str(root/"no-alsa.conf"), PULSE_SERVER="unix:"+str(root/"no-audio"))
    data = Path(env["XDG_DATA_HOME"])

    def manage(action, value):
        result = sp.run([hub, "apps", action, value], cwd=root, env={**env, "QT_QPA_PLATFORM": "offscreen"},
                        stdin=sp.DEVNULL, capture_output=True, timeout=12)
        assert result.returncode == 0, "apps " + action + " failed"
        assert b"localhost" not in result.stdout + result.stderr, "reported a private endpoint"

    source = root/"service.json"
    source.write_text(json.dumps(dict(name=CUSTOM_NAME, id=CUSTOM_ID, url="http://localhost:8096/library")))
    source.chmod(0o600)
    manage("import", source)
    source.unlink()
    manage("enable", "jellyfin")
    for ident, slug in ((APP_ID, "jellyfin"), (CUSTOM_APP, CUSTOM_ID)):
        path = data/"applications"/(ident + ".desktop")
        assert path.is_file() and not path.is_symlink()
        sp.run(["desktop-file-validate", path], cwd=root, env=env, timeout=5,
               stdout=sp.DEVNULL, stderr=sp.DEVNULL, check=True)
        lines = path.read_text().splitlines()
        assert "Exec=streamhub-open --provider " + slug in lines and "TryExec=streamhub-open" in lines
        assert "StartupWMClass=" + ident in lines and "Icon=" + ident + "-managed" in lines
        assert (data/"icons/hicolor/scalable/apps"/(ident + "-managed.svg")).is_file()
        assert not any("localhost" in line or "://" in line for line in lines)
    settings = Path(env["XDG_CONFIG_HOME"])/"stream/services.json"
    assert settings.is_file() and settings.stat().st_mode & 0o777 == 0o600

    def disable():
        manage("disable", CUSTOM_ID)
        entry = data/"applications"/(CUSTOM_APP + ".desktop")
        assert not entry.exists() or "Hidden=true" in entry.read_text().splitlines()
        result = sp.run([launcher, "--provider", CUSTOM_ID], cwd=root, env=env,
                        stdin=sp.DEVNULL, timeout=6, capture_output=True)
        assert result.returncode == 2, "a stale shortcut still opened a disabled service"
        assert b"localhost" not in result.stdout + result.stderr

    return disable


def main(args, root, cleanup):
    # Do not copy inherited environment, credentials, sockets or profile paths.
    env = {"PATH": "/usr/bin", "HOME": str(root), "LC_ALL": "C.UTF-8",
           "LIBGL_ALWAYS_SOFTWARE": "1", "LP_NUM_THREADS": "2", "NO_AT_BRIDGE": "1",
           "WLR_BACKENDS": "headless", "WLR_HEADLESS_OUTPUTS": "1", "WLR_RENDERER": "pixman",
           "WLR_LIBINPUT_NO_DEVICES": "1", "STREAMHUB_FORM_FACTOR": args.form}
    if args.render_node:
        env.pop("LIBGL_ALWAYS_SOFTWARE")
        env.update(WLR_RENDERER="gles2", WLR_RENDER_DRM_DEVICE=str(args.render_node))
    for key in ("RUNTIME_DIR", "CONFIG_HOME", "DATA_HOME", "CACHE_HOME", "STATE_HOME"):
        path = root/key
        path.mkdir(mode=0o700)
        env["XDG_" + key] = str(path)
    runtime = root/"RUNTIME_DIR"
    env["DBUS_SYSTEM_BUS_ADDRESS"] = "unix:path=" + str(runtime/"no-system")
    media = media_environment(args, root, env)

    def spawn(*cmd, **options):
        child_env = {**env, **media} if cmd[0] == args.binary else env
        process = sp.Popen(cmd, cwd=root, env=child_env, stdout=sp.DEVNULL, stderr=sp.DEVNULL, **options)
        cleanup.callback(stop, process)
        return process

    def run(*cmd):
        return sp.check_output(cmd, cwd=root, env=env, timeout=6, stderr=sp.DEVNULL)

    def windows():
        def walk(node):
            if node.get("app_id"):
                yield node
            for child in node["nodes"] + node["floating_nodes"]:
                yield from walk(child)
        return list(walk(json.loads(run("swaymsg", "-rt", "get_tree"))))

    def focused(app):
        items = windows()
        if len(items) == 1 and items[0]["app_id"] == app and items[0]["focused"]:
            return items[0]

    def launch():
        return spawn(args.binary, "--provider", "jellyfin")

    def painted(background, divisor=6):
        magic, _, depth, rgb = run("grim", "-t", "ppm", "-").split(b"\n", 3)
        assert magic == b"P6" and depth == b"255"
        return rgb.count(bytes(background)) > len(rgb) // divisor and rgb.count(b"\xff\xff\xff") > 100

    def wait_page(page, count):
        until(lambda: seen.count("/seen-" + page) >= count or "/no-focus" in seen, page + " page", 15)
        if "/no-focus" in seen:
            raise RuntimeError("Fixture did not obtain DOM focus")

    def key(name):
        # This seat has no physical keyboard. Let its virtual keyboard
        # announce itself and finish its keymap handshake before the key.
        run("wtype", "-s", "240", "-P", name, "-s", "60", "-p", name, "-s", "80")

    servers = local_sites(cleanup)

    env["DBUS_SESSION_BUS_ADDRESS"] = "unix:path=" + str(runtime/"bus")
    spawn("dbus-daemon", "--session", "--nofork", "--address=" + env["DBUS_SESSION_BUS_ADDRESS"])
    until(lambda: (runtime/"bus").is_socket(), "private session bus")
    size = {"phone": "390x844", "tablet": "800x1024", "laptop": "1366x768"}.get(args.form, "1280x720")
    config = root/"sway.conf"
    config.write_text(f"output * mode {size}\nseat * hide_cursor 200\ndefault_border none\n"
                      "xwayland disable\nfocus_on_window_activation focus\n")
    spawn("sway", "-c", config)
    display = until(lambda: next((p for p in runtime.glob("wayland-*") if p.is_socket()), None), "private display")
    sock = until(lambda: next((p for p in runtime.glob("sway-ipc.*") if p.is_socket()), None), "private compositor")
    env.update(WAYLAND_DISPLAY=display.name, SWAYSOCK=str(sock))
    until(lambda: b"HEADLESS-" in run("swaymsg", "-rt", "get_outputs"), "headless output")

    def deliver(code):
        evdev_key(root, display, run, code)

    def navigate(pid, button):
        with receiver_session(args.receiver, root, env, pid) as wire:
            wire.navigate(button, deliver=deliver)

    def controls(expected, identity=APP_ID, mask=63, *, search=False):
        if args.form != "tv":
            return
        name = "org.omarchy.StreamHub.Web"
        obj = "/org/omarchy/StreamHub/Web"
        def matches():
            try:
                data = json.loads(run("busctl", "--user", "--json=short", "--auto-start=no",
                                      "call", name, obj, "org.freedesktop.DBus.Properties",
                                      "GetAll", "s", name))["data"][0]
            except sp.CalledProcessError:
                return False
            assert set(data) == {"AppId", "BrowserControls", "SearchSession"}
            assert data["SearchSession"]["type"] == "u"
            if (data["AppId"]["data"] == identity and data["BrowserControls"]["data"] & mask == expected
                    and bool(data["SearchSession"]["data"]) == search):
                return data
        state = until(matches, f"browser remote state {expected} search {search}", 5)
        if args.receiver and not search:
            assert focused(identity)
            if args.receiver.name in NATIVE_PROGRAMS:
                with receiver_session(args.receiver, root, env, focused(identity)["pid"]) as wire:
                    wire.browser(expected, mask)
            else:
                run("python3", "-IB", "-c", CHECK_RECEIVER, str(args.receiver), identity, str(expected), str(mask))
            print("PASS receiver snapshot and key selection", identity, expected, flush=True)
        return state["SearchSession"]["data"]

    def check_search(identity=APP_ID):
        def reject(session, *, search=False):
            assert focused(identity) and args.receiver
            if args.receiver.name in NATIVE_PROGRAMS:
                with receiver_session(args.receiver, root, env, focused(identity)["pid"]) as wire:
                    wire.expect(rb"State Browser None [0-9]+")
                    mode = b" masked" if search else b""
                    current = wire.expect(rb"Keyboard ([a-f0-9]{12})" + mode)[1]
                    assert current != old_grant
                    wire.send(b"Text " + old_grant + b" 0 stale")
                    wire.expect(b"Rejected")
                return
            sp.run(["python3", "-IB", "-c", CHECK_BROWSER_TEXT, str(args.receiver), identity],
                   cwd=root, env=env, input=str(session).encode(), timeout=5, check=True)

        key("Tab")
        session = controls(0, identity, search=True)
        if args.receiver:
            old_grant = insert_search(args.receiver, root, env, focused(identity)["pid"], "Café 夢 & Mars!?")
            key("BackSpace")
            key("Return")
            until(lambda: search_events, "Unicode search submission")
            assert search_events == ["/submitted"], search_events
        key("Tab")
        controls(0, identity)
        if args.receiver:
            reject(session)
        run("wtype", "-s", "240", "-M", "shift", "-k", "Tab", "-m", "shift", "-s", "100")
        assert controls(0, identity, search=True) != session
        if args.receiver:
            reject(session, search=True)
            assert search_events == ["/submitted"]
            print("PASS receiver Unicode, spaces, punctuation, delete, submit and stale edit rejection", flush=True)
        print("PASS web search focus, password exclusion and new grant", flush=True)

    def await_media(flow):
        assert flow.asset.wait(8), "the held subresource was never requested"
        until(lambda: "play-ready" in flow.events or "no-focus" in flow.events, "focused Play button", 15)
        assert "no-focus" not in flow.events, "Play button did not obtain DOM focus"
        until(lambda: painted((23, 34, 52)), "visible Play button")
        controls(0, mask=33)
        key("Return")
        until(lambda: "trusted-click" in flow.events, "trusted Play click")
        until(lambda: flow.played or flow.error, "advancing local video time after commit", 15)
        if flow.error:
            time.sleep(.35)  # allow both video error and play rejection to arrive
            raise RuntimeError(f"Local playback failed: {flow.error} {flow.details}")
        if args.render_node:
            from host_metrics import descendant_sample, render_stats
            clients = 0
            for child, _ in descendant_sample(app.pid):
                try:
                    clients += len(render_stats(child, args.render_node))
                except (OSError, RuntimeError):
                    continue
            assert clients, "no browser process opened the requested render node"
            print("Browser render node", args.render_node, "client count", clients, flush=True)

    def moving_video(stage, *, capture=False):
        colours = set()
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            frame = run("grim", "-t", "ppm", "-")
            colour = video_colour(frame)
            if colour and colour not in colours:
                colours.add(colour)
                if capture and args.out:
                    # Save the exact sample that passed, not a later frame.
                    args.out.mkdir(parents=True, exist_ok=True, mode=0o700)
                    (args.out / f"wpe-{args.form}-{colour}.ppm").write_bytes(frame)
                if len(colours) == 2:
                    print(f"PASS presented red and blue frames after {stage}", flush=True)
                    return
            time.sleep(.15)
        raise RuntimeError(f"Missing video frames after {stage}: saw {sorted(colours)}")

    def check_media_keys(flow):
        def transitions():
            return [event for event in flow.events if event in ("started", "paused")]

        expected = ["started"]

        def action(name, event):
            # In particular, a lost second Play or Pause must not be mistaken
            # for idempotent handling of a key that reached the page.
            signal = {"XF86AudioPlay": "key-Play", "XF86AudioPause": "key-Pause",
                      "KEY_PLAYPAUSE": "code-Toggle", "Return": "trusted-click"}[name]
            before = flow.events.count(signal)
            if name == "KEY_PLAYPAUSE":
                # Hold across the seat's normal repeat delay, then use a
                # short press to resume. Both must transition exactly once.
                evdev_key(root, display, run, 164, hold=event == "paused")
            else:
                key(name)
            until(lambda: flow.events.count(signal) > before, name + " delivery", 3)
            if event:
                expected.append(event)
                until(lambda: len(transitions()) >= len(expected) or flow.error, name + " " + event, 3)
            time.sleep(.2)
            assert transitions() == expected and not flow.error, f"unexpected transitions after {name}"
            controls(33 if expected[-1] == "paused" else 1, mask=33)

        try:
            until(lambda: transitions() and "running" in flow.events, "initial playing event")
            controls(1, mask=33)
            moving_video("Play", capture=True)
            for toggle in ([False, True] if args.form == "tv" else [False]):
                pause, play = ("XF86AudioPause", "XF86AudioPlay") if args.form == "tv" else ("Return", "Return")
                if toggle:
                    pause = play = "KEY_PLAYPAUSE"
                action(pause, "paused")
                frozen = len(flow.played)
                if args.form == "tv" and not toggle:
                    action(pause, None)  # explicit Pause is idempotent
                if args.media_probe and toggle:
                    if args.out:
                        run("grim", str(args.out/f"wpe-{args.form}-before-detach.png"))
                    key("d")
                    until(lambda: "detached" in flow.events, "paused video removal")
                    controls(0, mask=33)
                    key("r")
                    until(lambda: "reattached" in flow.events, "paused video in second view")
                    controls(33, mask=33)
                    assert transitions() == expected and not flow.error, "view change altered playback"
                    if args.out:
                        run("grim", str(args.out/f"wpe-{args.form}-reattached.png"))
                    print("PASS paused player removed and reattached, remote state 33 -> 0 -> 33", flush=True)
                held = until(lambda: video_colour(run("grim", "-t", "ppm", "-")), "paused frame", 3)
                for _ in range(4):
                    time.sleep(.35)
                    assert video_colour(run("grim", "-t", "ppm", "-")) == held, "paused video changed or vanished"
                assert len(flow.played) == frozen, "media time advanced after pause"
                action(play, "started")
                if args.form == "tv" and not toggle:
                    action(play, None)  # explicit Play is idempotent
                until(lambda: len(flow.played) > frozen, "advancing media clock after " + play)
                moving_video(play + " resume")
                assert transitions() == expected and not flow.error
                print(f"PASS pause={pause} resume={play} with observed clock and frame stop/start", flush=True)
            if args.form == "tv":
                assert flow.events.count("trusted-click") == 1, "media keys activated the focused button"
        except (RuntimeError, AssertionError):
            if args.out:
                args.out.mkdir(parents=True, exist_ok=True, mode=0o700)
                run("grim", str(args.out/f"wpe-{args.form}-media-failure.png"))
            raise
        finally:
            observed = [e for e in flow.events if e not in ("running", "play-ready")]
            print("browser-events=" + ",".join(observed[:48]), flush=True)
        return flow.played[-1]

    def retry_visible():
        if not focused(APP_ID):
            return False
        # Check the actual dark error page and white button, not a title.
        magic, _, depth, rgb = run("grim", "-t", "ppm", "-").split(b"\n", 3)
        assert magic == b"P6" and depth == b"255"
        return all(abs(a-b) <= 3 for a,b in zip(rgb[:3], (23,25,29))) and rgb.count(b"\xf5\xf5\xf5") > 300

    def close_browser(app, *, history=False):
        from host_metrics import descendant_sample, survivors_of
        # Sample before closing; exited parents no longer own their workers.
        tree = descendant_sample(app.pid)
        assert len(tree) > 1, "could not sample the browser and its workers"
        if history:  # Menu would navigate through the previous documents
            run("wtype", "-s", "240", "-M", "ctrl", "-k", "q", "-m", "ctrl")
        else:
            key("Menu")
        assert app.wait(5) == 0
        until(lambda: not windows() and not survivors_of(tree), "browser window and worker cleanup", 10)
        print(f"PASS browser exit, all {len(tree)} sampled processes gone", flush=True)

    # Keep the seat's keyboard capability stable across all key events.
    spawn("wtype", "-s", "120000" if args.recovery else "60000")
    time.sleep(.25)
    if args.retry_after_commit:
        flow = ProgrammeRetry()
        for server in servers:
            server.programme = flow
        app = launch()
        wait_page("home", 1)
        until(lambda: focused(APP_ID) and painted((23, 34, 52)), "committed landing page")
        controls(0)
        key("Return")
        until(lambda: flow.requests and retry_visible(), "failed programme Retry")
        if args.out:
            args.out.mkdir(parents=True, exist_ok=True, mode=0o700)
            run("grim", str(args.out/f"wpe-failed-programme-{args.form}.png"))
        flow.stage = "stall"
        key("Return")
        assert flow.stalled.wait(5), "manual Retry did not request the programme"
        time.sleep(.3)
        key("Return")
        assert not flow.cancelled.wait(.5), "repeated Select abandoned the pending request"
        assert flow.cancelled.wait(28), "stalled programme Retry was never cancelled"
        assert 18 < flow.delay < 28, f"unexpected Retry deadline {flow.delay:.1f}s"
        until(retry_visible, "Retry after the programme deadline")
        flow.stage = "ready"
        key("Return")
        until(lambda: "ready" in flow.requests or len(seen) > 1, "second manual Retry")
        assert flow.requests.count("stall") == 1, "repeated Select opened an extra request"
        assert flow.requests[-2:] == ["stall", "ready"] and seen == ["/seen-home"], "Retry lost the programme"
        until(lambda: painted((70, 48, 76)), "recovered programme painted")
        assert focused(APP_ID)["pid"] == app.pid
        if args.out:
            run("grim", str(args.out/f"wpe-recovered-programme-{args.form}.png"))
        close_browser(app, history=True)
        print(f"PASS post-commit Retry deadline {flow.delay:.1f}s, selected programme restored", flush=True)
        return
    if args.hub_entry:
        from host_metrics import descendant_sample, survivors_of
        disable = prepare_entries(args.binary, root, env)
        hub = args.binary.with_name("streamhub")
        if args.hub_embedded:
            # Simulate an existing Hub-only custom service in this disposable
            # profile. The same address will use the embedded browser.
            (Path(env["XDG_DATA_HOME"])/"applications"/(CUSTOM_APP + ".desktop")).unlink()
            env["QT_QPA_PLATFORM"] = "wayland"
            process = spawn(hub, "--tv")
        elif args.hub_activation:
            # The native player has no embedded WebEngine, like the small ARM
            # build. Exercise the real single-owner protocol on a private bus.
            env["QT_QPA_PLATFORM"] = "wayland"
            process = spawn(hub.with_name("streamhub-youtube"), "--tv")
            until(lambda: focused("org.omarchy.streamhub-youtube"), "focused native app", 12)
            assert spawn("streamhub-open", "--hub").wait(7) == 0
        else:
            # Screenshot mode suppresses public feeds and TLS warmup.
            private = dict(env, QT_QPA_PLATFORM="wayland", QT_QUICK_BACKEND="software",
                           OMARCHY_LOOK_SCREENSHOT=str(root/"exit.png"), OMARCHY_LOOK_DELAY_MS="75000")
            process = sp.Popen([hub, "--tv"], env=private, cwd=root, stdin=sp.DEVNULL,
                               stdout=sp.DEVNULL, stderr=sp.DEVNULL)
            cleanup.callback(stop, process)
        assert until(lambda: focused("streamhub"), "focused StreamHub", 12)["pid"] == process.pid

        def manager():
            run("wtype", "-s", "300", "-M", "ctrl", "-k", "comma", "-m", "ctrl", "-s", "320")

        def down(n):
            run("wtype", "-s", "160", *(["-k", "Down", "-s", "80"] * n), "-s", "240")

        def capture(label):
            if args.out:
                args.out.mkdir(parents=True, exist_ok=True, mode=0o700)
                run("grim", str(args.out/("hub-" + label + ".png")))

        if args.hub_embedded:
            def workers(tree):
                return [pid for pid, _ in tree
                        if (Path("/proc")/str(pid)/"exe").resolve().name == "QtWebEngineProcess"]

            manager()
            down(12)
            assert not workers(descendant_sample(process.pid)), "browser started before first embedded page"
            for attempt in (1, 2):
                key("Return")
                wait_page("library", attempt)
                until(lambda: painted((36, 68, 58)), "embedded library rendered")
                assert focused("streamhub")["pid"] == process.pid
                tree = descendant_sample(process.pid)
                assert workers(tree)
                capture("embedded-" + str(attempt))
                key("Escape")
                until(lambda: not painted((36, 68, 58)), "left embedded browser")
                if attempt == 1:
                    manager()
            assert list(Path(env["XDG_DATA_HOME"]).glob("*/QtWebEngine/streamhub/**/Cookies"))
            key("q")
            assert process.wait(8) == 0
            until(lambda: not windows() and not survivors_of(tree), "Hub and embedded workers exit")
            print("PASS lazy embedded browser, persistent profile, two page opens and cleanup")
            return

        manager()
        down(7)
        key("Right")
        capture("before")
        entry = Path(env["XDG_DATA_HOME"])/"applications/org.omarchy.streamhub-twitch.desktop"
        assert not entry.exists()
        key("Return")
        until(entry.exists, "TV action added a real Twitch launcher")
        assert "Exec=streamhub-open --provider twitch" in entry.read_text().splitlines()
        capture("after")
        key("Return")
        until(lambda: entry.is_file() and "Hidden=true" in entry.read_text().splitlines(),
              "TV action hid the launcher until it is explicitly added again")
        down(5)
        capture("custom")
        key("Return")
        wait_page("library", 1)
        until(lambda: painted((36, 68, 58)), "Hub launched the provider page")

        def web_window():
            return next((w for w in windows() if w["app_id"] == CUSTOM_APP and w["focused"]), None)

        owner = until(web_window, "Hub used the dedicated identity")["pid"]
        assert Path(f"/proc/{owner}/exe").samefile(args.binary)
        assert len(windows()) == 2
        key("Return")
        wait_page("episode", 1)
        capture("episode")
        run("swaymsg", "workspace number 2")
        until(lambda: not web_window(), "defocused browser")
        assert spawn("gtk-launch", CUSTOM_APP).wait(8) == 0
        assert until(web_window, "restored through the desktop icon")["pid"] == owner
        until(lambda: painted((70, 48, 76)), "same episode after reactivation")
        assert seen == ["/seen-library", "/seen-episode"]
        # Keep both surfaces together so Back can uncover the Hub without
        # a manual workspace change after WebKit exits.
        if args.hub_activation:
            assert spawn("streamhub-open", "--hub").wait(7) == 0
        else:
            run("swaymsg", '[app_id="^streamhub$"] focus')
        until(lambda: any(w["app_id"] == "streamhub" and w["focused"] and w["pid"] == process.pid for w in windows()),
              "backgrounded the web player")
        manager()
        key("Return")
        assert until(web_window, "same window through the manager")["pid"] == owner
        # Sway may tile the two windows when focusing the underlying Hub.
        until(lambda: painted((70, 48, 76), divisor=12), "same episode after manager reactivation")
        assert seen == ["/seen-library", "/seen-episode"]
        capture("resumed")
        tree = descendant_sample(owner)
        assert tree
        key("Escape")
        wait_page("library", 2)
        key("Escape")
        until(lambda: focused("streamhub") and not survivors_of(tree), "browser cleanup and Hub focus", 12)
        manager()
        capture("returned")
        # The same row must remain selected, including after the provider
        # process has gone away. Exercise its action without navigating.
        custom = entry.with_name(CUSTOM_APP + ".desktop")
        key("Right")
        key("Return")
        until(lambda: not custom.exists(), "restored selection hid the custom launcher")
        key("Return")
        until(custom.exists, "restored the custom launcher")
        key("Escape")
        key("q")
        assert process.wait(8) == 0 and not windows()
        disable()
        print("PASS Hub published and hid a launcher, opened its custom app, restored the episode"
              " through the icon and received focus after browser exit")
        return
    if args.custom_entry:
        from host_metrics import descendant_sample, survivors_of
        disable = prepare_entries(args.binary, root, env)
        if args.out:
            args.out.mkdir(parents=True, exist_ok=True, mode=0o700)

        def paint(label, rgb):
            until(lambda: painted(rgb), "painted " + label)
            observed = time.monotonic()
            if args.out:
                run("grim", str(args.out/("wpe-" + args.form + "-" + label + ".png")))
            return observed

        def desktop(ident):
            def ready():
                window = focused(ident)
                title = CUSTOM_NAME if ident == CUSTOM_APP else "Jellyfin"
                fullscreen = args.form in ("tv", "tablet", "phone")
                if window and window["name"] == title and bool(window["fullscreen_mode"]) == fullscreen:
                    return window
            assert spawn("gtk-launch", ident).wait(8) == 0
            window = until(ready, "desktop entry identity, focus and sizing for " + ident, 15)
            assert Path(f"/proc/{window['pid']}/exe").samefile(args.binary)
            return window["pid"]

        def close_fixture():
            # gtk-launch exits before its child. On assertion failure close
            # only our own remaining client on this private headless display.
            try:
                for window in windows():
                    if (window["app_id"] in (APP_ID, CUSTOM_APP)
                            and Path(f"/proc/{window['pid']}/exe").samefile(args.binary)):
                        run("swaymsg", "-q", f"[con_id={window['id']}] kill")
            except (OSError, sp.SubprocessError):
                pass
        cleanup.callback(close_fixture)

        start = time.monotonic()
        owner = desktop(CUSTOM_APP)
        wait_page("library", 1)
        startup = round(1000 * (paint("custom", (36, 68, 58)) - start))
        controls(0, CUSTOM_APP)
        native = args.receiver and args.receiver.name in NATIVE_PROGRAMS
        if args.form == "tv" and (native or not args.receiver):
            check_search(CUSTOM_APP)
            run("wtype", "-s", "240", "-M", "shift", "-k", "Tab", "-m", "shift", "-s", "100")
            controls(0, CUSTOM_APP)
        if native:
            navigate(owner, b"Select")
        else:
            key("Return")
        wait_page("episode", 1)
        controls(2, CUSTOM_APP)
        paint("custom-selection", (70, 48, 76))
        run("swaymsg", "-q", "workspace number 2")
        until(lambda: not focused(CUSTOM_APP), "custom defocus")
        assert desktop(CUSTOM_APP) == owner, "lost the existing custom session"
        paint("custom-raised", (70, 48, 76))
        times = []
        for _ in range(args.custom_reopens):
            run("swaymsg", "-q", "workspace number 2")
            until(lambda: not focused(CUSTOM_APP), "custom defocus")
            assert not painted((70, 48, 76))
            start = time.monotonic_ns()
            child = spawn(args.binary.with_name("streamhub-open"), "--provider", CUSTOM_ID)
            fd = os.pidfd_open(child.pid)
            try:
                assert select.select([fd], [], [], 6)[0], "custom launcher did not exit"
                finished = (time.monotonic_ns() - start) / 1e6
            finally:
                os.close(fd)
            assert child.wait(1) == 0
            while not (current := focused(CUSTOM_APP)):
                assert time.monotonic_ns() - start < 4_000_000_000, "missing custom focus"
                time.sleep(.002)
            assert current["pid"] == owner
            while not painted((70, 48, 76)):
                assert time.monotonic_ns() - start < 4_000_000_000, "missing episode"
            times.append(dict(exit_ms=round(finished, 2), captured_ms=round((time.monotonic_ns() - start)/1e6, 2)))
        if times:
            if args.out:
                (args.out/"custom-reopens.json").write_text(json.dumps(times, indent=2) + "\n")
            print("PASS custom shortcut", len(times), "reopens, medians",
                  {k: round(statistics.median(row[k] for row in times), 2) for k in times[0]}, flush=True)
        assert seen == ["/seen-library", "/seen-episode"]
        if native:
            navigate(owner, b"Back")
        else:
            key("XF86Back")
        wait_page("library", 2)
        controls(4, CUSTOM_APP)
        paint("custom-back", (36, 68, 58))

        for ident, page, count, label, rgb in (
            (APP_ID, "home", 1, "builtin", (23, 34, 52)),
            (CUSTOM_APP, "library", 3, "custom-return", (36, 68, 58)),
            (APP_ID, "home", 2, "builtin-return", (23, 34, 52)),
        ):
            tree = descendant_sample(owner)
            assert tree
            owner = desktop(ident)
            wait_page(page, count)
            paint(label, rgb)
            controls(0, ident)
            assert reused[-1], "the shared fixture session did not survive the switch"
            until(lambda: not survivors_of(tree), "previous browser and workers exit", 10)
        disable()
        assert focused(APP_ID)["pid"] == owner and seen[-1] == "/seen-home"
        controls(0)
        tree = descendant_sample(owner)
        assert tree
        key("Menu")
        until(lambda: not windows() and not survivors_of(tree), "final browser and workers exit", 10)
        print(f"PASS {args.form} custom entry painted in {startup} ms, navigation, reactivation,"
              " three desktop switches, stale shortcut rejection and exit", flush=True)
        return
    if args.audio_focus:
        # A mock native owner records Pause without a public media dependency.
        (root/"no-alsa.conf").touch()
        env.update(ALSA_CONFIG_PATH=str(root/"no-alsa.conf"), PULSE_SERVER="unix:"+str(runtime/"no-audio"))
        spawn("python3", "-IB", "-c", MOCK_PLAYER)
        until(lambda: (root/"player-ready").is_file(), "test MPRIS owner")
        def pauses():
            return (root/"pauses").stat().st_size
        for audio in (False, True):
            flow = media_fixture(root, cleanup, run, servers, audio=audio)
            flow.retry.set()
            app = launch()
            until(lambda: flow.error or focused(APP_ID), "playback focus", 15)
            await_media(flow)
            controls(1, mask=33)
            assert pauses() == 0, "muted preview interrupted the native player"
            key("u")
            until(lambda: "unmuted" in flow.events, "unmute event")
            count = len(flow.played)
            time.sleep(2)
            assert len(flow.played) > count
            track = [e for e in flow.events if e.startswith("tracks-")]
            print("audio fixture", audio, "track API", track, "native Pause requests", pauses(), flush=True)
            assert pauses() == int(audio), "audio focus requires exactly one active unmuted soundtrack"
            key("Menu")
            assert app.wait(6) == 0
            flow.done.set()
        print("PASS video-only, muted audio and unmuted audio focus")
        return
    if args.media_probe:
        flow = media_fixture(root, cleanup, run, servers)
        flow.retry.set()
        app = launch()
        until(lambda: flow.error or focused(APP_ID), "provider focus", 15)
        await_media(flow)
        print("PASS trusted Play click and advancing local video", flow.details, flush=True)
        check_media_keys(flow)
        close_browser(app)
        return
    start = time.monotonic()
    app = launch()
    wait_page("home", 1)
    first = until(lambda: focused(APP_ID), "provider focus", 15)
    # DOM completion can precede the first compositor swap. Wait for the
    # actual fixture background and text before taking evidence or timing it.
    until(lambda: painted((23, 34, 52)), "painted local page")
    startup = round(1000 * (time.monotonic() - start))
    assert first["pid"] == app.pid and first["name"] == "Jellyfin"
    assert bool(first["fullscreen_mode"]) == (args.form in ("tv", "tablet", "phone"))
    if args.out:
        args.out.mkdir(parents=True, exist_ok=True, mode=0o700)
        run("grim", str(args.out/("wpe-" + args.form + ".png")))
    controls(0)
    if args.form == "tv":
        check_search()
        native = args.receiver and args.receiver.name in NATIVE_PROGRAMS
        if native:
            navigate(app.pid, b"Down")
        else:
            key("Down")
        until(lambda: notice, "fixed banner focus probe")
        until(lambda: painted((57, 69, 85), 20), "fixed notice painted")
        if args.out:
            run("grim", str(args.out/"wpe-focus-tv.png"))
        assert notice in (["/uncovered"], ["/uncovered-synthetic"]), "focused control hidden behind fixed notice"
        if native:
            assert notice == ["/uncovered"], "remote key lost its physical code in the browser"
            print("PASS trusted ArrowDown with matching key and code", flush=True)
        print("PASS focused button visible above intact notice", flush=True)
    key("Return")
    wait_page("next", 1)
    controls(2)
    run("swaymsg", "workspace number 2")
    until(lambda: not focused(APP_ID), "defocus")
    assert launch().wait(5) == 0
    raised = until(lambda: focused(APP_ID), "same provider reactivation")
    assert raised["pid"] == app.pid and seen == ["/seen-home", "/seen-next"]
    key("F5")
    wait_page("next", 2)
    key("XF86Back")
    wait_page("home", 2)
    controls(4)
    key("Menu")
    assert app.wait(5) == 0
    until(lambda: not windows(), "provider exit")

    helper = spawn(args.binary, "--url-stdin", "--fullscreen", stdin=sp.PIPE)
    helper.stdin.write(b"http://localhost:8096/\n")
    helper.stdin.close()
    wait_page("home", 3)
    until(lambda: focused(HUB_ID), "Hub helper")
    controls(0, HUB_ID)
    assert reused[-1], "standalone cookie did not survive in the shared Hub profile"
    app = launch()
    assert helper.wait(5) == 0
    wait_page("home", 4)
    until(lambda: focused(APP_ID), "provider after handoff")
    controls(0)
    key("Escape")
    assert app.wait(5) == 0
    until(lambda: not windows(), "clean exit")
    if args.form == "tv":
        assert b"org.omarchy.StreamHub.Web" not in run("busctl", "--user", "--no-pager", "list")
        print("PASS TV remote history, provider identity and service cleanup", flush=True)
        cards = spawn(args.binary, "--url-stdin", "--fullscreen", stdin=sp.PIPE)
        cards.stdin.write(b"http://localhost:8096/iplayer/search\n")
        cards.stdin.close()
        until(lambda: focused(HUB_ID) and "/card-ready" in card_events, "programme card")
        navigate(cards.pid, b"Select") if native else key("Return")
        until(lambda: "/episode-loaded" in card_events, "episode")
        navigate(cards.pid, b"Back") if native else key("Escape")
        until(lambda: "/card-return" in card_events, "return to search")
        until(lambda: any(event in card_events for event in ("/card-restored", "/card-clipped", "/card-unexpected")),
              "visible focus on same programme", 5)
        if args.out:
            run("grim", str(args.out/"wpe-history-tv.png"))
        assert "/card-clipped" not in card_events, "programme focus or preview clipped on Back"
        assert "/card-restored" in card_events, "Back focused the wrong programme"
        navigate(cards.pid, b"Right") if native else key("Right")
        until(lambda: any(event in card_events for event in ("/card-next", "/card-clipped", "/card-unexpected")),
              "right from restored programme")
        assert "/card-clipped" not in card_events, "next programme focus ring clipped at rail edge"
        assert "/card-next" in card_events, "Right focused the wrong programme"
        assert card_events == ["/card-ready", "/episode-loaded", "/card-return", "/card-restored", "/card-next"]
        key("Menu")
        assert cards.wait(5) == 0
        until(lambda: not windows(), "card test exit")
        print("PASS visible programme focus on Back through delayed reordering, then Right", flush=True)
        def check_rails(guard, actions):
            rail_events.clear()
            rails = spawn(args.binary, "--url-stdin", "--fullscreen", stdin=sp.PIPE)
            rails.stdin.write(f"http://localhost:8096/iplayer/library#{guard}\n".encode())
            rails.stdin.close()
            until(lambda: focused(HUB_ID) and rail_events, "duplicate programme rows")
            assert rail_events == ["modal"]
            for i, (button, result) in enumerate(actions, start=1):
                if native:
                    navigate(rails.pid, button)
                else:
                    key({b"Select": "Return", b"Back": "Escape", b"Down": "Down", b"Right": "Right"}[button])
                until(lambda: len(rail_events) > i, "programme row " + guard + ": " + result, 5)
                assert rail_events[i:] == [result], (guard, rail_events)
                if args.out and result == "restored" and guard == "modal":
                    run("grim", str(args.out/"wpe-duplicate-tv.png"))
            close_browser(rails)

        sequence = [
            (b"Down", "manage"), (b"Right", "choice"), (b"Select", "ready"),
            (b"Select", "detail"), (b"Select", "account"), (b"Back", "detail"),
            (b"Back", "restored"), (b"Right", "next"),
            (b"Select", "detail"), (b"Back", "blocked"),
        ]
        for guard in ("modal", "role", "frame"):
            check_rails(guard, sequence)
        check_rails("input", sequence[:6] + [(b"Back", "pending"), (b"Right", "blocked")])
        check_rails("pages", sequence[:6] + [(b"Back", "pager"), (b"Select", "restored")])
        check_rails("widget", [(b"Down", "owned")])
        print("PASS dialog arrows, delayed rows, duplicate programme restoration and prompt priority", flush=True)
    print(f"PASS {args.form} {size}, first local page {startup} ms, focus, history, reload, cookies, handoff, exit")

    if not args.recovery:
        return
    flow = media_fixture(root, cleanup, run, servers)

    app = launch()
    assert flow.connected.wait(15), "no main-frame request"
    waiting = time.monotonic()
    time.sleep(2)
    assert not retry_visible(), "premature Retry"
    time.sleep(17.5)
    until(retry_visible, "initial Retry button", 8)
    delay = time.monotonic() - waiting
    if args.out:
        run("grim", str(args.out/("wpe-retry-" + args.form + ".png")))
    flow.retry.set()
    key("Return")
    until(lambda: flow.loads, "manual retry request")
    await_media(flow)
    resumed = check_media_keys(flow)

    # A replacement from a disconnected compositor must not evict playback.
    broken = dict(env, **media, WAYLAND_DISPLAY="missing-test-compositor")
    broken.pop("SWAYSOCK", None)
    replacement = sp.run([args.binary, "--url-stdin"], input=b"http://localhost:8096/unreachable\n",
                         env=broken, cwd=root, stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=8)
    assert replacement.returncode == 1, "disconnected display did not fail cleanly"
    assert app.poll() is None and focused(APP_ID)["pid"] == app.pid

    # Stay past the production deadline. The document committed, but load
    # cannot finish while /asset is held. The media clock must keep moving.
    until(lambda: flow.played[-1] - resumed > 21 or flow.error, "ongoing playback", 26)
    if flow.error:
        raise RuntimeError(f"Local playback interrupted: {flow.error} {flow.details}")
    assert flow.loads == 1 and focused(APP_ID)["pid"] == app.pid, "playing page replaced"
    moving_video("recovery deadline")
    ticks = [t for t in flow.played if t >= resumed]
    assert max(b-a for a, b in zip(ticks, ticks[1:])) < 3.5, "media clock stalled"
    close_browser(app)
    print(f"PASS Retry at {delay:.1f}s, disconnected replacement refused, "
          f"uninterrupted loopback playback {flow.played[-1]-resumed:.1f}s, exit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    if not __debug__:
        parser.error("Python assertions must be enabled")
    parser.add_argument("binary", type=Path)
    parser.add_argument("--form", default="tv", choices=["tv", "phone", "tablet", "laptop", "desktop"])
    parser.add_argument("--out", type=Path)
    parser.add_argument("--receiver", type=Path, help="trusted test-link, test-phone, native-session or legacy receiver on the isolated bus")
    parser.add_argument("--gst-plugins", type=Path, action="append", default=[], metavar="DIR",
                        help="directory of trusted local GStreamer .so files for the disposable test profile (repeatable)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--hub-entry", action="store_true",
                      help="drive Apps & accounts in a real Hub window on a private TV display")
    hub_mode = parser.add_mutually_exclusive_group()
    hub_mode.add_argument("--hub-activation", action="store_true",
                          help="with --hub-entry, raise the Hub via D-Bus and allow public feeds")
    hub_mode.add_argument("--hub-embedded", action="store_true",
                          help="with --hub-entry, check lazy Qt WebEngine and allow public feeds")
    mode.add_argument("--custom-entry", action="store_true",
                      help="generate and exercise custom and Jellyfin desktop entries on loopback only")
    parser.add_argument("--custom-reopens", type=int, choices=range(51), default=0, metavar="0–50",
                        help="also measure repeated custom shortcut returns to the same episode")
    mode.add_argument("--audio-focus", action="store_true", help="check TV audio focus with a mock MPRIS peer")
    mode.add_argument("--media-probe", action="store_true", help="only check the generated local video and codec support")
    mode.add_argument("--recovery", action="store_true",
                      help="also exercise the 20-second launch deadline and sustained playback using ffmpeg")
    mode.add_argument("--retry-after-commit", action="store_true",
                      help="check the 20-second manual Retry deadline after a successful local landing")
    parser.add_argument("--render-node", type=lambda p: Path(p).resolve(),
                        help="use a render-only DRM node on the isolated compositor")
    args = parser.parse_args()
    if args.render_node and (args.render_node.parent != Path("/dev/dri")
                             or not re.fullmatch("renderD[0-9]+", args.render_node.name)
                             or not args.render_node.is_char_device()):
        parser.error("expected a render-only DRM device")
    if (args.hub_activation or args.hub_embedded) and not args.hub_entry:
        parser.error("Hub activation and embedded checks require --hub-entry")
    if args.hub_entry and (args.form != "tv" or args.receiver):
        parser.error("--hub-entry uses the TV form with local input")
    if args.custom_reopens and not args.custom_entry:
        parser.error("--custom-reopens needs --custom-entry")
    if args.audio_focus and args.form != "tv":
        parser.error("--audio-focus requires --form tv")
    args.binary = args.binary.resolve(strict=True)
    if args.receiver:
        if args.form != "tv":
            parser.error("--receiver requires --form tv")
        args.receiver = args.receiver.resolve(strict=True)
    if args.out:
        args.out = args.out.resolve()
    with tempfile.TemporaryDirectory(prefix="wpe-wayland-") as folder, ExitStack() as stack:
        main(args, Path(folder), stack)
