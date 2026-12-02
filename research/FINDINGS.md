# What djay Pro 6 gives a Wave

Measured on 2 December 2026, on djay Pro 6.0.1 for Mac (PRO subscription, 4 decks) and on djay Pro 6.0.2351 for
Windows (free, on a GitHub runner). The capture is in [`osc-capture-mac.jsonl`](osc-capture-mac.jsonl): every
event message from a three-minute test, plus a few of the fast-stream packets.

## OSC output (Settings → OSC)

- **Settings:** IP address and port (the Mac was set to port 10000), with Start, Stop and Restart buttons. The
  status line reads "Sending to IP:port at N messages/second". These are saved as `OSCEnabled`, `OSCSendIPAddress`
  and `OSCSendPort`, and `OSCTransmitWasRunning` restarts the transmission at launch.
- **PRO:** the switch carries a PRO badge (`appFeatures.hasOSC`). The free Windows copy, with OSC switched on in
  its preferences, sent nothing.
- **Output only:** djay has two UDP sockets that send and none that listen, so OSC can't control djay.
- **Packet form:** every packet is an OSC bundle and every value is a float32 or a string.

### Fast stream: about 50 bundles a second

Packets arrive 17–22 ms apart. Each bundle carries all four decks, about 1 KB in all:

| Address | Value |
|---|---|
| `/djay/turntableN/playback/time` | Playhead in **seconds of the track**. It advances at the playback rate (1.00 at 0%, 1.05 with the tempo up), jumps back when a loop wraps, and holds while paused. |
| `/djay/turntableN/playback/bar`, `beat` | Position on the beatgrid |
| `/djay/turntableN/playback/phase`, `barPhase` | 0–1 through the beat and the bar |
| `/djay/mixer/turntableN/meter` | Deck level in dB (−300 when silent) |

### Events: sent when something changes

Each deck has these:

| Address | Example |
|---|---|
| `/djay/turntableN/song/title`, `artist`, `album`, `genre` | "Cadence (Extended Mix)", "MPH", "Refraction", "UK Garage / Bassline" |
| `/djay/turntableN/song/duration` | 213.33 (seconds) |
| `/djay/turntableN/song/bpm`, `key` | 135; key index 0–23 |
| `/djay/turntableN/song/loaded` | 0, then 1 when the track is ready |
| `/djay/turntableN/playback/playing` | 1 / 0 |
| `/djay/turntableN/playback/bpm`, `key` | Current tempo (it streams while the fader moves: 145.02 … 147.30) and current key |
| `/djay/turntableN/playback/segment/type`, `upcomingType` | Song structure: "Intro", "Buildup", "Drop", "Chorus", "Outro" |
| `/djay/turntableN/loop/inTime`, `outTime` | Seconds (`outTime` −1 when there's no loop) |
| `/djay/turntableN/loop/active`, `beats` | 1 / 0; "4" |

The app also defines these, but they weren't seen in the capture: `/djay/mixer/crossfader`, `/djay/mixer/turntableN/lineFader`,
`/djay/mixer/turntable/eq/…`, `/djay/mixer/turntable/filter/position` and `type`, `/djay/turntable/fx/N/…`, and
`/djay/turntable/neuralmix/…`.

**Open question:** does djay send the current state when OSC starts? Events come only on change, so a Wave
started after the tracks were loaded may need djay's OSC **Restart**, or a deck reloaded, before it learns the
titles.

## The library

`~/Music/djay/djay Media Library.djayMediaLibrary/MediaLibrary.db` on the Mac, or `Music\djay\djay Media
Library\MediaLibrary.db` on Windows, is readable by other apps. It's a YapDatabase (`database2`: collection, key,
data) whose records are Algoriddim's own "TSAF" serialisation: tagged fields with readable names. Keyed by a
title ID (title, artist and duration, the same three that OSC sends):

- `localMediaItemLocations`: where the file is (a URL bookmark holding its path)
- `mediaItemAnalyzedData`: BPM and key
- `mediaItemUserData`: hot cues (time, end time, number, colour, comment), start point, colour, play count
- `mediaItemLocalAnalyzedData`: Magic Cue points and the track's embedding
- `mediaItemPlaylists`, `historySessions`, `queues`, and full-text search tables

`NowPlaying.txt` beside it holds the last track loaded.

No waveform data was found in the library.

## What a djay Wave could do

| Wave needs | From djay |
|---|---|
| Deck title, artist, BPM, key, time, remaining, playing, loop | OSC: everything, live |
| Smooth playhead to scroll the waveform | OSC `time`, 50 Hz. Smooth enough, and Wave can interpolate between packets. |
| Beatgrid lines | OSC `bar`, `beat`, `phase` and tempo: Wave draws the grid around the playhead |
| Song structure (Intro, Drop, …) | OSC `segment/type` (Rekordbox Wave has nothing like it) |
| Waveform | **Not sent.** Wave would find the file through the library (title, artist and duration → file location) and analyse the audio itself. Streaming tracks (Beatport, Apple Music, TIDAL) have no file to read: for those, Wave could draw the level as it plays (from `meter`), with nothing ahead of the playhead. |
| Hot cues | Library (`mediaItemUserData`), read when a track loads. A cue added mid-set shows up when djay saves. |
| Browser and loading tracks | Library for listing. There's no way to load a track over OSC: the controller or MIDI would do it (MIDI needs PRO, as OSC does). |
| Seeking or pressing play from Wave | No: OSC is output only |
