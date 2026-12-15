# djay Wave

An XDJ-AZ style deck screen and touch browser for **Algoriddim djay Pro 6 on Windows**, the sibling of
[Rekordbox Wave](https://github.com/palermostest25/rkbx_wave_den). djay stays the audio engine and your controller
plays it; Wave is the screen.

**Windows only.** macOS is not supported: see [Why not macOS](#why-not-macos).

## Install (Windows 11)

1. Download **[djay-Wave-Setup-Windows-x64.exe](https://github.com/palermostest25/djay_wave_den/releases/latest/download/djay-Wave-Setup-Windows-x64.exe)**
   and run it. If Windows says it protected your PC, press **More info > Run anyway**.
   (**djay-Wave-Windows-x64.exe** on the [releases page](https://github.com/palermostest25/djay_wave_den/releases/latest)
   is the same app without installing.)
2. Install djay Pro from the Microsoft Store, if you haven't.
3. Start djay and Wave. There is nothing to set up in djay: Wave puts a small add-on into the running djay and reads
   the decks from it.

When a new release is out, **UPDATE** appears at the top. Stop every deck, update, then **close djay completely and
open it again**, so the new add-on is loaded.

## Make a computer a djay Wave box (one script)

For a laptop or tablet given over to DJing: it switches on, signs in to a **DJ** account by itself and starts straight
into djay Wave, with djay behind it. It also **cleans up earlier attempts** (other kiosk or shell settings, old Wave or
Rekordbox Wave startup entries and tasks), so a computer where things "half work" ends up set up one way.

1. Install the computer's drivers and let **Windows Update** finish (restart until nothing is left).
2. Sign in as an **administrator** that is *not* the DJ account. Right-click **Start › Terminal (Admin)** and paste:

   ```powershell
   irm https://github.com/palermostest25/djay_wave_den/releases/latest/download/Make-DjayWaveBox.ps1 | iex
   ```

3. It lists how the computer is set up now (anything left over is in yellow), then asks **YES** and the DJ account's
   password. It installs djay Pro from the Microsoft Store if it is missing and the latest djay Wave for the DJ account.
4. Restart. If Windows has features to turn on, it restarts once or twice by itself, then starts djay Wave.
5. The first time, Wave's set-up guide adds djay to the DJ account and walks through djay's sign-ins (PRO: **Restore
   Purchases**).

- **Windows 11 IoT Enterprise** (or Enterprise / Education) makes the full box: no taskbar, the Windows key blocked, no
  Windows logo, Wave started again if it ever crashes. **Home and Pro** make a simpler one: Wave starts over the normal
  desktop at sign-in.
- Only look: add `-Check` (with the file: `powershell -ExecutionPolicy Bypass -File .\Make-DjayWaveBox.ps1 -Check`).
  `-DryRun` says what it would do.
- Options: `-User NAME` (default `DJ`), `-KeepWindowsKeys`, `-KeepBootScreen`, `-NoFastStartup` (another system starts
  from this computer), `-NoAutoSignIn`.
- **Undo:** run it with `-Undo`: the DJ account gets Windows' normal desktop again and every Windows setting it changed
  goes back, except location, which stays allowed (Windows 11 shows the Wi-Fi networks around only with it).
  djay, djay Wave, Rekordbox, Rekordbox Wave and your music are never removed.
- Safe to run again whenever something looks wrong: it puts every part right. Log: `C:\ProgramData\DjayWave\box.log`.

## Using it on Rekordbox Wave's Windows IoT setup

(The box script above replaces this; it stays for switching back and forth between the two Waves.)

For a PC where [Rekordbox Wave](https://github.com/palermostest25/rkbx_wave_den)'s Windows IoT appliance already starts
a DJ account straight into Rekordbox Wave. This switches that account over to djay Wave; you can switch it back.

New in 1.5.0 and not yet tried on a real Windows IoT PC.

### Switch the DJ account to djay Wave

1. Get to your own administrator account: in Rekordbox Wave, **X > DESKTOP**, then Start > your picture > **Sign out**.
2. Download and run the setup above. Tick **Set djay Wave up on the DJ account Rekordbox Wave made**, then Install.
3. Say yes to the administrator prompt. A djay Wave window opens.
4. Check it says **djay on this PC: yes**. If it says NO, install djay from the Microsoft Store, then press **CHECK**.
5. Press **SET UP DJAY WAVE** and wait for **Done**. If the DJ account isn't called `DJ`, change the name first.
6. Press **CLOSE**. On the installer's last page, untick **Start djay Wave**, then Finish.
7. Restart the PC.

Already have djay Wave on your administrator account? Settings > System > **SET UP…** opens the same window.

### On the DJ account

- It starts with djay Wave, with Windows' desktop behind it.
- The first time, a **set-up guide** adds djay to the account, checks the PC, takes you through Beatport and/or Spotify
  sign-in if you tick them, and tells you how to switch djay to four decks. It is in Settings > DJAY if you want it again.
- The DJ account has its own djay library, settings and sign-ins. **djay starts there as the free version**, even if your
  other account has PRO: use djay's **Restore Purchases** (on its PRO screen, or menu > Account) with the Microsoft Store
  signed in as whoever bought it, or sign in to your djay account. djay's controller support and four decks need PRO.
  Wave itself works without PRO and needs nothing set in djay (no OSC).
- **X** offers sleep, restart PC, shut down, **SIGN OUT**, **DESKTOP** and **QUIT TO DESKTOP**.
  - **SIGN OUT** closes djay and Wave and shows the sign-in screen, for your other account.
  - **DESKTOP** shows Windows' desktop with djay and Wave still running.
  - **QUIT TO DESKTOP** closes djay and Wave and leaves you on Windows' desktop. The **djay Wave** shortcut there (or
    signing out and in) brings it back as before.
  - Nothing that closes djay happens while a deck is playing.
- The Windows key stays blocked, as Rekordbox Wave set it up: use the taskbar.

### Switch back, or if something goes wrong

- Press **Ctrl+Alt+Del > Sign out** and sign in as the administrator.
- Open djay Wave, Settings > System > **SET UP…**, press **BACK TO REKORDBOX WAVE**, then restart.
- If the window said **STOPPED**, the line says why.

Rekordbox Wave stays installed throughout. One other thing changes while djay Wave is set up: Windows' sign-in screen is
no longer hidden at automatic sign-in, so you may see it briefly at startup. Switching back restores it.

## What it does

- **Decks**: two or four stacked waveforms with djay's own waveform and beat grid, a section colour for each part
  (Intro, Buildup, Drop...), key and tempo changes, hot cues and loops. Below them: title, artist, artwork, time, BPM,
  tempo, key and a whole-track overview.
  Press **LOOP IN** and an orange highlight runs along with the playhead, counting beats, until **LOOP OUT** makes it
  the loop.
  Each deck's panel shows djay's **SYNC**, **MASTER** and **KEY SYNC** (lit while djay says the deck's key matches). A
  new streaming track says **Loading** until djay has fetched and analysed it.
- **Player settings, as on a CDJ-3000**: tap a deck's title in the panel at the bottom. **QUANTIZE**, **MASTER TEMPO**
  (djay's key lock), **SLIP** and **VINYL** (the jog wheel's mode) tiles, the quantize beat, the **BEAT JUMP** length and
  the **TEMPO RANGE** (±4 to ±75%, one for every deck in djay). **ALL** sets every deck; a deck's own tab then changes
  just that deck. They are djay's own settings, so the controller and djay show the same. The deck lights **Q**, **MT**
  and **SLIP** while they are on.
- **Wi-Fi**: the Wi-Fi icon at the top, or Settings › System. Windows 11 lists the networks around only to apps allowed
  location: **FIX LOCATION** turns it on (and says what kept it off), **WINDOWS WI-FI** opens Windows' own list, which
  needs no location. Settings can make the icon open Windows' list instead.
- **Browser**: djay's library (tracks, playlists, artists, keys, history), your Rekordbox collection, and USB sticks
  with a Rekordbox export (plug them in at any time), with search. **LOAD 1-4** puts a track on that deck and closes
  the browser. A playing deck is never loaded onto.
- **Controller**: while Wave is in front, the browse knob, push, BACK, VIEW and LOAD drive Wave's browser instead of
  djay's. There is nothing to set up; a control djay's own map leaves out can be taught in Settings › Browser.
- **DJAY** (top bar): djay itself, in front, for anything only djay can do. **WAVE** brings Wave back, and
  **KEYBOARD** beside it shows or hides
  Windows' touch keyboard.
- **RESTART DJAY** (top bar, and Settings > DJAY): closes djay and starts it again while Wave stays. It asks first, and
  refuses while a deck is playing. djay comes back with empty decks.
- **Windows' keyboard outside Wave**: whenever another program is in front (djay, a sign-in page, the desktop), the
  touch keyboard comes up by itself in a text box. Back in Wave, Windows' setting is as it was.
- **BEATPORT** and **SPOTIFY** (bottom of the browser): djay in front with its library large on that service. Sign in
  there once, in djay. When a track lands on a deck, Wave comes back with its waveform.
- **Sleep**: the screen stays on while a deck plays. With every deck stopped and nothing touched for 15 minutes, Wave
  warns for 30 seconds, blacks the screen (touch to bring it back) and puts the computer to sleep. Change the time, or
  choose Never, in Settings > System.
- **WI-FI** (the signal icon at the top, or Settings › System): the networks around, with their signal. Tap one, type
  its password on Wave's keyboard (#+= for symbols), **CONNECT**. A wrong password says so and isn't kept;
  **DISCONNECT** and **FORGET** too. Networks that ask for a user name as well (work, university) are joined once in
  Windows' settings (X › DESKTOP), then they join from here. Windows 11 lists the networks around only to apps allowed
  to use location: if it isn't, the page says so, keeps the saved networks, and **ALLOW LOCATION** turns it on.
- **Using Windows without leaving Wave** (X › DESKTOP or STORE UPDATES, or Settings › System › Windows): Wave steps
  aside with djay still running, for djay's update in the Microsoft Store or a Windows setting. **BACK TO WAVE** stays at
  the top of the screen and puts Wave back as it was, nothing restarted.
- **Covers and keys**: the browser and decks show the cover stored in each audio file (streamed tracks have none).
  Keys that mix with the deck you are mixing from are green, and **KEY** starts with an "In key with deck" list.
- **Warnings** are a short chip in the top bar (such as SLEEP 30). Tap it for the full text.
- **Settings**: deck order, waveform source and colours, zoom, deck information, screen and touch keyboard, booth
  dimmer, profiles, the set-up guide.
- **As a dedicated screen**: `--appliance` fills the screen and makes **X** offer sleep, restart, shut down, sign out, the
  desktop and quitting to it; adding `--desktop` also starts Windows' desktop behind Wave.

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
