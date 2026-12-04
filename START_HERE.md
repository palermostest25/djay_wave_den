# START HERE: finish djay Wave on this Windows PC, alone, to a finished release

You are Claude Code running on the owner's Windows PC (called "Gaming"). djay Pro is installed here, the owner's library
and a USB stick with a Rekordbox export are here. The owner can't be bothered to test every round: **work on your own,
test every change on this PC yourself (run it, look at it with screenshots, read the log), and keep going until it is
right. Do not stop to ask questions unless something truly blocks you. Hand over only a finished, released build.**

Read `CLAUDE.md` and `HANDOVER.md` first (rules, what is known about djay). This file is the task.

## What djay Wave is

A touch deck screen and browser for Algoriddim djay Pro 6 (Windows), the same idea as the owner's **Rekordbox Wave**
(palermostest25/rkbx_wave_den, "perfect", the reference; **never change that repo**, read it for patterns: clone it
read-only). The owner plays djay from a **controller**; Wave only *shows* what djay is doing and lets them *browse and
load*. **No on-screen transport buttons** (the owner removed them: "the whole premise is a controller drives the software").
Qt 6 C++ app in `app/`, Windows is the priority platform (Windows 11 now, an IoT Enterprise appliance later; the Mac
is for debugging only, never install anything on the owner's Mac).

## What the owner wants (their words, in order of importance)

1. "Perfectly aligned with the djay waveforms, otherwise I'll just use Rekordbox." Tempo changes seamless, accurate to
   djay's when jogging in and when tempo or key change. "In djay Pro 6 the waveform has been updated significantly, so I
   want this to reflect those changes." They want **djay's proper waveforms**: RGB colour waveform, sections coloured
   (Intro, Buildup, Drop, Breakdown...), key and tempo changes shown.
2. The browser must work: pick **USB sticks** (Rekordbox export) and the Rekordbox collection as sources, djay's own
   library, search, and LOAD a track onto a deck. A tap must select/open; it "barely anything works" on their last test.
3. It must look and behave like Rekordbox Wave in quality. They are furious about untested releases. Test everything.
4. Beatport/streamed tracks, loops, master tempo, a djay window inside Wave: "if feasible right now, attempt".
   Streamed tracks have no file; show what you can (the live level) and say what you could not do.
5. Full releases only (never pre-release), auto-update and installer must work (see CLAUDE.md for the release steps).

## What exists (v1.2.1 is released; nothing has ever been verified on this PC)

- `app/` Wave. `app/src/core/` osc, TSAF, djay library reader, `.djayMetadata` reader (macOS plist; Windows ones are
  encrypted `DJMD`), `rekordbox.{h,cpp}` (read-only Rekordbox master.db + USB exportLibrary.db, SQLCipher),
  `analyse.cpp` (Wave's own waveform from the audio file). `app/src/ui/` canvas (deck lanes + info bar), browser
  (tiles: TRACK, PLAYLIST, ARTIST, KEY, HISTORY, REKORDBOX, USB, SEARCH), settings.
- `native/djay_bridge/bridge.cpp`: a DLL Wave injects into `djayApp.exe` (djay is a Microsoft Store app on a libobjc2
  runtime). It reads the four decks and sends JSON lines on the named pipe `\\.\pipe\djay_wave_state` (state ~33/s, plus an
  `analysis` line per song: section list with names, vocal/kick regions, tempo and key over time), and takes commands on
  `\\.\pipe\djay_wave_cmd` (`play N`, `pause N`, `seek N sec`, `sync N 0|1`, `load N path`, `loop N a b`, `loopoff N`).
  Proven on a GitHub Windows runner with free djay (probe results on the `probe-bridge-results` branch). Wave's client:
  `app/src/host/bridge.cpp` (extracts the DLL from its own resources to `%ProgramData%\DjayWave`, grants app packages
  read access with icacls, injects with CreateRemoteThread/LoadLibraryW). **Never run on a real PC yet.**
- Direct ObjC facts (from probes): `ARAudioController sharedInstance` -> `turntable1..4` -> `turntable` (a `Turntable`).
  `setIsPlaying:`, `setStartPosition:tripsMuteUntilCue:`, `setSyncMode:` work from any thread. The controller-style
  `ARMidiTurntable` button actions do nothing. Loading: `ARFileTrack initWithURL:` + `ARSongLoader sharedInstance
  loadTrack:onTurntable:undoable:userInfo:` posted to the main window thread. `Turntable song` -> `Song`
  (`songStructure.songSegments` with `startTime/endTime/type/energy` and a name in `description`,
  `songVocalSegments`, `songKickDrumSegments`, `currentBpmAtPosition:`, `currentKeyIndexAtPosition:`).
  Class dump of the whole runtime: branch `probe-bridge-results` (first commit's `out/methods.txt`, `classes.txt`).
- Screen-copy waveform: `Settings > DJAY > Show djay's waveform` copies pixels of djay's own waveform strips
  (`app/src/host/capture.cpp`, PrintWindow works on djay: verified on the runner). Default strip positions are a guess
  for a side-by-side two-deck layout. **This is the way to get djay-exact waveforms** unless you find djay's decrypted data
  in memory (classes: `DJWaveformConvertedColors`, `DJWaveformBufferFetcher`, `ATCAnalysisFileManager
  loadAnalysisForTrackPath:error:`, `DJWaveformBuffer`; unexplored). Consider also auto-detecting the strips and
  tracking djay's layout (2 decks, 4 decks, horizontal/vertical), and alignment with the playhead.
- Unit tests: `app/tests/` (core_tests, app_tests; app_tests can save a window screenshot with `WAVE_TEST_SHOT=path`).

## Known problems to investigate first on this PC

1. The owner's last photo showed the browser (Playlists) listing only "USB: VIAQUS" as a folder: djay's own library was
   probably not found, and Rekordbox is not installed. v1.2.1 gives USB/Rekordbox their own tiles and a status line at
   the bottom of the browser ("djay: ... · Rekordbox: ... · USB: ..."). Check what really is where on this PC
   (`%USERPROFILE%\Music\djay\...`, OneDrive-redirected Music, the stick's `PIONEER\rekordbox\exportLibrary.db`).
   Verify that the USB's playlists and "All tracks" really list, and that LOAD works for a USB track.
2. Does the bridge inject on a real PC with PRO, as a normal user? Does Wave's status say "djay connected · direct
   link"? Check `%ProgramData%\DjayWave`, the Wave log (`%APPDATA%\djay_wave`), and `%TEMP%\djay_wave_bridge.log` (the
   DLL's log, inside djay's package's virtual temp).
3. Are Wave's deck lanes aligned with djay's playhead while jogging and while the tempo changes? Wave's own waveform
   follows `playback/time` from the bridge/OSC; measure against what djay shows (screenshots of both).
4. The screen-copy strips: calibrate the defaults for this PC's djay layout, then make it robust (auto-detect if you can).
5. Anything else that looks wrong on screen. Rekordbox Wave is the quality bar.

## How to work

- Build locally if you can (Visual Studio Build Tools + Qt 6.8 + CMake + Ninja; see `.github/workflows/build.yml` for the
  vcpkg triplet used) **or** push a branch and let GitHub Actions build the Windows exe, then download it from the
  workflow run/release. Local tests: `cmake -S app -B app-build -G Ninja && cmake --build app-build &&
  ctest --test-dir app-build` (set `QT_QPA_PLATFORM=offscreen` on Linux).
- Look at things for real: take screenshots of the screen (PowerShell + System.Drawing CopyFromScreen) of djay and Wave
  side by side and compare. Keep each fix verified before moving on. Add unit tests where the logic is testable.
- The bridge DLL is `native/djay_bridge/bridge.cpp`; the probe workflow (`.github/workflows/probe-bridge.yml`,
  `probe/bridge.ps1`) runs it on a GitHub Windows runner; use it to test bridge changes without disturbing the PC.
- Commit with clear messages, open a PR, merge into `main`. Release: bump `project(DjayWave VERSION ...)` in
  `app/CMakeLists.txt`, run the workflow "Test and build djay Wave" with `release_tag` (e.g. `v1.3.0`), check it, then
  run it again with `publish_tag` to publish as the latest **full** release (never a pre-release).
  GitHub access: this PC needs `gh auth login` (or a token in your git credential manager) as the repo owner
  (`palermostest25`); ask the owner once if it is not signed in.

## Definition of done (then tell the owner, in a few plain lines)

A published full release (installer and portable exe) that you have run on this PC with djay PRO: decks follow djay
live, waveforms (djay's own via screen-copy at least, aligned) look right and stay aligned through tempo changes and
jogging, section/key/tempo markers show, the browser lists djay's library, Rekordbox and the USB stick and LOADs a track
onto a deck, updates work. List honestly what is still not done or could not be tested. Keep the final message short.

Owner's style: short, plain messages. No jargon. Never claim something works unless you ran it here and saw it.
