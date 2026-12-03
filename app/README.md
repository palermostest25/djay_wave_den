# djay Wave in C++

Rekordbox Wave's C++ app (Qt 6 Widgets), with Rekordbox's engine bridge and encrypted library swapped for djay Pro's
OSC output and its library.

## Layout

- `src/core`: no widgets. djay's OSC (`osc`: packets and the four decks they describe), djay's library (`tsaf`: its
  record format; `djaylib`: tracks, playlists, history, hot cues), Wave's own audio analysis (`audio`: Media
  Foundation on Windows, Core Audio on macOS, WAV/AIFF everywhere; `analyse`: three bands at 150 columns a second, cached),
  the waveform pictures (`waveform`), playback timing (`timeline`), settings and keys.
- `src/host`: djay on this computer (`djay`: running, starting, handing it a track), the controller's MIDI (`midi`),
  the computer's power (`power`).
- `src/app`: the OSC receiver thread (`receiver`), what the screen shows (`session`), the updater, INSTALL, diagnostics
  and gig essentials (`gig`).
- `src/ui`: the deck screen (`canvas`), the touch browser (`browser`), Settings, the window, shared widgets.
- `third_party/sqlcipher`: SQLite (SQLCipher's amalgamation, used without a key).

## Build

```sh
cmake -S app -B app-build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build app-build
QT_QPA_PLATFORM=offscreen ctest --test-dir app-build --output-on-failure
"app-build/djay Wave" --demo
"app-build/djay Wave" --analyse some-track.mp3
```

`DJAY_WAVE_LIBRARY` points Wave at another djay library (a copy), `DJAY_WAVE_CONFIG_DIR` at another settings folder.
