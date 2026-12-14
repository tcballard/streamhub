# StreamHub on Apple TV HD · 13 December 2026

> These early measurements were made on an x86-64 host and under emulation. See the [provider results](provider-validation.md) for later tests.

## Baseline

The initial comparison used a development tree based on commit `9a28c50`. The tests below could not measure the Apple TV display, live services or physical input path.

The baseline Qt suite had 27 passes including setup and teardown, and two failures binding local Hyprland test sockets. The dictation stub test passed. The local ARM bundle ran under QEMU cortex-a57 with the j42d SDK. It rejected TV voice options and decoded 30 frames each at 480p, 720p and 1080p to null output. This exercise used the existing small ARM mpv options. The installed binary could not be compared. Native YouTube extraction uses C++ InnerTube with mpv's ytdl disabled.


## XPS measurements

All screenshots and timings below come from the XPS using a test-only 1280 × 720 Qt platform plugin, Mesa llvmpipe, libmpv and local synthetic clips. The short comparisons exercise the same small ARM rendering settings in both builds. One run per resolution cannot establish a lasting speed improvement. CPU is total process use as a percentage of one logical CPU.

| H.264 clip | First frame before → after | FPS before → after | Observed render drops | Peak RSS before → after | Mean CPU before → after |
|---|---:|---:|---:|---:|---:|
| 480p | 478 → 390 ms | 30.01 → 30.00 | 2 → 1 | 274 → 266 MiB | 308 → 307% |
| 720p | 433 → 373 ms | 30.00 → 30.00 | 2 → 1 | 285 → 278 MiB | 318 → 319% |
| 1080p | 514 → 452 ms | 30.00 → 30.00 | 3 → 2 | 315 → 304 MiB | 341 → 341% |

Each short run sampled about 15 seconds, with no observed decoder drops or stalled frame counts. The intermediate 720p endurance build rendered 54,058 frames over 1,804.33 seconds at 29.97 fps. Peak RSS was 284 MiB. Five-minute median RSS readings were 280, 281, 282, 283, 284 and 284 MiB. The final drop counter alone reported zero because mpv resets it at loop boundaries. Accumulating the sampled counters gives at least four render drops and zero observed decoder drops. The earlier baseline endurance attempt was interrupted after about two minutes. Software decoding was in use throughout.

Ten initial app starts measured 781 ms to the first swap on the first run and 473 ms median for the remaining nine. No caches were forcibly flushed. The revised UI measured 14.1 ms median and 14.5 ms p95 from local Qt directional events to the next swap across 20 changes with pixel differences. A separate remote dispatch fixture delayed a metadata lookup by 150 ms. Moving the lookup off the input loop reduced median dispatch from 150.73 to 1.10 ms in five trials. Neither measurement includes wireless transport or a physical display.

## Compatibility and outstanding checks

| Area | Verified on XPS or emulated ARM | Still needs the TV |
|---|---|---|
| App and dock | Source dock entry and resume route, real Qt UI with isolated data, 20 navigation sequences | Installed paths, cold and warm launch, actual Home and task switching |
| Playback | Ten starts and stops, 20 seeks, pause and resume, speed, progress restoration, captions, media error recovery and EOF | PowerVR rendering, hardware decoding, driver errors, audio, thermal load and sustained A8 pacing |
| YouTube | Simulated responses, Unicode search, timeout, Retry and category controls | Public internet extraction, real thumbnails, stream selection, buffering and captions |
| WPE | Helper lifecycle including ten launch and cleanup cycles, private URL transfer and command line checks | Consent, search, login, codecs, GStreamer, DRM and playback on every site |
| Controllers | Fixture-based phone and desktop protocol, gesture, reconnect, search and synthetic Siri HID tests | Real iPhone/XPS links, physical swipes, Siri sleep, MX Master, Pairing state and PipeWire sinks |
| Codecs | QEMU Cortex-A57 ARM64 null-output decode of H.264, VP9 and AV1 at 360p and 720p, plus H.264 at 480p and 1080p | Native cost per codec and practical resolution |

The checkout enables YouTube, Netflix, Prime Video, Disney+, Max and BBC iPlayer by default. Apple TV+, Twitch, Paramount+, ITVX, Plex and Jellyfin are also in the catalog. Enabled providers depend on the user's installed profile. No service page or restricted content has been marked as passing. Existing ARM options and the user's playback height override remain in place.

## Follow-up tests · 14 December

This local TV build passed all four CTest targets. The Qt application suite had 37 passes and two mock compositor skips. The software UI suite had nine passes and six EGL-only skips, all six exercised separately under EGL. Thirteen WPE checks passed. Local EGL UI and playback each finished without failures. The 20 local key changes measured 14.0 ms median and 15.9 ms p95. The last ten-start series before the final shelf changes measured 1026 ms first and 599 ms median across the other nine. Phone and desktop remote suites passed 41 Python and 30 Qt checks including stale QML compatibility. Native device gestures, session bus integration and physical audio remain untested.

Changes include recoverable search and playback errors, low-cost TV menus, focus restoration, readable long titles and resume times, playback controls, caption handling and provider cleanup. Invalid service addresses can be corrected without retyping the name. The saved address checks reject credential keys in fragment routes. Audio queries are coalesced, dummy sinks filtered and child processes reaped on exit. The ARM package passed its file manifest, ARM64 QEMU smoke checks and binary markers for PowerVR options, WPE identity and the remote protocol. No power, display, Bluetooth, pairing or service settings were changed.

### Reproduce on the XPS

Use the existing j42d SDK, synthetic clips and offscreen Qt dependencies. Run from the StreamHub checkout.

```bash
cd ~/Projects/omarchy-streaming
export BUILD_JOBS=3
bin/test -V
cmake -S tests/headless -B build/headless -G Ninja
cmake --build build/headless -j3
cmake -S . -B build/tv -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_DISABLE_FIND_PACKAGE_Qt6WebEngineQuick=ON -DSTREAMHUB_TEST_SMALL_ARM=ON
cmake --build build/tv -j3
out=$(mktemp -d)
for test in ui playback launch idle bench; do bin/test-headless "$test" --out "$out"; done
bin/test-headless bench --seconds 1805 --out "$out"
bin/build arm
bin/test-codecs
cd ../orchard-dev
./test-install && ./test-orch && ./test-voice-local && ./test-streamhub-tv
CARGO_NET_OFFLINE=true ./orch dev package
cd ../n61-omarchy/shell-plugins/io.github.tcballard.tvremote
tests/run-offline
```

### Deployment follow-up

The earlier paired rollback and no-op issues have regression coverage in the sibling Orchard Dev checkout. The [current installation and rollback guide](provider-apps.md#orchard-and-tv-deployment) supersedes the earlier deployment instructions. The [host test report](provider-validation.md) separates local tests from physical hardware checks. Capture a fresh baseline on the connected, verified board before deploying. Keep the existing Siri daemon, pairing files and Bluetooth settings in place.
