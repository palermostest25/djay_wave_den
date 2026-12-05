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

**Read START_HERE.md for the task.** v1.4.0 adds KEYBOARD over djay and the BEATPORT/SPOTIFY buttons (bridge command
`source`: djay's `CMQMediaLibraryController showMediaSourceWithIdentifier:`, then `presentLibrary` and
`setLibraryExpanded:` on its delegate), and drops the screen-copy waveform. Streaming was only tried signed out (30 s
Beatport previews); djay's window animates only while it is painted, so a PrintWindow picture can look unchanged.
Since v1.3.x: the bridge in djay (decks, djay's own waveforms, loading, the controller's
browse controls), Rekordbox and USB sticks in the browser, sections/tempo/key markers.

- Everything the bridge does with djay's objects runs on djay's main thread (`onDjay` in `native/djay_bridge/bridge.cpp`).
- The controller was only tested with a simulated Pioneer DDJ-FLX10 (djay's own packet processor fed bytes), not hardware.
- `crash.log` in Wave's log folder names the module+offset and call chain of a crash.
- Not looked at yet: Beatport in Wave's own browser.
