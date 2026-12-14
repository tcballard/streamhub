# StreamHub provider validation · 14 December 2026

These results describe the first separate provider release. See the [follow-up measurements](provider-performance.md) for the current launcher, public feed cache and staged receiver.

**YouTube (StreamHub)** and **BBC iPlayer** are installed on the Omarchy XPS. Both open directly. The combined StreamHub app remains available. All twelve launchers are packaged. No new service runs in the background. The Apple TV HD was offline for this work. Its ARM bundle, dock integration and matching remote update are staged. [Build, tests, installation and rollback](provider-apps.md).

## Launch and idle cost on the XPS

| Measurement | Previous combined app | Installed YouTube |
|---|---:|---:|
| First process to first frame | 1,967 ms | 1,173 ms |
| Median of nine subsequent launches | 1,128 ms | 660 ms |
| Median idle proportional memory (PSS) | 233.8 MiB | 153.1 MiB |
| Median idle resident memory (RSS) | 334.7 MiB | 235.7 MiB |
| Threads at idle | 36 | 14 |
| CPU over six idle seconds | 0.0% | 0.0% |

The direct path reduced repeat launch time by 42% and idle PSS by 35%. Ten processes per path launched and exited in the same 1280 × 720 software EGL harness with an empty profile and network refresh suppressed. Times end at the first buffer swap. File caches remained intact for the first launch. Feed readiness, cold boot and the A8 remain unmeasured. Load on the laptop varied. Starting directly avoids Qt WebEngine. Starting the combined app first may retain its browser engine when switching views.

### Launching from desktop entries

A second test used gtk-launch with the installed desktop files, icons and executables in a private registry. Each entry mapped one focused window, accepted input and closed with no sampled processes left. YouTube used one process. BBC used eight. These are single observations from the XPS with Intel graphics, network access and a fresh disposable profile for each layout. They include launcher and compositor overhead and measure window mapping, before the public feed or web page finishes loading.

| Linux layout | Dimensions | YouTube | BBC iPlayer |
|---|---:|---:|---:|
| Phone | 375 × 667 | 1,141 ms | 1,743 ms |
| Tablet | 768 × 1024 | 1,082 ms | 1,680 ms |
| TV | 1280 × 720 | 1,092 ms | 1,620 ms |
| Laptop | 1366 × 768 | 1,093 ms | 1,684 ms |
| Desktop | 1920 × 1080 | 1,135 ms | 1,733 ms |

In a separate 1280 × 720 run, both installed shortcuts launched and exited ten times each on one disposable profile. Each run alternated providers. Each of the 20 windows rendered content, responded to a key and closed, with zero sampled survivors. Build and endurance work overlapped some samples.

| Installed shortcut | First map | Median of nine repeats | Repeat range | Repeats under one second | Aggregate PSS after loading |
|---|---:|---:|---:|---:|---:|
| YouTube | 1,409 ms | 982 ms | 921–1,250 ms | 6 of 9 | 85.7–94.4 MiB |
| BBC iPlayer | 1,898 ms | 986 ms | 658–1,314 ms | 7 of 9 | 292.7–303.4 MiB |

Both medians met the warm launch target. Five individual repeats took longer than a second. Each timing includes the launcher and a window probe polled every 50 ms. The PSS samples cover the visible process tree after three seconds for YouTube or eight for BBC. They use different graphics and content from the software EGL baseline above.

The launch and endurance measurements use the build immediately before the final QML adjustment to the search hint. The final update keeps that hint inside the field while typing and hides it for composition or entered text. It leaves the player, browser and networking code unchanged. The new release passed a separate five-layout Wayland check and a Qt regression for focus, text entry, deletion and submission.

## Playback and memory

The XPS played the same public NASA video twice through native anonymous YouTube search. Both runs used Intel i915, H.264 at 720p, mpv VA-API copy and a private clocked PipeWire sink. Audio reached that virtual sink. No physical speaker or HDMI path was measured.

| YouTube measurement | Before limiting reads | With 45 seconds ahead |
|---|---:|---:|
| Playback position at end of sample | 1,819.25 s | 1,816.31 s |
| Frames reported | 54,522 | 54,434 |
| Selection to first video frame | 905 ms | 695 ms |
| Average frame rate | 29.97 fps | 29.97 fps |
| Peak sampled RSS | 647 MiB | 398 MiB |
| Buffered ahead at last sample | 1,277.56 s | 45.01 s |
| Mean CPU as a share of one core | 24.7% | 24.9% |
| Presentation / decoder drops | 2 / 0 | 2 / 0 |

The forward limit reduced peak RSS by 249 MiB (38.5%). The tuned run had no observed cache waits. Peak sampled PSS was 312.4 MiB. The two busiest threads were Qt rendering at 9.85% and mpv core at 9.61% of one core. Intel per-client render and video counters averaged 3.78% and 2.38%. These figures exclude other applications and display composition.

The public comparison predates the final rewind, watch-history and audio changes. A matched local test used one continuous 720p30 video for 375 seconds per setting and kept the 45-second forward limit. Preventing the rewind cache from borrowing unused space reduced peak rewind packets from 46.45 to 11.96 MiB, total packets from 59.94 to 25.47 MiB and peak RSS from 279 to 244 MiB. Both averaged 30 fps with four presentation drops and zero decoder drops.

The final continuous local 720p30 run on the XPS lasted 1804.155 seconds and averaged 30 fps with 2 presentation drops, 0 decoder drops and 0 stalled samples. The first frame appeared in 445 ms. Peak RSS was 249 MiB. Rewind packets peaked at 11.95 MiB and all cached packets at 25.46 MiB. This used a generated video and Intel VA-API copy.

The installed build also played two synthetic 720p30 samples each of H.264, VP9 and AV1. All six used VA-API copy on Intel, sustained 30.00 fps and had zero decoder drops and zero stalled samples. The comparison used the same generated pattern with separate encodings. Short runs and small differences in CPU do not establish a preferred codec on other devices.

| Codec | First frame, two runs | CPU, one core | Peak RSS | Presentation drops |
|---|---:|---:|---:|---:|
| H.264 | 374 / 376 ms | 21 / 23% | 219 / 220 MiB | 3 / 2 |
| VP9 | 381 / 306 ms | 18 / 25% | 211 / 210 MiB | 1 / 2 |
| AV1 | 373 / 379 ms | 22 / 25% | 211 / 212 MiB | 2 / 3 |

Short public samples opened at 360p, 480p, 720p and 1080p on Intel. A 720p60 sample had ten presentation drops. Prefer 720p30 as a starting point for low-memory devices. Physical A8 decoding and thermal limits require measurement. Selection can change at open, recovery or explicit quality changes. Continuous adaptive switching remains unavailable.

The native client uses InnerTube and libmpv. A later request for the long public video returned HTTP 403. The app now reports the refusal and selects Back without automatically reopening the refused stream. A different public video played successfully. With a separate audio request, a missing track produces a visible warning while video continues. Local HTTP fixtures verified both errors, preserving the saved position after a failed quality switch, and a valid audio track.

## Services and controls

- **YouTube** played a public 720p25 video after a search through the staged receiver on the installed build. Video appeared 400 ms after selection. The initial sample had one presentation drop, no decoder drops and no cache waits. Pause, three ten-second forward and reverse pairs and resume passed. Playback continued through a receiver reconnect. Back dismissed Up Next at the end. A screen capture confirmed focus on the same result after the countdown expired. The synthetic player also ran ten start/stop cycles.
- **Provider switching** passed ten cycles between the public video and a local H.264 web player. Native playback paused when the web player took audio focus and resumed only on request. The native process kept 39 threads and used 159–162 MiB PSS. All eight sampled web processes exited each time.
- **BBC iPlayer** mapped fullscreen in 2.08 seconds on the signed-out navigation run. A separate check on the installed helper took 1.78 seconds to map and closed with zero windows or sampled child processes left. These times measure window creation. Programme readiness takes longer. A receiver-driven search for “Planet Earth” reached the results, programme, episode and sign-in screen. Four Menu actions returned through history and closed the provider. Consent remained unchanged. Programme playback, DRM and account features remain unverified.
- **WPE** displayed public pages for Netflix, Prime Video, Disney+, Max, Apple TV, Twitch, Paramount+, ITVX and Plex. Plex needed a longer settle time. Including BBC, the ten separate public landing tests used eight processes each and 273–687 MiB aggregate PSS in early samples. They exited without observed survivors. These results establish page rendering and cleanup only. Jellyfin used a loopback fixture. No private server or subscription was used.
- **Remote navigation** passed 60 moves across four cards and 20 edge checks. The real receiver read local commands over stdin, with wtype replacing the hardware key injector. Time to capture the correct focus border on the private 1280 × 720 display was 35.17 ms median, 38.44 ms p95 and 41.47 ms maximum. This includes the test capture and excludes network and physical display latency.
- **Keyboard and playback controls** used the staged receiver on a private bus. Tests covered search grants, Unicode, punctuation, deletion, masking, stale requests, media state and repeat suppression. The private harness supplies the foreground window. It cannot establish real Wi-Fi timing or physical swipe behaviour. A silent web preview no longer pauses native playback. A single unmuted web video with audio does. Cross-origin or ambiguous web players can still require site controls.

## Compatibility

| Omarchy target | Observed | Still unverified |
|---|---|---|
| iPhone | Compact, portrait and landscape Linux layouts, touch controls and Wayland switching | Real touch and rotation, battery, speed and Wi-Fi remote |
| iPad | Portrait and landscape Linux layouts, touch controls and Wayland switching | Physical device and audio/video paths |
| Apple TV HD | 1280 × 720 layout, focus and playback fixtures, ARM launch and null-output decode in QEMU | Pinned Orchard installation, dock, A8, PowerVR, HDMI, Bluetooth, Siri Remote and phone round trip |
| XPS laptop | Installed launchers, Intel video, virtual audio, keyboard, process handoff | Audible sync and physical audio routing |
| Desktop | 1920 × 1080 private Wayland layout on the XPS | Other GPUs and multiple displays |

The j42d profile retains the six PowerVR rendering and decoder safeguards. Nothing here establishes accelerated decoding on the Apple TV. The launch and input targets must still be measured on the TV itself.

## Regression evidence

- A clean Release build from the source archive passed all five CTest groups and reproduced the installed hub, standalone YouTube and WPE binaries byte for byte on this XPS. The source archive preserves subsecond Qt resource timestamps. The ten playback cases skipped by the ordinary UI run ran separately in the EGL suite with zero failures. The UI and playback logs reported 14 and 12 passes including setup and teardown. Twenty local Qt key-to-swap samples measured 14.07 ms median and 14.62 ms p95. They exclude Wi-Fi, remote hardware and the display.
- All five private Wayland layouts switched between native YouTube and the hub with one owner. A separate run refocused 24 times. The browser fixture exercised loading failure and retry, stalled resources, session handoff, controls, audio focus and cleanup.
- Fourteen paired deployment tests, 20 dock tests, 53 remote Python tests and 33 Qt checks passed. Two additional dock tests require optional recovered hardware files and were skipped. The staged clients and receiver have matching manifests. The live remote installations and pairings stayed in place.
- The stock TV dock clipped the desktop YouTube label with eight tiles. The TV now displays YouTube while keeping the original desktop name and custom labels. Qt tests used the actual launcher name and verified all tile labels, focus, activation and geometry on the base and regenerated Today layouts. Five additional checks passed using the saved Home plugin with auxiliary shell files from the local checkout. A previously generated Today overlay cannot serve as its own base.
- The actual two-entry and twelve-entry ARM bundles passed scratch installation against a matching pair of ARM binaries. The test supplied only the installer architecture locally. It verified mismatched-build rejection, idempotent installation, detection of the two default streaming tiles, custom pin preservation and complete launcher rollback. Eleven TV profile tests and the simulated TV Check interface at three sizes passed.
- The physical 30-minute TV test, peripheral checks, real disconnect recovery and the complete sofa workflow remain open. Keep the live Orchard disk connection intact throughout a hardware session.
