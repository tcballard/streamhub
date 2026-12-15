# StreamHub provider performance · 14 December 2026

The [15 December follow-up](xps-validation.md) covers rapid refocusing, leaving a window immediately after launch, custom shortcuts and half-hour playback. The results below describe the earlier build.

The XPS now raises an existing YouTube window without loading another Qt and mpv process. The median launch command took **12.09 ms**, down from **246.57 ms**. The staged TV receiver identified the foreground app in **0.40 ms**, down from **17.62 ms**. Those gains apply to individual operations. Starting a closed app, switching through the desktop registry and playing a video each have different costs.

The Apple TV HD was offline. All times below come from the XPS. [Build, install, test and roll back](provider-apps.md) · [Earlier measurements and compatibility](provider-validation.md)

## Hub startup and memory

The combined StreamHub launcher now uses `streamhub-open --hub`. On a private 1280 × 720 Sway display with Intel rendering on the XPS, the Hub used **one process instead of four** before opening an embedded page. The change delays Qt WebEngine profile creation until the first embedded page. Published WPE apps and native YouTube do not need that profile. The ARM TV build already omits Qt WebEngine.

Three launches per version used fresh signed-out profiles. Three seconds after the window appeared, total proportional memory across the app and its children was 196–198 MiB with immediate profile creation and 102–107 MiB with lazy creation. Median PSS fell from **198 MiB to 106 MiB**. The two final focus-test builds mapped a new window in 426 and 429 ms. Mapping excludes feed completion, and system file caches were warm. A loopback page test verified no Qt WebEngine workers before opening the page, two visible page loads, the persistent profile and worker cleanup.

Each row below compares 12 alternating pairs of direct and shortcut commands against the same running Hub. The settled test waits 180 ms after leaving the workspace, before starting the clock. The rapid test sends the new request immediately after confirming an empty workspace. The capture includes the launch command, refocusing and observing a changed part of the screen. No physical remote or panel was involved.

| Hub action | Direct median | Shortcut median | Shortcut maximum |
|---|---:|---:|---:|
| Settled command exit | 103.33 ms | 7.62 ms | 11.78 ms |
| Settled launcher CPU | 100.97 ms | 6.36 ms | 10.61 ms |
| Settled captured frame | 112.24 ms | 27.92 ms | 36.97 ms |
| Rapid launcher CPU | 100.00 ms | 4.15 ms | 4.65 ms |
| Rapid captured frame | 112.52 ms | 108.72 ms | 110.83 ms |

The shortcut saved over 10× in launcher CPU time. Settled visual return was about 4× faster. **Rapid return still exceeded 100 ms.** When a launch arrives before Wayland reports that the window lost focus, the app now handles that event immediately within the existing grace period. Earlier rapid shortcut runs could take about 200 ms. The same owner survived all reopens and exited after the test.

```bash
out=$(mktemp -d)
for delay in 0 180; do
    python3 -B tests/provider_wayland.py "$HOME/.local/bin" --form tv \
        --desktop-entries --hub-only --render-node /dev/dri/renderD128 \
        --reopen-cycles 12 --reopen-settle-ms "$delay" --out "$out/hub-$delay"
done
```

## Reopening an existing app

The comparison uses a private 1280 × 720 Sway display, Intel rendering, an isolated D-Bus session, disposable signed-out profiles and the real desktop files. Times are in milliseconds. The ratio divides the previous median by the new median. The 95th percentile uses the nearest rank. Small sample sizes limit precision.

| Path | Samples per version | Old median | New median | Ratio | Old p95 | New p95 |
|---|---:|---:|---:|---:|---:|---:|
| YouTube desktop focus | 32 | 391.493 | 116.255 | 3.37× | 413.051 | 125.853 |
| YouTube desktop frame | 32 | 412.950 | 137.503 | 3.00× | 433.452 | 152.578 |
| YouTube launcher exit | 16 | 246.570 | 12.093 | 20.39× | 356.827 | 16.086 |
| YouTube launcher CPU | 16 | 240.192 | 10.622 | 22.61× | 349.785 | 14.143 |
| YouTube frame after launcher exit | 16 | 274.042 | 37.209 | 7.36× | 379.632 | 40.664 |
| iPlayer desktop focus | 32 | 152.166 | 113.064 | 1.35× | 169.361 | 126.006 |
| iPlayer desktop frame | 32 | 174.190 | 134.367 | 1.30× | 189.799 | 142.406 |
| iPlayer launcher exit | 16 | 63.007 | 7.769 | 8.11× | 79.778 | 10.203 |
| iPlayer launcher CPU | 16 | 61.491 | 6.969 | 8.82× | 77.488 | 9.240 |
| iPlayer frame after launcher exit | 16 | 88.781 | 35.331 | 2.51× | 108.530 | 44.440 |
| Foreground lookup | 60 | 17.623 | 0.404 | 43.64× | 19.644 | 1.034 |

**Desktop switches.** Both apps stayed open on separate workspaces. Each run alternated the two desktop entries with `gtk-launch`, 16 switches per app. Four runs used the previous version, the update twice and the previous version again. The test checked the focused app, an actual change in the top-left 256 × 128 pixels captured by grim, the original process ID and worker cleanup. The clock runs from command invocation to focus or frame observation. It includes launcher, compositor and observation costs. The monitor can refresh later. Both desktop frame medians exceed the 100 ms target.

**Launcher costs.** With one running owner on the updated build, 16 interleaved pairs invoked the old executable directly and the new `streamhub-open` shortcut command. Alternating which came first isolates the command change. The launcher CPU figure covers only the child command. In this test the harness waits for command exit before checking focus and the frame. It excludes `gtk-launch`. The launcher takes 27,200 bytes on this XPS and leaves no service running. On a miss it replaces itself with the matching player. The native player also avoids a 90 ms delay when its window is already known to be inactive.

**Omarchy Home.** When Home finds a matching window it activates that window directly. Its path can skip both launcher commands. A private Quickshell instance used the checkout's actual Home window lookup and launch functions, a temporary keyboard layer and two real app windows. All ten Return key presses restored the requested window and kept the same process. Median key command to captured frame was **33.00 ms** with a maximum of **50.32 ms**. The fixture supplies the selected desktop entry and lock and panel responses. It does not measure travel through the dock, the physical screen or labwc on j42d.

**Receiver.** The previous receiver invoked the shell client twice per foreground check. The update uses bounded local socket requests, verifies the runtime, socket and peer, and queries lock and foreground state afresh. The Home fixture measured 30 checks per provider and version after one warm-up each, with the old shell client compiled from the Omarchy A checkout. Both providers were identified correctly. The receiver withheld the app identity during simulated lock and recovered on unlock. Ordinary direction keys already took a shorter route. Phone gestures, Wi-Fi and SSH are outside these timings.

## Browsing and playback

- In six paired offline runs, 120 rapid returns across six warmed public categories went from 120 mock requests and 120 cache rewrites to zero of each. The number of result model updates fell from 240 to 120. Signed-out results are reusable for 30 seconds from a successful response. Explicit refresh and Retry remain available. Starting a new process still refreshes the feed. Searches and account feeds never enter this cache.
- The median call returning the first cached rows fell from 36.01 to 1.49 **microseconds**. Both builds could already display cached rows. The larger benefit is avoiding redundant work. The synthetic cold category median rose from 3.06 to 3.55 ms. There is no evidence of a tenfold speedup for new content.
- Twelve returns between public Trending and Tech showed the expected first card and focus with no file rewrite. Median command to captured state was 74.59 ms, maximum 107.14 ms. Sixty local right and left commands moved exactly one card, with 20 additional row boundary checks. The median was 35.72 ms and p95 was 39.89 ms. The protocol harness adapts the foreground and keyboard interfaces to the private compositor.
- Public H.264 720p25 reached the first frame in 406 ms on the XPS with Intel `vaapi-copy`. Over the first ten seconds the player reported one presentation drop, zero decoder drops and no cache waits. The test covered pause and resume, three forward and reverse seek pairs, reconnect without a duplicate pause, end of video and focus on return. A private PipeWire sink provided an audio clock.
- BBC iPlayer rendered its signed-out home and cookie choices. No consent selection or login was necessary. A separate local WPE fixture exercised playback, remote keys, a 20-second timeout, retry, uninterrupted playback during a failed replacement and cleanup. Protected programme playback and audible output remain unverified.

## Starting a closed app

Ten launches per app alternated through the real desktop entries at TV resolution. Each app showed content, responded to a key and exited without sampled survivors. First means the first process on a disposable profile with system file caches intact. The window probe polls at 50 ms intervals. Content readiness comes later.

| App | First focused window | Next nine, median | Range of repeats | Under one second | Median process tree PSS |
|---|---:|---:|---:|---:|---:|
| YouTube | 1,255 ms | 970 ms | 807–1,540 ms | 7/9 | 100.4 MiB |
| BBC iPlayer | 1,960 ms | 922 ms | 814–1,297 ms | 8/9 | 294.7 MiB |

Memory samples were taken three seconds after YouTube mapped and eight seconds after iPlayer mapped. The [earlier run](provider-validation.md#launching-from-desktop-entries) had repeat medians of 982 and 986 ms. Content and host load differed. The difference is too small to claim a reliable startup improvement. One additional launch per app at phone, tablet, laptop and desktop dimensions passed the same focus, input and cleanup checks.

## Verification boundary

The five CTest targets passed. Separate EGL runs passed 14 UI and 12 playback checks. Activation tests covered a late native reply without replay, old owners and a same-provider FIFO request without profile release. The remote suite passed 62 Python and 33 Qt checks. Twenty-one dock tests passed and two optional saved-profile cases were skipped. Fourteen paired updater checks used mock guest probes. The ARM64 package passed QEMU launch, layout, D-Bus, FIFO and synthetic 480p, 720p and 1080p null-output decode checks. Both two-entry and twelve-entry ARM packages passed installation and rollback in a temporary home.

The XPS has the two default updated entries. The matching j42d package, remote receiver and clients are staged. Device deployment needs the identified USB-rooted Apple TV and its pinned connection. PowerVR stability, A8 performance, real TV interaction, physical iPhone and iPad behaviour, Bluetooth and HDMI audio remain open.

## Reproduce

Use the [test dependencies and installation steps](provider-apps.md#reproduce-the-checks). Run on the same graphics device with the same app versions throughout each set. The previous bin directory must come from a trusted copy of the original separate provider build with its adjacent share and lib directories. The old receiver must be a trusted source file. Set `previous` and `old_receiver` to those paths. The private Home fixture also requires Quickshell, a C compiler and the Omarchy A desktop checkout. Set `OMARCHY_A_DESKTOP` to the absolute path of its desktop directory. All output goes into a fresh private directory.

```bash
(
    set -eu
    umask 077
    : "${previous:?Path to previous provider bin directory}" "${old_receiver:?Path to previous receiver}"
    cd ~/Projects/omarchy-streaming
    out=$(mktemp -d)
    echo "$out"
    current="$HOME/.local/bin"
    # For a current run, compile the host test pair in the public remote checkout.
    (cd ../omarchy-tv-remote && ./build-native host)
    receiver=../omarchy-tv-remote/build/host/test-link
    shell="${OMARCHY_A_DESKTOP:?Path to Omarchy A desktop}"
    seat=(--form tv --render-node /dev/dri/renderD128)
    runner=(python3 -B tests/provider_wayland.py)
    for run in before1 after1 after2 before2; do
        apps=("$current")
        if [[ $run == before* ]]; then apps=("$previous" --previous-entries); fi
        "${runner[@]}" "${apps[@]}" "${seat[@]}" --desktop-entries --switch-entries 16 --out "$out/$run"
    done
    "${runner[@]}" "$current" "${seat[@]}" --desktop-entries --reopen-cycles 16 --out "$out/reopens"
    "${runner[@]}" "$current" "${seat[@]}" --desktop-entries --switch-entries 2 \
        --tv-shell "$shell" --receiver "$receiver" --previous-receiver "$old_receiver" --out "$out/home"
    python3 -IB tests/provider_report.py --before "$out"/before{1,2} --after "$out"/after{1,2} \
        --reopens "$out/reopens" --shell "$out/home"
    "${runner[@]}" "$current" "${seat[@]}" --receiver "$receiver" --category-revisits --out "$out/categories"
    "${runner[@]}" "$current" "${seat[@]}" --receiver "$receiver" --play-public --height 720 \
        --require-height --clocked-audio --end-check --observe-seconds 10 --out "$out/public"
    ctest --test-dir build/apps --output-on-failure
)
```

Use `--launch-cycles 10` from the [entry tests](provider-apps.md#reproduce-the-checks) for closed-app timings. The backend regression `publicCategoryRevisitsAvoidRequestsAndWrites` checks the 120-visit request, write and model counts with an offline test network. Provider responses, availability, test video duration and codec combinations can change.
