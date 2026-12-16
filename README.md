# StreamHub

![StreamHub](share/screenshot.png)

A fast, zero-Python, theme-native media streaming hub for **Omarchy** desktops (`x86_64`) and **Omarchy A / OrchardTV** (`aarch64` — Apple TV HD, iPad, iPhone). Built in C++ and Qt Quick with an embedded `libmpv` OpenGL video player and pure-C++ YouTube InnerTube engine.

## Provider launchers

See [Using StreamHub](docs/using-streamhub.md) for a tour of the apps, playback controls, sign-in options and connection troubleshooting.

Install StreamHub once. Open **Apps & accounts** with **Ctrl+,**, **+** on the TV sidebar or **Apps** on a small screen. Choose **Add app** beside a provider to give it its own launcher. **Hide app** keeps the account and settings. YouTube and BBC iPlayer have their own icons by default. Add a private media server with **Custom app** or import a small JSON file.

```sh
streamhub apps list
streamhub apps enable twitch
streamhub apps import examples/library.json
streamhub apps disable twitch
```

Each icon starts its player on demand. The Hub and YouTube share one native process. Published web apps use WPE. On supported desktops, the embedded browser starts only when you open a Hub-only page. See the [setup, app definitions and rollback guide](docs/provider-apps.md), [Hub memory and app switching measurements](docs/provider-performance.md) and [compatibility matrix](docs/provider-validation.md).

## Features

- **Native YouTube engine in C++** with InnerTube search, signed-in Home / Subscriptions / Watch Later feeds (via Chromium/Chrome/Firefox cookie reader), on-demand stream selection and embedded `libmpv` playback. Browsing cards requests no playback links. The player requires neither Python nor `yt-dlp`.
- **In-window cinema player**: Custom hover-preview scrub bar, `CC` WebVTT captions (`S`), quality picker (Auto or available resolutions up to 1080p), playback speed (`0.5×`–`2×`), optional **SponsorBlock** auto-skip, Continue Watching resume, Up Next autoplay, MPRIS2 media controls, and automatic screen-sleep inhibition.
- **Apps & accounts** manages 12 built-in providers and custom web apps. Published web apps use WPE WebKit. Hub-only services can use Qt WebEngine when available. Media support, DRM, location and account requirements vary by service.
- **tvOS 10-foot living-room UX**: Full spatial D-pad navigation across all zones, `--tv` / Makase `tv` mode auto-fullscreen, slide-over **Control Center** (`C`) with PipeWire / Bluetooth audio output switching and Makase mode switching, and a C++ **Apple Siri Remote** BLE daemon (`streamhub-siri-remote`).
- **Omarchy native**: Live theme reactivity (`colors.toml`, Hyprland corner radius, theme-tinted service icons & Monologue-style app icon) and live i18n.

## Keyboard & Remote Shortcuts

| Key | Action |
| --- | --- |
| `/` | Search YouTube |
| `Ctrl+,` | Open Apps & accounts |
| `← / → / ↑ / ↓` | Move focus. While playing, Left/Right seek five seconds and Up raises volume. Down opens TV controls or lowers desktop volume. |
| `Enter` | Play / activate focused item |
| `Space` / `K` | Play / Pause |
| `J` / `L` | Seek -10s / +10s |
| `S` | Toggle captions (`CC`) |
| `[` / `]` | Slower / faster playback speed |
| `M` | Mute / unmute |
| `F` | Toggle fullscreen |
| `C` | Open Control Center (Audio Output & Display Mode) |
| `Esc` | Step back (Overlays → Player → Grid → Left Rail) |
| `F8` | Toggle playback statistics |
| `?` | Show shortcuts |
| `Q` | Quit |

## Build, Test & Install

For an existing installation, follow the [reversible provider installer](docs/provider-apps.md#build-and-reversible-desktop-install). The standard CMake installation below also installs the hub and Siri Remote executable. It does not create rollback records.

Use CMake 3.21+, Qt 6 with Quick, Quick Controls, DBus, SVG and Test, libmpv, libopus, SQLite, OpenSSL, GLib with GIO (`gio-2.0`) and pkg-config. The development and release presets use Ninja. The build script detects ccache. Set `BUILD_JOBS` to override eight parallel jobs. WPE WebKit 2.0 with WPE Platform and json-c builds the lightweight web player.

When Qt provides `qmlcachegen`, the players also embed precompiled QML for faster first launch. The original sources stay in the resources for fallback. To compare with a source-only build, configure CMake with `-DSTREAMHUB_PRECOMPILE_QML=OFF` or run `STREAMHUB_PRECOMPILE_QML=0 bin/build arm`. The ARM build skips precompilation when the host tool and SDK Qt versions differ.

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Launch in desktop mode with `streamhub`, or fullscreen 10-foot TV mode with `streamhub --tv`.

Use `bin/build dev` for the edit cycle and `bin/build release` for an optimised Ninja build. `bin/test` builds and tests the dev preset. Two Hyprland tests need permission to open Unix sockets. `bin/benchmark-build` times clean and incremental builds in a separate build directory.

For the Apple TV HD, `bin/build arm` uses the local AArch64 compiler and an SDK at `~/.cache/orchard/sdk/j42d`. To create a new SDK from a trusted Orchard image use `bin/extract-sdk IMAGE NEW_DIRECTORY` and export `ORCHARD_SDK` with its path. `bin/smoke-arm` needs qemu-aarch64-static, the ARM Makase binary and the synthetic MP4s produced by `orch dev fixtures`. It checks the ARM user space with software UI rendering and null video output. Measure PowerVR separately on the TV.

Use `--stats` or F8 during playback. `STREAMHUB_STATS=1` additionally writes numeric samples and codec names to stderr while the overlay runs. `STREAMHUB_MAX_HEIGHT` accepts 360, 480, 720 or 1080. For WPE, install the matching GStreamer good and libav packages. Run `streamhub-wpe --media-check` from a folder containing a test file named `clip.mp4` to check muted playback and report Media Source support in an ephemeral session.

## Omarchy TV

On an Apple TV HD running Omarchy from an Orchard USB disk, the [standalone TV installer](docs/provider-apps.md#standalone-apple-tv-hd-install) can check the runtime, install both players and add separate provider icons. It works without a private Orchard workstation setup. Keep the disk server connected.

[Omarchy TV Remote](https://github.com/tcballard/omarchy-tv-remote) provides a single controller for phones, tablets, laptops and desktops running Omarchy Linux. Each pairs independently. Use the [shared plugin and TV setup guide](https://github.com/tcballard/omarchy-tv-remote#pair-a-tv) for touch gestures, remote search and playback controls.

Use `streamhub --tv` for directional controls. Move Up from the categories or the first service in the sidebar to show the on-screen keyboard. Left and right wrap within a row. Choose ↵ to submit. Menu dismisses the keyboard. The sidebar also reaches Control Center, services and remote help. Swipe left or right during playback to seek five seconds. A canceled timed test returns a failure code so TV Check discards any remaining samples. A normal TV launch activates the existing player over the session bus. `--resume-latest` can resume a partially watched YouTube item. With `OMARCHY_FORM_FACTOR=tv`, the shell receives only its title and progress in a private state file. Video playback keeps the display awake while the visible player advances. A 12-second stall releases the hold.

For native YouTube search, use the paired controller keyboard or the on-screen keyboard. If a connection fails, choose **Retry**. Select YouTube in the TV sidebar or **Open YouTube in browser** in the standalone player's options to use the web interface.

The matching `streamhub-siri-remote --tv` profile needs the Omarchy TV labwc bindings and the device-specific seat rule. Home, double Home and held Home activate the dock, overview and Control Center. Hold the pad for 0.7 seconds in overview to open the window menu. Hold Menu to switch to pointer mode. This profile refuses dictation and voice commands. The generic pointer service below is intended for other installations.

### Historical Apple TV HD checks, 12 December 2026

These measurements predate the separate provider launchers. See the [latest XPS results](docs/xps-validation.md) for startup, focus and sustained playback. The [compatibility matrix](docs/provider-validation.md) lists the pending j42d hardware tests.

On j42d, local H.264 clips at 480p, 720p and 1080p played at 30 fps with zero dropped frames and about 36%, 47% and 68% CPU use respectively. A one-minute 720p run averaged 29.95 fps with zero drops. The saved automatic limit is 720p. A temporary muted native YouTube diagnostic returned 20 search results and played a public Blender clip at 720p and 23.98 fps for about nine seconds.

The tested image had the matching GStreamer plugins. A fresh stock image still needs them. With StreamHub closed, run these from the laptop using the Orchard development tools and pinned SSH.

| Command | Verified scope |
| --- | --- |
| `orch dev media j42d --verify-picture` | GStreamer decoded H.264/AAC and all six bands of the muted WPE test clip appeared in the compositor. |
| `orch dev sites j42d` | The signed-out iPlayer and YouTube landing pages returned HTTP 200. |

Programme playback in WPE, DRM, audible output and physical Bluetooth input after reconnect remain unverified. Use `orch dev remote j42d` for a laptop directional pad. Voice stays off.

## Siri Remote Daemon (Optional)

```bash
# Inspect report IDs, lengths and buttons without recording voice
streamhub-siri-remote --inspect

# Run as a user service
mkdir -p ~/.config/systemd/user
cp remote/streamhub-siri-remote.service ~/.config/systemd/user/
systemctl --user enable --now streamhub-siri-remote.service
```

The default service keeps dictation off. `--pointer` enables pointer movement. On first-generation remotes, the daemon sends the HID feature report on each connection and checks generic BlueZ descriptors before sending it. Keep access to hidraw and uinput limited to the intended user.

The optional push-to-talk code decodes the remote's Opus packets locally, discards incomplete recordings and gives Superwhisper a private 16 kHz WAV when Siri is released. `--superwhisper` uses the selected Superwhisper provider, which may use the cloud. `--superwhisper-local` requires the additional `voice-local` helper and refuses unknown or unsupported offline configurations. Neither option is active in the j42d trial. The A8 lacks the dot-product instructions required by the bundled Superwhisper offline workers.
