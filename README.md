# djay Wave

An XDJ-AZ style deck screen and touch browser for **Algoriddim djay Pro 6 on Windows**, the sibling of
[Rekordbox Wave](https://github.com/palermostest25/rkbx_wave_den). djay stays the audio engine and your controller
plays it; Wave is the screen.

**Windows only.** macOS is not supported: see [Why not macOS](#why-not-macos).

## Install (Windows 11)

1. Download **djay-Wave-Setup-Windows-x64.exe** from the
   [latest release](https://github.com/palermostest25/djay_wave_den/releases/latest) and run it.
   (**djay-Wave-Windows-x64.exe** is the same app without installing.)
2. Start djay and Wave. There is nothing to set up in djay: Wave puts a small add-on into the running djay and reads
   the decks from it.

When a new release is out, **UPDATE** appears at the top. Stop every deck, update, then **close djay completely and
open it again**, so the new add-on is loaded.

## On Rekordbox Wave's DJ account (Windows IoT)

For a PC already set up with Rekordbox Wave's Windows IoT appliance. From your own (administrator) account:

1. Install djay Wave and tick **Set djay Wave up on the DJ account Rekordbox Wave made**
   (or later: Settings > System > **SET UP…**). Windows asks for administrator permission.
2. Press **SET UP DJAY WAVE** (change the account name first if yours isn't `DJ`), then restart the PC.

The DJ account now starts with djay Wave, with Windows' desktop behind it. On its first start a set-up guide adds djay
to the account, runs a few checks, takes you through Beatport and/or Spotify sign-in if you tick them, and four decks.
**X > SIGN OUT** closes djay and Wave and shows the sign-in screen, for your own account.

Rekordbox Wave stays installed. **BACK TO REKORDBOX WAVE** in the same window makes the account start it again. The one
other change: the sign-in screen is no longer hidden at automatic sign-in while djay Wave is set up there.

djay itself must already be installed on the PC (any account), or install it from the Microsoft Store. The DJ account
has its own djay library, settings and sign-ins.

**djay starts there as the free version**, even if your other account has PRO: use djay's **Restore Purchases** (on its
PRO screen, or menu > Account) with the Microsoft Store signed in as whoever bought it, or sign in to your djay account.
djay's controller support and four decks need PRO. Wave itself works without PRO and needs nothing set in djay (no OSC).

## What it does

- **Decks**: two or four stacked waveforms with djay's own waveform and beat grid, a section colour for each part
  (Intro, Buildup, Drop...), key and tempo changes, hot cues and loops. Below them: title, artist, artwork, time, BPM,
  tempo, key and a whole-track overview.
  Each deck's panel shows djay's **SYNC**, **MASTER** and **KEY SYNC** (lit while djay says the deck's key matches). A
  new streaming track says **Loading** until djay has fetched and analysed it.
- **Browser**: djay's library (tracks, playlists, artists, keys, history), your Rekordbox collection, and USB sticks
  with a Rekordbox export (plug them in at any time), with search. **LOAD 1-4** puts a track on that deck and closes
  the browser. A playing deck is never loaded onto.
- **Controller**: while Wave is in front, the browse knob, push, BACK, VIEW and LOAD drive Wave's browser instead of
  djay's. There is nothing to set up; a control djay's own map leaves out can be taught in Settings › Browser.
- **DJAY** (top bar): djay itself, in front, for anything only djay can do. **WAVE** brings Wave back, and
  **KEYBOARD** beside it brings up Windows' touch keyboard for djay's search and sign-in fields (Windows' own keyboard
  is allowed again while you are there, and switched off again when you leave).
- **BEATPORT** and **SPOTIFY** (bottom of the browser): djay in front with its library large on that service. Sign in
  there once, in djay. When a track lands on a deck, Wave comes back with its waveform.
- **Settings**: deck order, waveform source and colours, zoom, deck information, screen and touch keyboard, booth
  dimmer, profiles. `--appliance` runs Wave as a dedicated screen; with `--desktop` it also starts Windows' desktop
  behind itself.

## Known limits

- The add-on reads djay's insides, so a djay update can break it until Wave is updated. Made and tested with
  djay 6.0.2410.
- Wave's own browser does not list Beatport, Spotify or other streaming tracks: they are picked in djay. Full tracks
  need your own subscription signed in inside djay (without one, djay gives only short previews).
- Touching a deck's overview only looks at that part of the track; it does not move the deck.
- If Wave cannot connect to djay directly, it can fall back to djay's OSC output, which needs djay PRO: in djay,
  **Settings › OSC**, IP address `127.0.0.1`, port `10000`, **Start**. The fallback has less in it.

## If something goes wrong

Settings › System has **SEND TO GITHUB** and **OPEN LOG**. The logs are in `%APPDATA%\djay_wave\logs`: `wave.log`, and
`crash.log` after a crash.

## Why not macOS

Wave's waveforms, live deck details and controller browsing all come from the add-on inside djay. On a Mac, djay is
sandboxed and hardened, so macOS does not let another app load code into it. What would be left (djay's OSC and Wave's
own analysis of the files) is not the app this is meant to be, so macOS is not supported.

## For developers

The app: [app/README.md](app/README.md). Research notes: [research/FINDINGS.md](research/FINDINGS.md).
