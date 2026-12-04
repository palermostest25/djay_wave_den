# djay Wave

An XDJ-AZ style deck screen and touch browser for **Algoriddim djay Pro 6**, the sibling of
[Rekordbox Wave](https://github.com/palermostest25/rkbx_wave_den). djay stays the audio engine and keeps your
controller; Wave is the screen.

## Install (Windows 11)

Download **djay-Wave-Setup-Windows-x64.exe** from the [latest release](https://github.com/palermostest25/djay_wave_den/releases/latest)
and run it. Wave updates itself from then on (UPDATE appears at the top when a new release is out).

Then, once, in djay Pro (PRO subscription): **Settings › OSC**, IP address `127.0.0.1`, port `10000`, press **Start**.

## What it does

- **Decks** (from djay's OSC, about 50 times a second): track, artist, time, BPM and tempo, key, play state, loops and
  djay's song sections (INTRO, BUILDUP, DROP...).
- **Waveforms**: Wave finds each loaded track's file through djay's library and analyses the audio itself (three bands,
  as Rekordbox Wave draws them), cached on disk. Beat grid from djay's bar and beat. Hot cues and the start point from
  djay's library. Streamed tracks (no file) show the level heard so far.
- **Browser**: djay's library (tracks, playlists, artists, keys, history, search). LOAD hands the track to djay, which
  puts it on a deck that isn't playing (djay chooses which).
- **Controller** (Windows): while Wave is in front, djay's browse knob, push, BACK, VIEW and LOAD drive Wave's browser
  instead of djay's. Wave reads them through djay, so there is nothing to set up. Controls djay's own map leaves out can
  be taught to Wave in Settings › Browser. The browser closes once the track is on its deck.
- **USB sticks** (Rekordbox export) can be plugged in at any time.
- Updates, SEND TO GITHUB diagnostics, touch keyboard, booth dimmer, appliance mode (`--appliance`).

## Known limits

- djay sends what is loaded only when it changes: start Wave before loading tracks, or press **Restart** in djay's OSC
  settings.
- djay can't be told to seek or play from outside: touching the overview only looks at that part of the track.

Research notes: [research/FINDINGS.md](research/FINDINGS.md). The app: [app/README.md](app/README.md).
