# Handover: djay Wave, for the session on the owner's Windows VM

The owner wants djay Wave as good as Rekordbox Wave, usable **without a controller**, with **djay's own RGB waveforms**.
macOS testing was buggy; work now moves to the owner's Windows 11 VM (djay Pro with PRO, shared through Remote Control).
Work there until it is right, testing it yourself (run it, screenshot the screen with PowerShell, read the log), and
release from `main` (CLAUDE.md has the release steps; full releases only).

## What is known

- **OSC** (djay Settings › OSC, PRO only, output only): research/FINDINGS.md, real capture in app/tests/data/osc-capture-mac.jsonl.
  djay sends a deck's song only when it changes: Wave started late needs djay's OSC Restart.
- **Library** `Music\djay\djay Media Library\MediaLibrary.db`: YapDatabase, records in TSAF (app/src/core/tsaf.cpp:
  values then keys; `0x05 N` = the N-th string again). Hot cues: `mediaItemUserData` › `cuePoints` of `ADCCuePoint
  {time, endTime (-1 = none), number 1-8}`. History items carry `deckNumber`.
- **Tracks djay plays from Rekordbox** (its "third-party" source) and from USB sticks are *not* in djay's library tables;
  only their user data and history are. djay reads Rekordbox's own library for them.
- **Title ID** = MD5 of `lower(title) TAB lower(artist) TAB whole seconds` (app/src/core/djaymeta.cpp, tested). OSC gives
  all three, so any loaded track's records and analysis file can be found.
- **djay's analysis files** `<title ID>.djayMetadata`:
  - macOS: `~/Library/Group Containers/VJXTL73S8G.com.algoriddim.userdata/Library/Application Support/Algoriddim/Metadata/<2 chars>/`,
    a binary plist. `waveColorsInfo.compressedNormalRateWaveSamplesColors`: zlib, 2 bytes a column, RGB565
    little-endian, 172.27 columns a second; brightness is the level (silence 0x3186 grey). `deepBeatTrackerInfo`:
    `compressedBeats` (zlib, big-endian float32 seconds), `firstDownBeatIndex`, `bpm`. Read by app/src/core/djaymeta.cpp.
  - Windows: `%LOCALAPPDATA%\Packages\59BEBC1A.djay_e3tqh12mt5rj6\LocalCache\Local\Algoriddim\djay\Metadata\<2 chars>\`,
    **encrypted** (header `DJMD 01 01 PZ`, then high-entropy bytes); keys beside them in `...\djay\.keys\` (`.root.sealed`
    260 bytes, probably DPAPI; `metadata.enc` 77 bytes). Not decoded.
- **Loading**: starting djay (its AUMID `59BEBC1A.djay_e3tqh12mt5rj6!App`) with a file path as its argument loads that
  file on a deck that isn't playing; djay chooses the deck (probe-verified). No way yet to choose the deck.
- **Mac**: djay is sandboxed and hardened: no injection there. The Mac build stays on OSC + the analysis files.

## The plan: a bridge inside djay (Windows), as Rekordbox Wave does inside Rekordbox

djay's Windows binary carries Objective-C type encodings: it runs an Objective-C runtime. A DLL injected into
`djayApp.exe` can look classes and selectors up by name (objc_getClass, class_copyMethodList, sel_registerName,
objc_msgSend from djay's own runtime DLL), which survives djay updates far better than offsets.

1. Probe: inject a test DLL into djay (same user; check djay's process mitigation policy for signature enforcement),
   find its ObjC runtime module and exports, list the classes and methods about decks/turntables/players/library/loading.
2. From the bridge: load a given file on a given deck, play/pause, cue, seek, hot cues, loops, sync, tempo.
3. Read deck state from the bridge (no OSC, no PRO needed) and djay's waveform data from memory (sidesteps the
   encrypted files).
4. Wave's UI: touch control of every deck (Rekordbox Wave has the patterns: seek on the overview, LOAD to a deck), and
   the browser with djay's library, Rekordbox's collection and USB sticks (port Rekordbox Wave's app/src/core/library.cpp
   from palermostest25/rkbx_wave_den; read only, never change that repo).

Rekordbox Wave's bridge (native/win_bridge in rkbx_wave_den) shows how injection, the shared state file and requests
were done there.

## State of the app

**Read START_HERE.md for the task.** Releases are published without asking the owner. v1.7.2: Wave's own Wi-Fi page and all its
location code are gone (the owner's laptop kept location "disabled by an administrator"); the Wi-Fi icon opens Windows'
Wi-Fi settings taken into a Wave page (host/embed, ui/windows_page), so the desktop isn't seen. The PLAYER panel is back
to 1.7.0's look (label and choice rows) with a SET FOR row (ALL or one deck) instead of 1.7.1's rounded sheet, which the
owner disliked. The browser's LOAD buttons no longer sit on a black strip. v1.7.1: the PLAYER panel is its own sheet (ui/player_panel) with ALL
and a tab per deck; the ±range is off the deck; JOG MODE is gone (it set the wrong switch, and the owner doesn't want it). Location: still "disabled by an admin" on the owner's laptop after
1.6.2's FIX LOCATION, so FIX LOCATION now names what blocks it (host/wifi.cpp `locationBlockers`), also sets the location
sensor override (`Sensor\Overrides\{BFA794E4-…}` `SensorPermissionState`, the usual privacy-tool switch), the location
service's start type and Wave's own per-app consent entry, and logs the elevated side to
`%ProgramData%\DjayWave\location-fix.log` (copied into Wave's log). WINDOWS WI-FI (`ms-availablenetworks:`, or
`ms-settings:network-wifi` without the taskbar) needs no location; `wifi_picker` makes the top icon open it. v1.7.0: PLAYER settings as a CDJ-3000 has them: a tap on a deck's title in the info bar opens QUANTIZE (and its beat value), MASTER TEMPO, TEMPO RANGE, BEAT JUMP, SLIP and JOG MODE, set in djay through the bridge (`set N WHAT VALUE`); the deck shows Q, MT, SLIP and its ±range as a CDJ's display does. All verified in djay on the probe machine (probe-bridge.yml, test_client). v1.6.2: location "disabled by an administrator" on the owner's laptop: the box script and Wave now also see and clear the device-policy copies (PolicyManager AllowLocation / LetAppsAccessLocation, the per-account policy, the location service's own switch, and the local Group Policy file's location entries, which Windows would otherwise write back). The WI-FI page's FIX LOCATION does the same from Wave: an elevated PowerShell (`runas`, Windows' administrator prompt; host/wifi.cpp `kFixLocation`). v1.6.1: the WI-FI list
needs location on Windows 11 (ERROR_ACCESS_DENIED otherwise): the page says so, keeps the saved networks, and ALLOW
LOCATION turns it on; the box script allows it machine-wide. Brightness goes through WMI over COM on one thread (was a
PowerShell per change: choppy). DESKTOP / STORE UPDATES step Wave aside with a BACK TO WAVE button on top. v1.6.0: `Make-DjayWaveBox.ps1`
(installer/windows, also a release download): one script that makes a computer a djay Wave box and clears earlier
attempts (tested for real on GitHub's Windows Server machine by test-box.yml; Shell Launcher parts untested); WI-FI page
and toolbar icon (Windows' wlanapi; only run against the demo backend so far); Wave's keyboard has a #+= symbols page;
releases are Windows only (the macOS build is gone). v1.5.8: the USB tile always lists the sticks to choose from; the knob push (and LOAD) opens the highlighted folder, and picks the first row when none is. v1.5.7: brightness button in the top bar (sun): the screen backlight through WMI (Surface, laptops) or DDC/CI (monitors), else it dims the Wave picture like the booth dimmer; popups now open above an always-on-top Wave (they opened behind it). v1.5.6: sleep on Modern Standby machines (Surface) is the screen off, as a legacy sleep request hibernates them (SetSuspendState did: the Surface shut down). v1.5.5: covers from the files (`ui/artwork`), in-key marking, warning chips, black screen. 1.5.4 never published: the workflow's `choco install ffmpeg` failed on the runner. v1.5.4: Wave holds the screen awake only until left alone (`core/idle.h`), and sleeps the PC itself, since djay's open audio keeps Windows from idle sleep; never run on a real sleep. v1.5.3: RESTART DJAY and X > QUIT
TO DESKTOP. djay ignores a close while decks play, so both refuse then; a restarted djay has empty decks. v1.5.1: loop-in highlight
(`Turntable` `loopInPointArmed` and `virtualLoopStart`), Windows' keyboard whenever Wave isn't in front, and the add-on waits
indefinitely for decks. v1.5.0 adds the deck lamps and Loading state, and djay Wave on Rekordbox Wave's DJ account (below). v1.4.0 added KEYBOARD over djay and the BEATPORT/SPOTIFY buttons (bridge command
`source`: djay's `CMQMediaLibraryController showMediaSourceWithIdentifier:`, then `presentLibrary` and
`setLibraryExpanded:` on its delegate), and drops the screen-copy waveform. Streaming was only tried signed out (30 s
Beatport previews); djay's window animates only while it is painted, so a PrintWindow picture can look unchanged.
Since v1.3.x: the bridge in djay (decks, djay's own waveforms, loading, the controller's
browse controls), Rekordbox and USB sticks in the browser, sections/tempo/key markers.

- Player settings (bridge `set`, probe-verified, each read back): `Turntable` `cueQuantize`/`setCueQuantize:` (djay's
  Quantize button), `cueQuantization`/`setCueQuantization:` (a `BeatInterval`, `+[BeatInterval withFloat:]`, its
  `floatValue` in beats), `preservesPitch`/`setPreservesPitch:` (key lock), `slipMode`/`setSlipMode:`,
  `skippingBeatInterval`/`setSkippingBeatInterval:` (beat jump; 0 until first chosen). Not `scratchingMode`: it is not
  the jog wheel's vinyl mode (that is the controller's `ARMidiTurntable jogMode`, unverified; the owner doesn't want it). The tempo range is djay's `ARBPMOptionsUIModel` (`initWithTurntable:`, `tempoSliderRanges` 0.04 0.06 0.08 0.10
  0.16 0.25 0.50 0.75, `setTempoSliderRangeIndex:`): one for every deck. `probe-bridge.yml` with `classes: true` lists
  djay's classes and methods (methods.txt) for finding more.
- Deck lamps: `Turntable` `syncButtonState` (not `syncMode`, which only follows once the deck plays), `isSyncMaster`, `isKeyMatched`. djay has no key sync switch: its controller
  "match key" (`turntableN.matchKey`) shifts the pitch once, and `isKeyMatched` then holds on both matching decks.
- A streaming load: `loading` with `dur` 0, then the song with no analysis for a few seconds, then its waveform.
- Everything the bridge does with djay's objects runs on djay's main thread (`onDjay` in `native/djay_bridge/bridge.cpp`).
- The controller was only tested with a simulated Pioneer DDJ-FLX10 (djay's own packet processor fed bytes), not hardware.
- `crash.log` in Wave's log folder names the module+offset and call chain of a crash.
- Not looked at yet: Beatport in Wave's own browser.

## DJ account (Rekordbox Wave's Windows IoT appliance)

- `app/resources/dj-account.ps1` (embedded; run by `djay Wave.exe --dj-account`, elevated): copies Wave into the DJ
  profile and sets its Shell Launcher shell to `djay Wave.exe --appliance --desktop`; `Back` restores the saved shell
  (HKLM\SOFTWARE\DjayWave\DjAccount). Sets `HideAutoLogonUI` 0 meanwhile.
- djay for a second account: `Add-AppxPackage -RegisterByFamilyName` (no administrator; djay must be closed if it is
  already registered). The guide (`ui/setup_guide.cpp`) does it.
- QUIT TO DESKTOP relies on the shell's exit code 0 doing nothing (set by the script). A Wave that has once run with
  `--appliance --desktop` stores `dj_account` in that account's settings and behaves the same when opened from the desktop.
- Not yet run on Windows IoT: only against pretend cmdlets on Windows 11 Pro. Check there: Shell Launcher switch and
  switch back, Explorer starting behind Wave, SIGN OUT showing the sign-in screen, djay being added and starting
  without a licence error on the DJ account.
