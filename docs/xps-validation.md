# Provider startup and playback on the XPS · 15 December 2026

StreamHub creates individual provider icons from **Apps & accounts**. The shortcuts share one native playback owner and a single web profile. They leave no launcher service running. The changes below address switching, starting a closed player, and returning from playback.

These measurements use a Dell XPS, a Core i7-1260P and temporary signed-out profiles. The device was on mains power. Tests used the installed Intel render node in a private 1280 × 720 Sway seat unless stated otherwise. Each test owned its input and D-Bus session. A private PipeWire sink supplied a clock for public playback. The tests provide no evidence about Apple TV frame rates, physical audio output or Wi-Fi latency.

## Switching and navigation

We compared against `3f8c157`. After an activation of the already focused app, deliberately switching away caused the old window to reclaim focus 16 times in 24 trials. The new Wayland display synchronization preserved all 24 departures. It also passed 30 consecutive intentional refocuses. The native integration uses the Qt public display API even without the optional idle protocol. Updating an existing surface’s application ID on a Hub-to-YouTube switch still needs the private Qt window interface and xdg-shell headers.

| Measurement | Earlier | Updated |
|---|---:|---:|
| Immediate Hub shortcut to captured window, median of 8 | 36.52 ms | 35.38 ms |
| Longest immediate Hub return in that set | 103.86 ms | 42.29 ms |
| Custom shortcut command exit, median of 24 | 61.53 ms | 7.38 ms |
| Custom shortcut to captured episode, median of 24 | 123.10 ms | 63.96 ms |

Hub command exit and visible return are timed separately from launch. The Hub probe samples a corner of the screen while the launcher runs. The custom app check waits for process exit, checks focus and reads a full frame from the compositor. It verifies the episode colour, browser process and page visit count. The custom launcher rechecks a private settings file, the current enabled flag and the address digest before contacting the running owner. No address is present in the desktop command.

The native test controller used a private compositor adapter. In the installed build, 60 local receiver movements across public YouTube cards took a median of **35.02 ms** between issuing a direction and capturing the new focus border. The 95th percentile was 36.97 ms and the maximum was 41.03 ms. Another 20 boundary inputs kept the selected card. Twelve category returns took a median of 69.13 ms and peaked at 87.28 ms. An earlier run saw a 107.22 ms category return. Physical gestures, network and display scanout would add time.

In a private Quickshell instance using the Omarchy TV Home lookup and launch functions, we activated each running provider five times. Select to changed frame took a median of 32.17 ms for YouTube and 33.09 ms for iPlayer. The slowest was 51.22 ms. The same windows also survived twelve switches each through the desktop registry. That path exceeded the 100 ms target, with median times of 138.46 ms and 131.87 ms respectively.

## Starting a closed app

The final installed shortcuts went through a temporary desktop registry with `gtk-launch`. Each test timed the command through the first focused fullscreen window with the right identity, then checked visible input and process cleanup. The first run started in a new profile. Host file caches were left alone. These times exclude waiting for search results, a complete website or video frames.

| App | First map | Nine restarts, median | Slowest restart | Restarts under 1 s | Median PSS |
|---|---:|---:|---:|---:|---:|
| StreamHub | 809 ms | 808 ms | 810 ms | 9/9 | 118 MiB |
| YouTube | 758 ms | 704 ms | 759 ms | 9/9 | 105 MiB |
| BBC iPlayer | 1,509 ms | 759 ms | 1,140 ms | 8/9 | 299 MiB |

All 30 launches responded to input, and no sampled process survived exit. The PSS sample includes child processes after three seconds for native windows or eight seconds for WPE. Concurrent work matters. With builds and playback tests running, earlier median restarts were 1,192 ms for StreamHub, 1,085 ms for YouTube and 984 ms for iPlayer. The quiet run above kept the other benchmarks stopped.

## Creating the interface

Five pairs of fresh profiles per app alternated build order. Tests measured process start to first Qt buffer swap on the isolated software EGL test platform, with the network disabled. The two builds differed in embedded QML bytecode. First-launch medians fell from 1,203 to 974 ms for the Hub and from 1,276 to 1,048 ms for YouTube. Repeat medians went from 680 to 712 ms and 732 to 683 ms respectively. The improvement is specific to a fresh profile. The bytecode costs about 0.6 MiB of file size per native executable. ARM uses one shared executable.

## Memory between videos

During 40 starts of the same local H.264 clip, the test waited for at least one second of progress, stopped the player, checked that the Qt player had been destroyed, and sampled memory after a second on the grid. It took another sample after 30 seconds idle. This is proportional set size (PSS) from Linux `smaps_rollup`. GPU buffer residency is recorded separately and can overlap PSS.

The four consecutive runs of the same test binary used the default glibc allocator, a two-arena limit twice and then the default again. Settled PSS was **344.0, 140.2, 151.7 and 148.7 MiB** in that order. The median interval from the previous idle sample to one second of playback ranged from 1,148 to 1,170 ms. Other default runs settled at 182.5 and 314.9 MiB. The worst case improved in these samples. The large spread makes a fixed savings claim unreliable.

In two ten-video sequences across four public results, median PSS back on the grid fell from 163.7 to 126.1 MiB and the peak from 183.3 to 144.5 MiB. Median first-frame time increased from 342 to 406 ms in this network-dependent comparison. The cap applies to each native player process on glibc. Explicit arena settings take precedence. No system allocator setting changes.

## Browser recovery and input

Selecting a programme that failed after a successful landing could leave a manual Retry pending indefinitely. The regression fixture now checks the 20-second deadline, a second Select during the stall, and recovery at the programme. A re-ordered results page restores the original item, keeps its focus ring inside the viewport and scrolling row, and advances to the next item with one press.

Directional tests cover the desktop and compact app manager, sign-in choices and custom setup. A held Select cannot advance through a field and save, or confirm removal. Back dismisses one dialog at a time. Leaving setup cancels the pending address prompt. Tests use fictitious services in temporary homes.

## Playback

Two half-hour checks used different inputs. A local H.264 control on the earlier installation ran for 1,804 seconds at 720p30. It reported no stalls and no dropped frames. The updated native player streamed a public NASA broadcast in a separate 30-minute test. It used the native YouTube search and player, repeated seeks in both directions, a controller disconnect and reconnect, and pause and resume. Its UI and build packaging received further changes after that test.

| XPS media test | First frame | Frame rate | Presentation drops | Decoder drops |
|---|---:|---:|---:|---:|
| Local H.264 at 720p | 393 ms | 30.00 | 0 | 0 |
| Public H.264 at 720p | 701 ms | 29.97 | 3 | 0 |

The public run reported 54,465 frames. All three drops had already occurred by the first counter sample. There were no further drops, cache waits or stalled position samples. Median buffered duration was 45 seconds. Median PSS was 186 MiB with a peak of 210 MiB. The busiest sampled threads were Qt Quick rendering and mpv’s core, about 9% of one CPU each. The player used Intel `vaapi-copy`, with process DRM counters averaging 3.24% render and 2.06% video engine time. This is host-specific.

Separate short public checks delivered H.264 at 360p, 480p, 720p and 1080p. An initial 480p control attempt timed out and the repeat passed. Ten switches between YouTube and a generated local web video preserved the native owner and paused background audio. All sampled web workers exited. The browser probe checked that both red and blue frames actually appeared, that the paused picture stayed on screen when moved to a different view, and that resume advanced the clock. A software-only WPE run had lost the paused frame intermittently. When Mesa software rendering is explicitly requested, the helper disables the GStreamer GL sink unless the user selected its behaviour. Hardware sessions keep their existing graphics path.

The public web checks used disposable, signed-out profiles. BBC iPlayer reached the programme sign-in requirement through search. Netflix, Prime Video, Disney+, Max, Apple TV+, Twitch, Paramount+, ITVX and Plex displayed a landing page, consent or account prompt. These observations do not establish access to protected media, audible audio or full player controls. A local server stood in for Jellyfin and a custom app.

## Codec comparison

The same unencrypted 720p30 test pattern was encoded three ways. Each clip ran twice for about 15 seconds in the installed player, reversing the order on the second pass. All six runs reported Intel `vaapi-copy`, active video engine counters, 30 fps, about 23% of one CPU and zero decoder drops or stalls.

| Codec | First frame, runs 1 and 2 | Presentation drops, runs 1 and 2 | Peak RSS across both |
|---|---:|---:|---:|
| H.264 | 264 / 277 ms | 1 / 0 | 216 MiB |
| VP9 | 271 / 267 ms | 1 / 0 | 206 MiB |
| AV1 | 288 / 270 ms | 0 / 0 | 209 MiB |

This test did not distinguish a clear winner on the XPS. Intel's hardware decoder also masks the cost of software decoding on other platforms. Keep the existing j42d H.264 preference, 720p limit and conservative PowerVR rendering options until the same material can be measured on the board.

## Reproduction

Use the [build and test instructions](provider-apps.md#reproduce-the-checks). The native trials require the isolated EGL test platform and a local 720p H.264 fixture. Build with `STREAMHUB_PRECOMPILE_QML` set to `OFF` and `ON` in separate CMake build directories to compare first swaps. Use `bin/test-headless launch` for each build and a new profile for each cold comparison. For allocator comparisons alternate the default cycles command with `--system-allocator`. The environment override `MALLOC_ARENA_MAX` takes precedence in the actual player as well.

The remote tests below use a trusted local build of the [shared controller](https://github.com/tcballard/omarchy-tv-remote). The custom app fixture requires exclusive loopback port 8096. The public playback check uses a changing signed-out search result. It cannot be treated as a deterministic offline test.

```bash
out=$(mktemp -d)
bin="$HOME/.local/bin"
receiver=../omarchy-tv-remote/build/host/test-link
node=/dev/dri/renderD128
python3 -B tests/provider_wayland.py "$bin" --form tv --render-node "$node" \
  --desktop-entries --launch-cycles 10 --out "$out/providers"
python3 -B tests/provider_wayland.py "$bin" --form tv --render-node "$node" \
  --desktop-entries --hub-only --launch-cycles 10 --out "$out/hub-start"
python3 -B tests/provider_wayland.py "$bin" --form tv --render-node "$node" \
  --desktop-entries --hub-only --reopen-cycles 8 --out "$out/hub"
python3 -B tests/wpe_wayland.py "$bin/streamhub-wpe" --form tv --render-node "$node" \
  --receiver "$receiver" --custom-entry --custom-reopens 24 --out "$out/custom"
python3 -B tests/provider_wayland.py "$bin" --form tv --render-node "$node" \
  --receiver "$receiver" --play-public --clocked-audio --height 720 \
  --play-cycles 10 --out "$out/cycles"
```
