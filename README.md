# StreamHub

![StreamHub](share/screenshot.png)

A fast, zero-Python, theme-native media streaming hub for **Omarchy** desktops (`x86_64`) and **Omarchy A / OrchardTV** (`aarch64` — Apple TV HD, iPad, iPhone). Built in C++ and Qt Quick with an embedded `libmpv` OpenGL video player and pure-C++ YouTube InnerTube engine.

## Features

- **Pure C++ YouTube engine (zero Python / zero `yt-dlp`)**: Direct InnerTube search (`ANDROID_VR`), signed-in Home / Subscriptions / Watch Later feeds (via Chromium/Chrome/Firefox cookie reader), hover/focus stream pre-resolution, and sub-second embedded `libmpv` playback.
- **In-window cinema player**: Custom hover-preview scrub bar, `CC` WebVTT captions (`S`), quality picker (`1080p` / `720p` / `480p`), playback speed (`0.5×`–`2×`), optional **SponsorBlock** auto-skip, Continue Watching resume, Up Next autoplay, MPRIS2 media controls, and automatic screen-sleep inhibition.
- **Multi-service hub**: Embeds **Netflix, Prime Video, Disney+, Max, BBC iPlayer** (plus toggleable Apple TV+, Twitch, Paramount+, ITVX, Plex, Jellyfin, and custom services via the `+` Services Manager) full-bleed inside the window using optional `Qt6::WebEngineQuick` + Widevine CDM on desktop, with graceful low-RAM fallback on 2 GB `aarch64`.
- **tvOS 10-foot living-room UX**: Full spatial D-pad navigation across all zones, `--tv` / Makase `tv` mode auto-fullscreen, slide-over **Control Center** (`C`) with PipeWire / Bluetooth audio output switching and Makase mode switching, and a 23 KB C++ **Apple Siri Remote** BLE daemon (`streamhub-siri-remote`).
- **Omarchy native**: Live theme reactivity (`colors.toml`, Hyprland corner radius, theme-tinted service icons & Monologue-style app icon) and live i18n.

## Keyboard & Remote Shortcuts

| Key | Action |
| --- | --- |
| `/` | Search YouTube |
| `← / → / ↑ / ↓` | Spatial D-pad navigation (or seek ±5s / volume ±5% while playing) |
| `Enter` | Play / activate focused item |
| `Space` / `K` | Play / Pause |
| `J` / `L` | Seek -10s / +10s |
| `S` | Toggle captions (`CC`) |
| `[` / `]` | Slower / faster playback speed |
| `M` | Mute / unmute |
| `F` | Toggle fullscreen |
| `C` | Open Control Center (Audio Output & Display Mode) |
| `Esc` | Step back (Overlays → Player → Grid → Left Rail) |
| `?` | Show shortcuts |
| `Q` | Quit |

## Build, Test & Install

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Launch in desktop mode with `streamhub`, or fullscreen 10-foot TV mode with `streamhub --tv`.

## Siri Remote Daemon (Optional)

```bash
# Inspect raw HID reports from a paired Apple Siri Remote
streamhub-siri-remote --inspect

# Run as a user service
mkdir -p ~/.config/systemd/user
cp remote/streamhub-siri-remote.service ~/.config/systemd/user/
systemctl --user enable --now streamhub-siri-remote.service
```
