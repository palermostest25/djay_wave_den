# AGENTS.md: working on djay Wave

For any coding agent (Claude Code, Codex, Gemini, Cursor, a person). Read this first. It says what the project is, the
rules that matter, how to build, run and test it, how it is put together, and how to release it. `CLAUDE.md` is a short
version of the rules; `HANDOVER.md` holds what is known about djay and the state of each release; `README.md` is the
user guide; `research/FINDINGS.md` has the protocol notes. `START_HERE.md` is the original brief and is out of date
(it describes v1.2.1): use it for the owner's goals, not for the state of the code.

## What this is

**djay Wave** is a touch deck screen and browser for **Algoriddim djay Pro 6 on Windows**. djay stays the audio engine
and a DJ controller plays it; Wave only **shows** what djay is doing (waveforms, deck details) and lets the DJ **browse
and load** tracks. It is the sibling of the owner's Rekordbox Wave (`palermostest25/rkbx_wave_den`), which is the quality
bar and the reference for patterns.

- Qt 6.8 (Widgets) C++17 app, MSVC on Windows. Windows is the priority platform. macOS is not supported (djay is
  sandboxed there: nothing can be injected); a Mac is only for debugging the core. Linux builds only run the tests in CI.
- It runs on a tablet (a Surface class device) on **Windows IoT Enterprise**, on a "DJ" account whose shell is Wave
  (`djay Wave.exe --appliance --desktop`), with a Pioneer DDJ-FLX10. Touch is the input; the controller's browse knob
  also drives the browser.
- The owner wants: djay's own waveforms perfectly aligned with djay's playhead (the main point), a browser that works
  (djay library, Rekordbox collection, USB sticks, search, LOAD to a deck), and polish equal to Rekordbox Wave.

## Rules (do not break these)

1. **No on-screen transport buttons** (play, cue, sync...). The premise is that the controller drives djay. Wave shows,
   browses and loads.
2. **No screen-copy waveform** (cropping djay's window). It was removed on purpose; the bridge reads djay's own waveform.
3. **Never change `palermostest25/rkbx_wave_den`.** Read it (clone read-only) for patterns only.
4. **Never install anything on the owner's Mac.** Windows is the target.
5. **Full releases only, never a pre-release.** The updater reads the latest full release.
6. **Work directly on `main`.** The owner does not want other branches or pull requests: commit to `main` and push, so
   the owner can test from `main`.
   Releases of finished, checked work are published without asking the owner.
7. **Never claim something works unless you ran it and saw it.** Say plainly what was not tested (real hardware, Windows
   IoT, the tablet's touch, a real sleep and wake). The owner is angry about untested releases.
8. **Do not put secrets in the repo.** It is public. No tokens, keys, personal paths or emails in code, docs or commit
   messages.
9. UI text is short, plain English with no jargon; button labels are UPPERCASE. Messages to the owner are short and plain.

## Repository map

```
app/                      the Wave application (CMake project, version in app/CMakeLists.txt)
  src/core/               no widgets: OSC, TSAF + djay library reader, Rekordbox reader, audio analysis,
                          waveform pictures, timeline, settings, keys (idle.h = the idle/sleep decision)
  src/host/               djay on this computer: bridge (injection + pipes), djay (start/stop/load), midi (controller),
                          power (sleep, restart, shut down), brightness
  src/app/                receiver thread, session (what the screen shows), updater, install, diagnostics, dj_account, gig
  src/ui/                 canvas (deck lanes), browser, mainwindow, settings_page, setup_guide, widgets, artwork
  src/main.cpp            command line, startup
  resources/              icons, manifest, dj-account.ps1 (embedded, run elevated by `--dj-account`)
  tests/                  core_tests.cpp, app_tests.cpp, data/ (a real djay library, an OSC capture)
  third_party/sqlcipher/  SQLite amalgamation (used without a key) for Rekordbox's databases
  vcpkg.json, triplets/   Windows static Qt build for CI
native/djay_bridge/       bridge.cpp: the DLL injected into djayApp.exe (plus small test programs)
installer/windows/        DjayWave.iss (Inno Setup installer); Make-DjayWaveBox.ps1 (makes a computer a djay Wave box:
                          cleans earlier attempts, DJ account, Shell Launcher or sign-in start, autologon; -Check,
                          -DryRun, -Undo; released beside the exe, tested by test-box.yml on GitHub's Windows machine)
probe/                    experiments that run djay on a GitHub Windows runner (probe workflows; results are each
                          run's artifact, older ones in the tags probe-results-2026-12-04, probe-bridge-results-2026-12-05)
research/                 FINDINGS.md (OSC and library notes), osc-capture-mac.jsonl
.github/workflows/        build.yml (tests, build, release), test-box.yml (the box script for real), probe-*.yml
```

CMake notes: `wavecore` (core code) lists its sources **explicitly** in `app/CMakeLists.txt`: add new `src/core` files
there. `waveapp` globs `src/host`, `src/app` and `src/ui` (`CONFIGURE_DEPENDS`). Windows libraries are linked in the
`waveapp` target line (`user32 ... powrprof dxva2`); add a library there if you use a new Win32 API.

## Build and test

Windows, local (Visual Studio 2022 Build Tools with the C++ workload, Qt 6.8, CMake, Ninja):

```powershell
cmake -S app -B app-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<Qt dir>
cmake --build app-build
windeployqt --no-translations --no-compiler-runtime "app-build\djay Wave.exe"
ctest --test-dir app-build --output-on-failure --timeout 300
```

Run these from a shell where `vcvars64.bat` has been called. The owner's PC has a wrapper (`tools\build.cmd [test]`
beside the repo, not in it) that does exactly the above.

Linux or macOS (core and window tests only): `QT_QPA_PLATFORM=offscreen ctest --test-dir app-build --output-on-failure`.

Two test programs: `core_tests` (OSC, TSAF, library, analysis, keys, idle rest) and `app_tests` (the window, browser,
canvas, covers, settings; `WAVE_TEST_SHOT=path` saves a window screenshot). **Add a test for any logic that can be
tested**, and run `ctest` before every commit. CI builds the Windows exe, runs the tests, and also installs, starts and
uninstalls the installer.

## Running and debugging

Command line: `--demo` (fake decks), `--analyse <file>` (Wave's own analysis of a track), `--appliance` (fill the screen;
X offers power choices), `--desktop` (also start Explorer behind Wave), `--config <file>` (a settings file to use),
`--dj-account` (elevated set-up of the DJ account).

Environment variables (for testing): `DJAY_WAVE_CONFIG_DIR` (another settings folder), `DJAY_WAVE_LIBRARY` (another djay
library, a copy), `DJAY_WAVE_METADATA`, `DJAY_WAVE_STICK_ROOT` and `DJAY_WAVE_NO_STICKS` (a stand-in for a Rekordbox
USB stick, or none), `DJAY_WAVE_NO_DJAY` (run without djay), `DJAY_WAVE_VIRTUAL_MIDI` (a controller map, for tests),
**`DJAY_WAVE_NO_SLEEP`** (never actually sleep: **always set it when testing idle behaviour on a machine you use**).

Logs: `%APPDATA%\djay_wave\logs\wave.log` (and `crash.log` after a crash, with the module and call chain). The bridge DLL
logs to `djay_wave_bridge.log` in djay's package temp. Look at the log after every manual test.

Checking the UI for real (do this; the owner can't be asked to test every round): run the app, take screenshots with
PowerShell (`System.Drawing` `CopyFromScreen`), read them, and compare with djay's own window. Drive controls with UI
Automation or real clicks (the screen may be scaled: check the DPI before computing click coordinates). Qt widgets can
also be grabbed directly (`widget->grab().save(path)`) when a screen capture misses a window.

Leave the machine as you found it: close Wave properly (`CloseMainWindow`), restore any Windows setting you changed
(for example the touch keyboard's auto-invoke), and do not leave test settings in the real config.

## How it works

### The bridge (the heart of it)

djay Pro on Windows is a Microsoft Store app built on an Objective-C runtime (libobjc2). Wave **injects
`djay_bridge.dll` into `djayApp.exe`** (`app/src/host/bridge.cpp`: extracts the DLL from Wave's resources to
`%ProgramData%\DjayWave`, grants app packages read access with `icacls`, injects with `CreateRemoteThread` +
`LoadLibraryW`). The DLL looks classes up by name (more robust across djay updates than offsets) and:

- sends **state lines** (JSON, about 33 a second) on `\\.\pipe\djay_wave_state` for the four decks, and an `analysis`
  line per song (sections with names, vocal and kick regions, tempo and key over time, djay's waveform colours);
- takes **commands** on `\\.\pipe\djay_wave_cmd`: `load N PATH`, `play N`, `pause N`, `seek N SECONDS`, `sync N 0|1`,
  `loop N A B`, `loopoff N`, `source ...` (open a streaming service's library in djay);
- also forwards the controller's MIDI to Wave while Wave is in front (the browse knob, push, BACK, VIEW, LOAD).

**Everything the bridge does with djay's objects must run on djay's main thread** (`onDjay` in `bridge.cpp`).
`setIsPlaying:`, `setStartPosition:tripsMuteUntilCue:` and `setSyncMode:` work from any thread; loading goes through
`ARFileTrack initWithURL:` + `ARSongLoader loadTrack:onTurntable:...` posted to the main thread. Useful objects:
`ARAudioController sharedInstance` > `turntable1..4` > `Turntable` > `song` (`songStructure.songSegments`, `currentBpmAtPosition:`,
`currentKeyIndexAtPosition:`); lamps are `syncButtonState`, `isSyncMaster`, `isKeyMatched`. `HANDOVER.md` has the detail.
A djay update can break the bridge until Wave is updated: the README says which djay version it was made against.

If the bridge can't connect, Wave falls back to djay's OSC output (`core/osc`, needs djay PRO), which has less in it.

### Data flow

`receiver` thread (pipe or OSC) > `session` (the four decks' state, flags, playing, order, library handle) >
`canvas` (waveform lanes and deck panels) and `browser`. `MainWindow` ties them together (top bar, chips, power menu,
black screen, controller events, watch tick that also runs the idle logic).

- **Library**: `core/djaylib` reads djay's `MediaLibrary.db` (YapDatabase in TSAF records: `core/tsaf`). `core/rekordbox`
  reads Rekordbox's `master.db` and USB `exportLibrary.db` read-only (SQLCipher). Tracks played from Rekordbox or a stick
  are not in djay's own library tables. Title ID = MD5 of `lower(title) TAB lower(artist) TAB whole seconds`
  (`core/djaymeta`). djay's Windows analysis files are encrypted: do not rely on them; use the bridge.
- **Browser** (`ui/browser.cpp`, `BrowserPage`): tiles TRACK, PLAYLIST, ARTIST, KEY, HISTORY, REKORDBOX, USB, SEARCH, plus
  BEATPORT and SPOTIFY (these open djay on that service). Views are `tracks/playlists/artists/keys/history/sources`.
  The USB tile always lists the sticks (ids start `rbu`, end `root`); Rekordbox's collection root is `rbc:root`. A list
  shows `list_`, tracks show `table_`; `step()`, `enter()`, `goBack()` are what the controller calls.
- **Controller** (`host/midi`): browse map rows are matched by name (`browseAction`), with a DDJ default; `Kind::Press`
  enters a folder or loads, `Load` also opens a folder, `Back` goes up, `View` toggles the browser.
- **Warnings** are a toolbar chip (`showBanner`, `openChip`), not a banner.
- **Sleep** (`core/idle.h` + `MainWindow::rest()`): the screen is held awake only while a deck plays or someone is
  active; after `sleep_minutes` (default 15) of nothing it warns for 30 s, blacks the screen, then calls
  `host::power::sleep()`. **On Modern Standby machines (Surface) a sleep request hibernates, so `sleep()` only turns the
  screen off there**; computers with S3 are suspended. djay's open audio keeps Windows from idling to sleep, which is
  why Wave does it itself.
- **Wi-Fi** (`core/wifi`: security, password rules, the WLAN profile XML, list order, a demo backend;
  `host/wifi`: Windows' Native Wifi, wlanapi; `ui/wifi_page`): the toolbar icon polls every 10 s off the GUI thread; the
  page scans when shown. A join with a new password writes a profile for all users (falling back to this user's own),
  waits for Windows' connection notification, and deletes the profile again if it failed. `--demo` uses the demo backend.
  Windows 11 24H2 answers ERROR_ACCESS_DENIED to the network list unless the app may use location: then the page shows
  the saved networks and ALLOW LOCATION (HKCU ConsentStore\location and its NonPackaged value); the box script allows it
  machine-wide.
- **Brightness** (`host/brightness`): backlight through WMI (COM, on one worker thread, latest value wins, so the slider
  is smooth) or DDC/CI, else Wave's own dimmer (`dim` setting).
- **Stepping away** (`MainWindow::stepAway`/`backToWave`): Wave off the top (minimised for the desktop), Explorer started
  in appliance mode, and a topmost BACK TO WAVE button at the top of the screen; Wave's activation hides it.
- **Covers** (`ui/artwork`): read from the audio files' tags (ID3, FLAC, AIFF/WAV), Windows thumbnail as a fallback.
- **Windows IoT / DJ account** (`app/resources/dj-account.ps1`, `app/dj_account.*`): switches the Shell Launcher shell.
  QUIT TO DESKTOP relies on exit code 0 doing nothing (`CustomReturnCodes`). Only tried against pretend cmdlets so far.
- **Popups** opened from an always-on-top Wave must be made topmost too (`popupOnTop`), and `setOnTop` must not
  re-raise Wave over an open popup.

## Conventions

- Match the surrounding code. Comments say **why** (the djay quirk, the Windows behaviour), not what.
- Keep logic that can be tested in `core/` or in a small testable function, and add a test.
- Qt widgets must only be touched on the GUI thread; slow work (library reads, artwork, brightness) runs off it.
- djay does not close while decks play: anything that closes or restarts djay must refuse while a deck plays.
- Never run a real sleep, shut down, sign out or restart on a machine you are using to develop; use
  `DJAY_WAVE_NO_SLEEP` and test the decision logic instead.
- Line endings: files are normal text in git (LF); Windows checkouts may show CRLF. Do not reformat whole files.

## Release procedure

1. Work on `main` (pull first). Commit with a clear message.
2. Bump `project(DjayWave VERSION x.y.z ...)` in `app/CMakeLists.txt` and add a line to **State of the app** in
   `HANDOVER.md` (newest first). Update `README.md` if users see a change.
3. Run the tests, then push `main`.
4. Run the workflow **Test and build djay Wave** (`.github/workflows/build.yml`) on `main`:
   `gh workflow run build.yml --ref main -f release_tag=vX.Y.Z` (builds and drafts the release), watch it, then
   `gh workflow run build.yml --ref main -f publish_tag=vX.Y.Z` (publishes it as the latest full release).
   Check `gh api repos/palermostest25/djay_wave_den/releases/latest --jq .tag_name`.
5. If a job fails on infrastructure (the "Decode audio with Media Foundation" step installs ffmpeg with Chocolatey and
   sometimes fails), `gh run rerun <id> --failed`. If it is a real failure, fix it; never publish a red build.
6. The release has the installer (`djay-Wave-Setup-Windows-x64.exe`) and the portable exe
   (`djay-Wave-Windows-x64.exe`); Wave's updater downloads the latest full release.

GitHub access: `gh` signed in as the repo owner (`palermostest25`), or a token in the git credential manager. Editing
files under `.github/workflows/` needs the `workflow` scope on the token; without it a push that touches them is refused.

## Known gaps (be honest about these)

- Never run on a real Windows IoT PC: the DJ account switch, Explorer behind Wave, SIGN OUT, djay on a second account.
  The box script's Shell Launcher, Keyboard Filter, boot logo and after-restart parts likewise (GitHub's Windows machine is
  Windows Server: test-box.yml covers the rest of it for real, the simple box included).
- Wi-Fi joining has only run against the demo backend: the wlanapi code compiles in CI but has not joined a real network.
  The location fix (ERROR_ACCESS_DENIED) and the WMI brightness rewrite are likewise compiled, not tried on the Surface.
- BACK TO WAVE has only run offscreen in the tests, not over a real Microsoft Store window.
- Real sleep and wake on the tablet; the real backlight path (WMI) on the Surface.
- The controller was tested with a simulated DDJ-FLX10 (djay's own packet processor fed bytes), not the hardware.
- Streaming (Beatport, Spotify) was only tried signed out (30 second previews); Wave's browser does not list streamed
  tracks (they are picked in djay).
- Touching a deck's overview only looks at that part of the track; it does not move the deck.
- Removing the macOS `.dmg` from releases needs the `workflow` scope (see above).

## Before you finish

Run the tests, run the app and look at the change, read the log, leave nothing running, and say in a few plain lines
what is fixed, what is not, and what could not be tested.
