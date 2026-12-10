# Omarchy Streaming

Native C++ / Qt Quick streaming hub for Omarchy (`x86_64` and `aarch64` / Omarchy A), with an **embedded in-window `libmpv` video player** for YouTube and bundled DRM launchers for Netflix.

## Features

- **In-window YouTube playback (`libmpv` + `yt-dlp`)**: Search YouTube directly inside the app and play videos in the same window with hardware decoding (`hwdec=auto-safe`), OpenGL FBO rendering, and adaptive resolution/memory limits (1080p on desktop `x86_64`, 720p + 32 MB demuxer cap on low-RAM `aarch64` devices like the Apple TV HD).
- **Netflix launcher**: Opens Netflix as a frameless Wayland Chromium `--app` window (isolated profile + VA-API decode) on `x86_64`, or Kodi on `aarch64` when installed.
- **Omarchy native look & feel**: Follows `~/.local/state/omarchy/current/theme/colors.toml`, Hyprland corner radius, and Omarchy language settings live.
- **Apple Siri Remote BLE daemon (`remote/`)**: Zero-dependency Python 3 `hidraw -> uinput` daemon mapping D-pad, Select, Menu, Play/Pause, Volume, and Hold-Mic (Superwhisper voice hook).

## Keyboard Shortcuts

| Key | Action |
| --- | --- |
| `/` | Focus YouTube search |
| `↑` / `↓` | Select video result |
| `Enter` | Play selected video inside window |
| `Space` | Play / Pause |
| `←` / `→` | Seek -10s / +10s |
| `F` | Toggle fullscreen |
| `Esc` | Stop playback / clear search / close popup |
| `?` | Show shortcuts |
| `Q` | Quit |

## Build, Test & Install

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

### Dependencies

- `qt6-base`, `qt6-declarative`, `mpv` (`libmpv`), `yt-dlp`
- Optional: `chromium` (Netflix web app), `python` (Siri Remote daemon)

## Siri Remote Daemon (Optional)

```bash
# Inspect raw HID reports from a paired Siri Remote
./remote/siri_remote_daemon.py --inspect

# Run as a user service
mkdir -p ~/.config/systemd/user
cp remote/omarchy-siri-remote.service ~/.config/systemd/user/
systemctl --user enable --now omarchy-siri-remote.service
```
