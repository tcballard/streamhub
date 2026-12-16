# StreamHub provider apps

Open **YouTube (StreamHub)** or **BBC iPlayer** directly from the Omarchy application launcher. The ordinary **StreamHub** entry remains available for the combined library, custom services and browser account preferences. These are Linux applications for Omarchy. The phone, tablet and TV builds require compatible Orchard Linux images.

| Entry | Command | Window identity |
|---|---|---|
| YouTube (StreamHub) | `streamhub-open --youtube` | `org.omarchy.streamhub-youtube` |
| BBC iPlayer | `streamhub-open --provider iplayer` | `org.omarchy.streamhub-iplayer` |
| StreamHub | `streamhub-open --hub` | `streamhub` |

## Manage apps

Open **Apps & accounts** with **Ctrl+,**, the TV sidebar **+** or the compact **Apps** button. Select a name to open it. Use Up and Down for providers, Left and Right for actions, Select to confirm and Menu to return. The manager remembers the last provider for the session. On a compact screen, use Left and Right to move between the four bottom actions. On a wider screen the sidebar scrolls to keep the current service in view.

On the desktop or a compact screen, Up from the first provider reaches Close. Down from the last provider reaches **Custom app** or **YouTube login**. Back returns to the action that opened the page. Forget requires a second, distinct press. Moving away cancels the confirmation.

- **Add app** creates a launcher and adds the provider to the sidebar. Existing Hub-only preferences stay in place until changed.
- **Hide app** removes the launcher and hides the web provider in the Hub. It keeps settings, history and accounts. YouTube remains the Hub home view. **Hide in hub** removes a sidebar-only service. A hidden built-in provider stays hidden if an update later includes its launcher. Choose **Add app** to bring it back.
- **Custom app** or **Custom service** on TV adds a media server. Use a stable web address without credentials, tokens or temporary links. Prefer HTTPS. On TV, use the Shift key for case-sensitive paths and the two punctuation rows for addresses. The remote’s YouTube search session cannot edit setup fields. Sign in on the service itself. **Forget** removes a custom definition after confirmation. Sign out in the service to end an account session.

```sh
streamhub apps list --json
streamhub apps enable plex
streamhub apps disable plex
streamhub apps import examples/library.json
streamhub-open --provider custom-library
streamhub apps disable custom-library
```

The [example](../examples/library.json) targets a local server on port 8096. Edit the address before importing. Supply a flat UTF-8 JSON object up to 16 KiB with `name` and `url`. Optional fields are `id` (up to 48 characters including `custom-`, followed by lowercase letters or digits in hyphen-separated groups), `color` (`#RRGGBB`) and `engine` (`wpe`). Reimporting the same definition enables it again. Conflicting IDs, commands, icon downloads and extra fields are rejected.

The CLI runs locally without a player. Its `enabled` flag denotes a visible shortcut and `inHub` describes the sidebar. Reopen the manager after CLI changes. The settings file defaults to `~/.config/stream/services.json`. Launchers under the user’s XDG data directory contain a name and ID. The player looks up the current address at launch. A disabled or removed service cannot open from an old card. If a service ID changes address, the new launcher opens the replacement page. An old Hub card asks you to review the app first.

## What runs

The desktop entries use a small GLib launcher. It contacts the native owner on the session bus or asks the same web provider to raise its window. For a custom app, it reads the current private service definition and checks the enabled flag and endpoint before reusing the window. With no matching owner it replaces itself with the player from the same installation. A delayed native reply does not trigger a duplicate command. The launcher adds no idle process. The direct commands `streamhub`, `streamhub-youtube` and `streamhub-wpe --provider iplayer` still work. Home can raise a matched window directly through Quickshell. See [the separate timings for each path](provider-performance.md).

YouTube uses Qt Quick, the C++ InnerTube client and a player created only during playback. The desktop YouTube executable omits Qt WebEngine. ARM uses one executable for the hub and YouTube. The launcher passes `--youtube` to that executable. No background launcher or indexing service runs.

The hub and native YouTube share their existing library, player and MPRIS name. Reopening either app activates that view in the existing process. Published web apps open in WPE from the Hub or their icons. Raising the Hub leaves a published web app open so you can return to the same page. Hub-only services can use Qt WebEngine on supported desktops. Its profile and worker processes start when you first open an embedded page. WPE and WebEngine have separate cookie stores. Changing engines can require a new sign-in. Close unused web apps to reclaim memory.

BBC iPlayer uses the BBC site in WPE. Both the launcher and the embedded Hub view hide the BBC-wide navigation and footer on iPlayer pages. **Sign in** and **Search iPlayer** share the iPlayer menu row and appear as icons on smaller screens. BBC account pages and cookie choices remain available.

Other web providers can also run directly. Use `streamhub-wpe --list-providers` for the current identifiers and `streamhub-wpe --provider ID` to launch one. The default package adds two shortcuts. Optional entries use the same WPE program with separate names, icons and Wayland app IDs. WPE serializes access to the existing browser profile. Reopening the same service keeps the current page. Switching to another web provider closes the current page before handing over the profile. Sign-in, regional availability, consent and DRM remain under the provider's control.

Fresh native profiles start with public results. Browser-based YouTube sign-in and SponsorBlock require an explicit selection. Previously saved selections continue to apply. Users who relied on automatic browser detection can select their browser once in the combined hub. Authenticated library feeds are excluded from the persistent result cache. Watch history is separate and remains shared. An unavailable network can show cached results for the matching public category. An empty successful response clears the visible results.

Switching back to a public category within 30 seconds of a successful response reuses that result. Reopening a tab does not extend the deadline. Selecting the current category, choosing Retry or starting a fresh session requests an update. The cache holds up to 20 rows in each of six built-in public categories and limits the file to 512 KiB. Typed queries and account feeds stay out of it. The app skips writes when the results are unchanged.

The player saves the first watch position after five seconds of active playback and then at roughly 15-second intervals. Pausing, seeking, changing quality, reaching the end or leaving playback also saves progress. History updates use a private atomic file. If the original is unreadable, malformed, too large, a symbolic link or changed by another writer, the app leaves it in place. Correct or restore the original history and reopen the app to resume saving. The change check compares the inode and contents before committing. It cannot serialize unrelated writers racing the final rename.

## Controls and sizing

| Device | Controls and layout |
|---|---|
| iPhone | One column at 375 × 667, two at 667 × 375. Swipe the category or resume row, tap search or use the playback controls. |
| iPad | Two columns at 768 × 1024, three at 1024 × 768. Tablet mode keeps touch controls in both orientations. |
| Apple TV HD | Four main columns at 1280 × 720. Up reaches Continue Watching, categories and search. Select opens the focused action. Down during playback opens controls. Menu backs out. |
| Laptop | Search with `/`, select with Enter and use Space to pause. Narrow windows use compact playback controls. |
| Desktop | The results grid expands up to eight columns. Use F for fullscreen and C for options. |

Five-second directional jumps and ten-second touch controls use precise relative seeks. Scrubbing sends one absolute seek when released. Unsupported touch actions are disabled. Rotating or resizing swaps the controls and keeps the player. In a web provider, Back or Menu returns through web history, then closes the app. F11 toggles fullscreen.

For testing or an unrecognized device set `STREAMHUB_FORM_FACTOR` to `phone`, `tablet`, `tv`, `laptop` or `desktop`. The Omarchy session form factor and hardware detection supply defaults. The native player supports `--tv` and `--resume-latest`. The TV keyboard supports the paired remote's editing session. A consumed or expired session cannot submit again.

Auto playback prefers suitable AVC tracks on TV and low-memory ARM. With equivalent AVC tracks it favours a known rate up to 30 fps. Explicit quality selection preserves the user's choice. Playback tries the HLS master when only a low-quality direct stream is available and can keep a working muxed track if the master is invalid. Frame rate, bandwidth and available variants depend on the source. This is selection at load or quality change, without continuous bitrate switching.

The small-ARM profile retains PowerVR single-pass 8-bit rendering and two libavcodec threads. The low-memory ARM default is 720p. `STREAMHUB_MAX_HEIGHT` accepts 360, 480, 720 and 1080. TV and low-memory ARM also respect the existing saved Orchard limit. WPE on j42d keeps the Skia composition override. Neither a codec listing nor a successful decode in QEMU establishes accelerated playback on the device.

**Choosing 1080p in native YouTube.** During TV playback press Down, move to **Quality**, highlight **1080p** and press Select. The row appears when several qualities are available. **Auto** restores the device limit. On a desktop or touchscreen, click or tap the current resolution to cycle through the choices. The choice applies to this video. The Apple TV HD image tested in December uses a 1280 × 720 framebuffer. A 1080p source there is scaled down to fit. Selecting it does not change the HDMI mode.

Switching between Auto and a manual choice keeps the current buffer if the video, audio, captions and quality list are unchanged. StreamHub can still switch between different tracks of the same resolution. A failed quality lookup leaves the playing video in place.

The player limits speculative reads to 45 seconds. The demuxer byte ceilings are 48 MiB forward and 12 MiB back on a normal host, 32/8 MiB on other low-memory machines and 24/8 MiB on small ARM. Each demuxer, including a separate audio track, has its own limits. The rewind cache cannot borrow unused forward space. The limits exclude decoder surfaces and UI memory. `STREAMHUB_STATS=1` also records the main demuxer's estimated total and forward packet bytes when available. Above 720p, mpv fills a short initial buffer. Returning to 720p or below clears this setting.

A failed first media open after a playable YouTube response can request one fresh manifest with the same session. The startup clock and resume position are retained. If the new response repeats the same failing media URLs, Auto can pick a lower advertised rendition from that response. An explicit quality selection stays fixed. The cache discards failed and expired entries. An explicit refusal from the service goes to the error screen. When mpv reports HTTP 401, 403, 407, 429 or 451 while opening the media, the app shows the status, skips automatic recovery and selects Back. Retry remains available for a later manual attempt. Other initial failures offer Retry and Back after the single refresh. Failed thumbnail downloads release their slots after ten seconds without transfer progress and can retry following a successful feed refresh. Video playback drops off-screen artwork references. Native feed responses are capped at 8 MiB, player metadata at 4 MiB, visitor data and playlists at 1 MiB each, and optional sponsor data at 256 KiB per response.

### Playback recovery

Moving focus between cards makes no player requests. A selected video can reuse its current visitor session’s metadata until the earliest observed track or response deadline, with a 30-second margin. StreamHub checks both wall and elapsed time. Switching to a cached quality checks its own expiry before replacing the player. A failed video, audio or subtitle track invalidates the cached links for the next selection.

Auto shares one recovery attempt between the player request and the first media open. The player request waits 450 ms before retrying a dropped or timed-out connection or HTTP 408, 502, 503 or 504. A Retry-After header suppresses that retry. A refusal during visitor setup, player resolution, playlist loading or the first media open stops automatic recovery. Back returns to the selected item. The watch-page action is always manual. It constructs a public YouTube URL from the validated video ID. Desktop uses the default browser, and the TV and touch profiles send the address to the bundled WPE helper over stdin.

### TV remote and audio focus

[Omarchy TV Remote](https://github.com/tcballard/omarchy-tv-remote) 0.8 uses a single adaptive QML plugin and the same C++17 controller source on ARM64 and x86-64. A dedicated key on each controller opens one pinned OpenSSH connection while the panel is visible. The TV runs a restricted native receiver. Python is used for setup and tests. Local playback continues with the controller closed. Existing paired 0.7 installations can retain their matching receiver. Custom web controls and typing require receiver 0.8.1 or later. The [0.8.2 receiver upgrade](https://github.com/tcballard/omarchy-tv-remote/blob/main/docs/maintenance.md#custom-streamhub-apps) also cancels pending actions on disconnect. Finish any paired migration first.

On iPlayer and ITVX in TV mode, pressing Select on a programme records a numeric identifier on the current WebKit history item. This includes the row heading where available so Back can restore the same card even when a film appears in more than one row. Restoration yields to new input, focused controls and visible prompts. It stops after three seconds and saves no links or page contents to disk. When a provider focuses a whole dialog containing one row of buttons, a direction can move into the row. Select is still required to choose an option.

ITVX can reset a horizontal row to its first page on Back. If the previous programme is on the next page, the helper offers the row’s own Next control. Press Select to turn the page and return to the programme once the site reveals it. Moving away cancels the pending selection. StreamHub never clicks Next or changes the provider's visibility settings.

The web helper publishes its app identifier, control flags and a random number for the current search focus on the session bus. It never sends page URLs, field labels or values with these notifications. The paired receiver checks the focused window and owner. Recognized search boxes can open the remote keyboard. Changing focus invalidates the previous edit session. Password and one-time code fields are excluded from automatic search detection. Remote web drafts are masked. Voice stays off.

Play/Pause requires a single eligible top-level media element. Cross-origin frames and ambiguous players may need the site's own controls. When a foreground web video begins playing unmuted, it asks the native player to pause via MPRIS. Starting the native player again pauses a single unmuted background web player. A muted preview, a video with no enabled audio track or a change of workspace alone does not interrupt playback. If a separate YouTube audio stream fails to load, the video continues with a brief “Audio track unavailable” warning. A valid track does not guarantee a physical sound output. Leaving the web app does not automatically resume YouTube. Press Play to resume. In the native player, S toggles available captions, including in the open playback menu.

## Build and reversible desktop install

Use the dependencies in the [project README](../README.md). Building both shortcuts requires WPE WebKit 2.0, WPE Platform 2.0 and json-c. For current Wayland window identity and idle support install matching Qt GUI private headers, wayland-scanner and wayland-protocols. A staged install uses Python 3 and a fresh destination. By default it installs four executables and three launchers with icons for StreamHub, YouTube and BBC iPlayer. Keep `~/.local/bin` on the session PATH.

```bash
(
    set -eu
    cd ~/Projects/omarchy-streaming
    cmake -S . -B build/apps -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/apps -j2
    python3 -IB tests/provider_install.py build/apps
    out=$(mktemp -d)
    bin/provider-apps stage --build build/apps --out "$out/apps"
    (cd "$out/apps" && sha256sum -c SHA256SUMS)
    "$out/apps/provider-apps" install
)
```

To add extra app entries, append `--also netflix --also plex` to the stage command, or `--all-providers` for the complete set. Use `--also` with any of `netflix`, `prime`, `disney`, `max`, `appletv`, `twitch`, `paramount`, `itvx`, `plex` and `jellyfin`. These shortcuts start no background processes. Jellyfin uses the existing local service address. The full set has 13 entries including the Hub. The per-user installer upgrades the original unedited mode-0644 Hub shortcut to the faster command. It preserves edited launchers, custom artwork and opt-outs. Use Apps & accounts for later changes.

Close running StreamHub apps first. Keep the printed update ID. Repeating an unchanged installation verifies the files and creates no new backup. Rollback checks the backups and current files before changing anything. Restore updates newest first so later shortcuts keep their shared launcher. If interrupted, use the printed ID before installing again. Rollback preserves later edits. Use the matching installer or a checkout supporting version 2 rollback plans. Substitute the printed ID below. Later app choices and profile data remain in place.

```bash
bin/provider-apps rollback UPDATE_ID
```

## Optional local media plugins on x86-64

Prefer matching distribution packages for GStreamer, including `gst-plugins-good` and `gst-libav`. A per-user fallback is available on Arch-based x86-64 systems with GStreamer development files, matching pacman repository metadata, the system keyring, gpgv and bsdtar. It requires no package transaction. For an isolated install, stage from locally downloaded packages and their detached signatures in a fresh directory.

```bash
(
    set -eu
    cd ~/Projects/omarchy-streaming
    out=$(mktemp -d)
    mkdir "$out/gst"
    (
        cd "$out/gst"
        pacman -Spdd --print-format '%l' gst-plugins-good gst-libav > urls
        while read -r url; do
            curl --proto '=https' --proto-redir '=https' --fail --location --remote-name "$url"
            curl --proto '=https' --proto-redir '=https' --fail --location --remote-name "$url.sig"
        done < urls
    )
    python3 -IB tests/provider_install.py build/apps --gst-packages "$out/gst"
    bin/provider-apps stage --build build/apps --out "$out/apps" --gst-packages "$out/gst"
    (cd "$out/apps" && sha256sum -c SHA256SUMS)
    python3 -B tests/wpe_wayland.py "$out/apps/bin/streamhub-wpe" --media-probe
    "$out/apps/provider-apps" install
)
```

The staging tool checks package versions, hashes and signatures before extracting nine plugin files. The PulseAudio output plugin lets the browser send audio through PipeWire's PulseAudio service. WPE checks the GStreamer runtime version at launch, respects existing plugin path overrides and uses a separate registry. Recheck playback after system upgrades. Build this fallback again for the matching version or use the updated system plugins. ARM packages always use the target distribution's plugins.

Check web audio independently with a local H.264 and AAC video, a private display and an isolated PipeWire sink. This requires port 8096 on loopback, FFmpeg, Sway, WirePlumber and the PipeWire PulseAudio service. The test checks that a stream reaches the virtual sink during playback and closes on exit. It cannot verify speakers or HDMI.

```sh
python3 -B tests/provider_wayland.py "$HOME/.local/bin" --web-audio \
    --render-node /dev/dri/renderD128 --out "$out/web-audio"
```

## Orchard and TV deployment

### Standalone Apple TV HD install

Use this path for a personal or shared **Apple TV HD running Omarchy Linux from an Orchard USB root**. It installs the two players and the provider shortcuts as the desktop user. It needs no private Orchard repository, remote pairing, fixed IP address or administrator identity. It leaves the remote, Siri daemon, shell settings, profiles and existing combined hub shortcut alone. Fresh installs include the Hub and two provider icons. Use a native Linux build with CMake on other compatible devices.

Build against a matching j42d SDK as described in the [README](../README.md#build-test--install). Use the AArch64 cross-compiler, matching Qt 6 host tools, pkg-config, make, wayland-scanner and Wayland protocols. Use a trusted SDK or extract one from an offline image. The ARM build uses the Git commit time for clean Qt resources. Set `SOURCE_DATE_EPOCH` to the same Unix timestamp when reproducing a build outside Git. The following commands use Bash, GNU tar and gzip. Run them at the repository root on the build machine.

```bash
(
  set -euo pipefail
  umask 077
  bin/build arm
  out=$(mktemp -d)
  bin/provider-apps stage --build build/arm --out "$out/providers"
  (cd "$out/providers" && sha256sum --check --quiet SHA256SUMS)
  tar -C "$out" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 -cf - providers \
    | gzip -n > "$out/streamhub-tv.tar.gz"
  sha256sum "$out/streamhub-tv.tar.gz"
)
```

Add `--also jellyfin` or `--all-providers` to the stage command if wanted. The default includes YouTube and BBC iPlayer. The TV needs its own Qt Quick, Wayland, mpv, WPE WebKit 2.0, json-c and GStreamer packages. Provider availability still depends on the service, account, region and installed codecs. The graphical session must include `~/.local/bin` on its command search path.

**Keep the live disk server and USB cable connected.** Identify the TV independently of its address. Use its local desktop or an already verified host key. Transfer only the archive to a new private directory on the verified TV using a trusted connection. Compare the archive's SHA256 digest against the build machine before extracting. A phone may present the same USB address. Stop on any mismatch.

As the TV desktop user, close StreamHub and WPE. In the directory containing the verified archive, preserve the staged file modes. The check runs the three trusted programs with eager library binding, using their early help, provider-list and usage commands. It checks the account, board, root mount, USB disk, package and space before installation. It does not launch a graphical session or alter application files.

```bash
(
  set -eu
  test ! -e providers
  tar --no-same-owner --same-permissions -xzf streamhub-tv.tar.gz
  cd providers
  sha256sum --check --quiet SHA256SUMS
  ./provider-apps install --orchard-tv --check
)
```

After the check succeeds, run `./providers/provider-apps install --orchard-tv` from the directory containing the archive. Keep the printed `tv-` rollback ID and the installer. Use `command -v streamhub-open` in the desktop session to confirm the new launcher is selected. Open each icon and check the TV picture, playback and return to the dock. Library checks alone cannot establish rendering or media support.

To undo the installation, close the players and run `./providers/provider-apps rollback TV_ID` on the same verified USB-backed TV. Replace `TV_ID` with the complete ID, including `tv-`. The ID selects the hardware checks. Restore updates newest first. If interrupted, use the printed ID before installing again. The recovery files live under `~/.local/state/streamhub-providers`. Preserve them and any later edits. The standalone path needs just one ID per changed package. Use the following workstation-specific alternatives only for installations already managed that way.

### Independent controllers

For an existing Orchard deployment with a separately managed controller, use an Orchard Dev checkout with `streamhub-tv deploy --apps-only`. It updates the two TV programs and leaves the receiver, keys and controller installations untouched. Use the pinned identity checks on the intended USB-backed TV with the disk server running. Close both apps, review the inspection output and keep both rollback IDs.

```bash
cd ~/Projects/omarchy-streaming
bin/build arm
cd ../orchard-dev
./streamhub-tv inspect
```

After verifying the board and current root, run

```bash
(
    set -eu
    cd ~/Projects/orchard-dev
    ./streamhub-tv deploy --apps-only
    cd ../omarchy-streaming
    bin/tv-provider-apps install
)
```

For rollback, undo the provider installation first. Replace the placeholders with the recorded provider ID and the separate `apps-` ID, including its prefix. Skip a step that reported no changes.

```bash
cd ~/Projects/omarchy-streaming
bin/tv-provider-apps rollback PROVIDER_ID
cd ../orchard-dev
./streamhub-tv rollback --apps-only APPS_ID
```

The desktop and TV controllers can be paired and updated separately using the [remote guide](https://github.com/tcballard/omarchy-tv-remote/blob/main/docs/maintenance.md). A legacy Python receiver needs the matched upgrade below before the standalone plugin can add controllers.

### Older paired installations

Use the local pinned tools only with the intended Apple TV connected and its Orchard disk server running. No reboot, partition change, Bluetooth restart, voice action or pairing reset is part of this update. These commands assume a matched legacy checkout. The build and release test run locally. The inspection and installation commands need a live TV.

```bash
(
    set -eu
    cd ~/Projects/n61-omarchy/shell-plugins/io.github.tcballard.tvremote
    BUILD_JOBS=2 ./build-native
    cd ~/Projects/orchard-dev
    BUILD_JOBS=2 ./orch dev package
    ./test-streamhub-remote-release
    ./streamhub-tv inspect
)
```

Review the device identity and capture baseline measurements. With the app and remote panels closed, run the following on the same verified connection.

```bash
(
    set -eu
    cd ~/Projects/orchard-dev
    ./streamhub-tv deploy --native-remote
    cd ../omarchy-streaming
    bin/tv-provider-apps install
)
```

`--native-remote` opts into the native receiver. The updater can remove the Python interpreter prefix from the exact managed SSH forced command, preserving its restrictions and key. A plain `deploy` keeps an existing Python installation on the compatibility path and retains an existing native installation. After an update or rollback, close controller panels, run `omarchy-shell shell reloadPlugins` on each updated controller and check `omarchy-shell tvremote runtimeVersion`. The native build reports 0.7.0. This briefly reloads other shell plugins too. The older loaded QML service may still try to launch an ELF binary via Python after a simple rescan.

The paired updater checks USB identity, pinned SSH host key, board and live USB root. It installs the two core programs and TV receiver with the matching XPS client. The provider step reuses the verifier, checks the archive and requires those exact ARM binaries on the guest. It installs the native entry point, the lightweight launcher, icons and desktop files. The same `--also` and `--all-providers` options work with `bin/tv-provider-apps install`. Keep both rollback IDs. The broad Orchard archive by itself does not install the desktop entries. Use the instructions in the sibling project at `../n61-omarchy/shell-plugins/io.github.tcballard.tvremote/README.md` for the separately staged phone plugin. Preserve the existing pairing records.

Render the Orchard Sync TV shell patch after the launcher install. It adds the two tiles only to recognized stock TV docks with valid launchers. The current Home patch refreshes visibility while running. It preserves custom pins and folders, hides unavailable providers and adds an Apps folder when needed to reach other providers. The TV uses the short label YouTube for the stock YouTube (StreamHub) entry on the eight-tile dock. Regenerate an enabled Today overlay from the updated base Home plugin before enabling its checksum guard. Always retain the original base files as input for the next generation. The existing overlay already contains the Today changes. See `../orchard-sync/patches/tv-today/README.md` in the sibling project. The phone and tablet shell layouts are left alone. The ARM package is built against the j42d SDK. Confirm the target libraries and renderer on a phone or tablet before using a build there.

To undo the TV change, close both apps and remote panels. Use the provider ID first, then the paired deployment ID. Restore the matching phone plugin if updated. Render the shell patch again to remove default tiles whose launchers are gone.

```bash
cd ~/Projects/omarchy-streaming
bin/tv-provider-apps rollback UPDATE_ID
cd ../orchard-dev
./streamhub-tv rollback VERSION_ID
```

## Check an ARM bundle offline

Run `python3 -IB tests/orchard_install.py` for offline storage, package and recovery checks. These use synthetic board information and a temporary home. They need no SDK or other checkout.

After the ARM build, the following optional integration checks exercise a real archive, both installer modes, Sync detection and rollback. The installer simulates the board and root and runs the three ARM programs through QEMU with the supplied SDK. Omit `--sdk` from the installer test for only the launchers mode. It uses the sibling Orchard Sync source and never calls SSH. The dock suite also needs the shell checkout described in its test header. The paired deployment tests use mock guest probes.

```bash
cd ~/Projects/omarchy-streaming
python3 -IB tests/activation.py build/arm --sdk "${ORCHARD_SDK:-$HOME/.cache/orchard/sdk/j42d}"
python3 -IB tests/tv_provider_install.py --build build/arm --sync ../orchard-sync --sdk "${ORCHARD_SDK:-$HOME/.cache/orchard/sdk/j42d}"
python3 -IB ../orchard-sync/tests/test_dock.py
(cd ../omarchy-tv-remote && tests/run-offline && tests/run-native all)
(cd ../orchard-dev && ./test-streamhub-tv && ./test-streamhub-remote-release)
```

## Reproduce the checks

The [TV test notes](j42d-validation.md) describe the isolated Qt platform and synthetic clips. The test-only EGL platform uses Mesa software rendering. Its timings are useful for relative comparisons on one computer. The WPE fixture serves a local stand-in, binding only loopback port 8096. The native Wayland test performs an anonymous public home refresh. Video selection is opt-in. Both Wayland fixtures use private Sway, D-Bus, runtime and home directories. They require sway, grim and wtype.

```bash
cd ~/Projects/omarchy-streaming
cmake -S tests/headless -B build/headless -G Ninja
cmake --build build/headless -j2
cmake --build build/apps -j2 --target innertube_media innertube_benchmark
build/apps/innertube_media
build/apps/innertube_benchmark
python3 -IB tests/activation.py build/apps
python3 -IB tests/wpe_codec_path.py
out=$(mktemp -d)
for check in ui playback launch idle; do
    bin/test-headless "$check" --build build/apps --youtube --out "$out/$check"
done
python3 -IB tests/thumbnail_timeout.py build/apps/streamhub-youtube
for form in phone tablet tv laptop desktop; do
    python3 -B tests/wpe_wayland.py build/apps/streamhub-wpe --form "$form" --out "$out"
    python3 -B tests/provider_wayland.py build/apps --form "$form" --out "$out/$form"
done
python3 -B tests/provider_wayland.py build/apps --hub-first --form laptop --out "$out/hub-first"
python3 -IB tests/provider_manager.py build/apps
python3 -B tests/wpe_wayland.py build/apps/streamhub-wpe --hub-entry --out "$out/hub-entry"
# These variants allow signed-out public feeds. The second needs Qt WebEngine.
python3 -B tests/wpe_wayland.py build/apps/streamhub-wpe --hub-entry --hub-activation --out "$out/hub-activation"
python3 -B tests/wpe_wayland.py build/apps/streamhub-wpe --hub-entry --hub-embedded --out "$out/hub-embedded"
python3 -B tests/wpe_wayland.py build/apps/streamhub-wpe --custom-entry --form phone --out "$out/custom"
python3 -B tests/wpe_wayland.py build/apps/streamhub-wpe --custom-entry --custom-reopens 12 --out "$out/custom-tv"
python3 -B tests/provider_wayland.py build/apps --form tv --refocus-cycles 24 --out "$out/refocus"
python3 -B tests/provider_wayland.py build/apps --form tv --leave-cycles 2 --out "$out/departures"
```

To exercise the installed desktop entries themselves, use the following from the checkout on the XPS. The harness gives gtk-launch an isolated registry with just the two shortcuts, their icons and matching binaries. It verifies the focused app ID, executable, title, visual response to a key and process cleanup. Each cycle opens the public YouTube and BBC homepages. The first command can also use `--form phone`, `tablet`, `laptop` or `desktop`. Use the second for repeated launches on a shared disposable profile.

```bash
python3 -B tests/provider_wayland.py "$HOME/.local/bin" --desktop-entries --form tv \
    --render-node /dev/dri/renderD128 --out "$out/entries"
python3 -B tests/provider_wayland.py "$HOME/.local/bin" --desktop-entries --form tv \
    --render-node /dev/dri/renderD128 --launch-cycles 10 --out "$out/repeat"
```

For repeated app switching, live Quickshell checks and public category returns, follow the [performance test commands](provider-performance.md#reproduce).

On an x86-64 Wayland machine with more than 2.5 GiB of RAM and H.264 decoding through `vaapi-copy`, check that the menu timing adjustment applies only to the current file. This isolated test uses FFmpeg to generate silent 720p clips, opens 60, 25 and 60 fps in the same player, checks the decoder, then verifies that the original lead time returns after the 25 fps file.

```bash
bin/test-headless timing --build build/apps --render-node /dev/dri/renderD128 --out "$out/timing"
```

To measure the playback menu without network or account access, use a generated H.264 and AAC clip on the 60 Hz test display. This requires FFmpeg with libx264, a render node and the private PipeWire setup below. Each run opens and closes the menu fourteen times. The test requires video frames and audio-clock position to keep advancing, at least 95% of the expected frame rate, and complete drop counters. `controls.json` includes the key timings, codec, decoder, reported A/V offset when available, and presentation and decoder drops before and after the first counter sample. The timer includes launching wtype and capturing a change to a fixed white patch behind the menu. It does not measure a physical gesture or display scanout. Watch the CPU, drop counts and rendered frame rate as well as the two latencies.

```bash
for rate in 24 25 30 60; do
    python3 -B tests/provider_wayland.py build/apps --form tv --controls-fps "$rate" \
        --render-node /dev/dri/renderD128 --out "$out/controls-$rate"
done
```

For public-video testing on an XPS with the Intel render node, the following additional command requires Python D-Bus. It opens a public Mars landing search, exercises the TV keyboard protocol, samples only numerical player counters, checks three seek pairs, then stops the video and closes the app. Use `--clocked-audio` to start a private PipeWire instance, Pulse compatibility service and WirePlumber policy profile with only a timed virtual sink. The test checks that an uncorked stream reaches that sink. Without this flag it tests the no-output path. Neither mode tests audible sound.

```bash
python3 -B tests/provider_wayland.py build/apps --play-public --height 720 \
    --clocked-audio --render-node /dev/dri/renderD128 --out "$out/live"
```

To check repeated starts and returns, use the test receiver with a private compositor. The test traverses the first row, checks that playback advances and returns to the same card each time. It records the actual stream height and memory after every stop. Leave out `--require-height` because results may offer different resolutions.

```bash
python3 -B tests/provider_wayland.py build/apps --form tv --play-public --play-cycles 10 \
    --receiver ../omarchy-tv-remote/build/host/test-link --clocked-audio --height 720 \
    --render-node /dev/dri/renderD128 --out "$out/repeated"
```

The playback tests use a private 1280 × 720 display at 60 Hz by default. `--display-height 1080` selects 1920 × 1080 at 60 Hz. The harness checks the mode, player window and screenshot dimensions. `--height` separately sets the local clip height or the public quality limit. Use `--require-height` for public playback to reject a lower rendition. To test downscaling, use `--height 1080 --display-height 720`.

When both counters are available, the test reports the presentation and decoder drops seen by the first mpv sample and the increases since that sample. It uses the time of the asynchronous property requests. A reset or missing counter prevents this comparison. A confirmed media open failure reports the HTTP status class or a known refusal code even if the remote is still waiting for the player. HTTP warnings alone do not establish a failed open.

For an extended run, choose a result at least 25 seconds longer than the test. Duration matching requires ImageMagick and Tesseract. The harness checks the first two rows, confirms focus and compares the selected duration with the player's duration. Public search results and available tracks can change. Inspect the saved results screenshot to confirm the title and check `estimated-vf-fps` in `metrics.json` for the actual source rate. The `motion` search targets a 60 fps upload and `orbit` looks for long Earth views. The test records display and decoder counters, cache waits, per-thread CPU, available DRM engine counters and save timings. Media addresses and raw mpv diagnostics stay out of the report.

```bash
python3 -B tests/provider_wayland.py build/apps --play-public --height 720 --require-height \
    --match-duration 2:11:44 --sustain-seconds 1800 --clocked-audio \
    --render-node /dev/dri/renderD128 --out "$out/public-30m"
python3 -B tests/provider_wayland.py build/apps --controls-fps 60 --height 1080 --display-height 1080 \
    --render-node /dev/dri/renderD128 --out "$out/controls-1080p60"
python3 -B tests/provider_wayland.py build/apps --play-public --height 1080 --display-height 1080 \
    --require-height --public-sample motion --match-duration 10:35 --observe-seconds 45 \
    --clocked-audio --render-node /dev/dri/renderD128 --out "$out/public-motion"
python3 -B tests/provider_wayland.py build/apps --play-public --height 1080 --display-height 1080 \
    --require-height --public-sample orbit --match-duration 59:04 --sustain-seconds 1800 \
    --clocked-audio --render-node /dev/dri/renderD128 --out "$out/public-1080p30"
python3 -IB tests/codec_matrix.py --build build/apps --repeats 2 \
    --render-node /dev/dri/renderD128 --out "$out/codecs"
```

For browser tests, point `web` at the staged or installed helper with working media plugins. The recovery fixture checks a stalled first load, retry, stalled page resources during playback and repeated remote key events. It requires a free loopback port 8096, GStreamer tools, ffmpeg and xkbcli. Run `./build-native host` in a sibling checkout of [Omarchy TV Remote](https://github.com/tcballard/omarchy-tv-remote) to build both trusted test programs. `--receiver` with `build/host/test-link` routes v2 frames through the shared controller bridge and its sibling `native-session` with fake SSH, private Wayland, a private bus and pipe-backed Linux key events. Use `native-session` directly to isolate the TV side. Never pass the installed receiver. The key-selection checks capture the requested actions. The TV fixture also checks delivery of a trusted Down event with matching `key` and `code`, reorders a programme list while returning through history and verifies visible focus and the next Right press. Use `--receiver` for the physical keycode check. The masked text check sends real input to the isolated window. The optional landing check requires `xkbcli`, visits a public site in a disposable profile, sends only navigation keys by default and saves private screenshots. The native receiver test maps the verified Linux input frame onto the temporary Wayland seat with a US keymap. This keeps `KeyboardEvent.code` consistent with the arrow key. Synthetic key names alone can make Plex appear unresponsive. Inspect the captures to check actual rendering. A visible browser window does not establish consent, account access or programme playback.

```bash
web="$HOME/.local/bin/streamhub-wpe"
receiver=../omarchy-tv-remote/build/host/test-link
python3 -B tests/wpe_wayland.py "$web" --form tv --recovery --receiver "$receiver" --out "$out/web"
python3 -B tests/wpe_wayland.py "$web" --form tv --retry-after-commit --receiver "$receiver" --out "$out/retry"
python3 -B tests/wpe_landing.py "$web" iplayer --form phone --out "$out/public-phone" \
    --render-node /dev/dri/renderD128
```

For a dedicated audio focus check, run the following with the same helper. This uses generated clips with and without sound, a private MPRIS peer and the loopback site.

```bash
python3 -B tests/wpe_wayland.py "$web" --form tv --audio-focus
```

For slower sites, use `--settle-seconds 38` to delay the first resource sample. Use `--walk` for a supervised TV session. Inspect `03-settled.png` first, then enter one navigation key per line, such as `Right`, `Down`, `Up` or `Return`. Inspect the next `browse-NN.png` before activating an item. The `shot` command takes a fresh capture. On iPlayer, `search` enters the fixed query “Planet Earth” through the paired receiver when a recognized search field has focus. Do not enter credentials or change consent. Type `done` to follow history back and close. A run stores only control flags and a search-focus boolean alongside the normal window metrics and private screenshots.

```bash
python3 -B tests/wpe_landing.py "$web" iplayer --form tv --walk --receiver "$receiver" \
    --render-node /dev/dri/renderD128 --out "$out/bbc-search"
```

To measure the paired receiver locally, use the following from the project checkout with a trusted receiver and a populated anonymous home feed. The test sends 60 horizontal moves and checks 20 row boundaries on a private 1280 × 720 display. It measures from writing a protocol command to observing the expected focus border with grim. The harness checks the receiver’s actual Linux key frames, then uses wtype to reproduce those keys in a private compositor. Wi-Fi, phone gestures, physical displays and speaker output are outside the measurement.

```bash
receiver=../omarchy-tv-remote/build/host/test-link
python3 -B tests/provider_wayland.py "$HOME/.local/bin" --form tv --receiver "$receiver" \
    --render-node /dev/dri/renderD128 --out "$out/navigation"
```

To verify web and native playback together, choose a public result long enough for the full test and a directory containing both executables and the matching browser plugins. The test starts one native playback session, opens an isolated Jellyfin fixture once per cycle and checks both playback positions, the paused state and subprocess cleanup. It needs exclusive use of loopback port 8096. The web video is a synthetic H.264 clip. With `--receiver`, keyboard submission, stale grants, directional keys, Select, pause, ten-second forward and reverse jumps, resume and reconnect pass through the paired receiver protocol. The optional `--end-check` seeks near the end, dismisses Up Next with Back when applicable, waits beyond the countdown and checks the visible result focus.

```bash
python3 -B tests/provider_wayland.py "$HOME/.local/bin" --form tv --play-public \
    --height 720 --require-height --match-duration 3:09 --clocked-audio \
    --render-node /dev/dri/renderD128 --switch-web --cycles 10 --receiver "$receiver" \
    --end-check --observe-seconds 14 --out "$out/handoffs"
```

For an XPS endurance run, first generate the local test clips with `../orchard-dev/orch dev fixtures`. Select the correct render node for that host. The loopback video test measures process CPU, PSS, resident memory, frame counts and available per-client DRM counters. It never controls Orchard or switches system audio.

```bash
bin/test-headless bench --youtube --seconds 1805 --threads --build "$HOME/.local/bin" \
    --clip "$HOME/.local/state/orch-dev/720.mp4" --render-node /dev/dri/renderD128 --out "$out/long"
bin/test-headless cycles --build build/apps --render-node /dev/dri/renderD128 --cycles 40 --out "$out/cycles"
bin/test-headless cycles --build build/apps --render-node /dev/dri/renderD128 --cycles 40 \
    --system-allocator --out "$out/allocator-control"
python3 -IB tests/cache_budget.py --build "$HOME/.local/bin" --render-node /dev/dri/renderD128 \
    --out "$out/continuous" --seconds 1805
```

The first check loops the original short clip. The second uses ffmpeg to concatenate the local test pattern into a single temporary 720p30 video longer than the run. This keeps the decoder and cache alive across the full measurement. It checks the reported rewind packets against the desktop limit with a two MiB allowance for packet rounding. For a quicker regression check, omit `--seconds` on the second command to run for 225 seconds.
