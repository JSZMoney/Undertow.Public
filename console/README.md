# Undertow Rack

A UAD Console-style mixer for your Mac's own audio, with no interface needed. Each app, your mic
or interface inputs, virtual inputs from other apps, and "everything else" get their own channel
strips with a preamp slot and 6 AU/VST3 inserts (Undertow or anything else), 4 aux effect buses,
a monitor section and a record bus.

- Nothing is installed into the system: no audio driver, no admin password. It uses macOS's own
  audio-tap feature (macOS 14.2 or later), which only exists while the app is running with Power on.
  Turn Power off or quit and your audio goes back to normal.

## Install

Paste into Terminal:

```
curl -fsSL https://raw.githubusercontent.com/JSZMoney/Undertow.Public/main/install-rack-mac.sh | bash
```

It downloads the latest build, puts **Undertow Rack.app** in your own `~/Applications` folder,
clears the download quarantine on it, and opens it. Run the same line again to update.

The first time you turn Power on, macOS asks to allow **Screen & System Audio Recording** for
Undertow Rack (and **Microphone**, if you add an input channel). Allow it in System Settings >
Privacy & Security. Because the builds aren't signed with a paid Apple certificate, macOS may ask
again after an update.

To build it on your own Mac instead (needs Apple's command line tools):

```
curl -fsSL https://raw.githubusercontent.com/JSZMoney/Undertow.Public/main/build-rack-mac.sh | bash
```

## The mixer

**Channels** (left). Click **+** to add one:
- an **app** (Spotify, Chrome...): that app's audio only;
- **Other apps**: everything that doesn't have its own channel;
- a **virtual** channel **V1, V2, V3...** (see below);
- a hardware **input** (mic, or interface inputs as mono channels or stereo pairs). Inputs from
  different devices can be used at the same time.

Apps that aren't on any channel (and when there's no Other apps channel) play normally, untouched.

Each channel strip, top to bottom:

| Section | What it does |
|---|---|
| **Name** | Click for Rename, Move left/right, Remove. Under it: what the source is (App, Everything else, Virtual · device, input device). The bar on top is green when live, grey when the app isn't running, red when its device isn't connected. |
| **INSERTS** | **PRE** (preamp slot) + inserts **1-6**, run top to bottom. Click an empty slot to pick a plug-in; click a loaded one to open it; right-click (or Ctrl-click) for Bypass, Replace, Remove. |
| **SENDS** | **A1-A4**: how much goes to each aux bus. Drag the bar; double-click to turn it off. The colours match the aux returns. |
| **OUTPUT** | **PAN** (double-click to centre), **S**olo, **M**ute, then where the channel goes: **MON** (teal, like the monitor: straight into the monitor mix) and **REC** (orange, like the record bus: onto the record bus, pre-fader). Then the fader: -inf to +12 dB, double-click for 0 dB, or double-click the number to type a level. |

**Three destinations, colour-coded**: the **monitor** (teal) is what you hear; the **record bus**
(orange) is what other apps record from; the **aux buses** (blue, violet, amber, pink) are side mixes
whose returns feed both. A send is a *copy*: the channel still goes to the monitor through MON, so a
send at 0 dB into a return at 0 dB plays it twice (about +6 dB). That's normal for effects (set
the reverb or delay to 100% wet). To use an aux as a bus (say, group two apps and compress them
together), turn **MON** off on those channels so they're only heard through the aux.

**Solo** only changes what you hear: it never touches the sends or the record bus. Solo any number
of channels and aux returns. While a channel is soloed, the aux returns it sends to stay audible (so
a soloed vocal keeps its reverb) unless you solo a return yourself. The **SOLO** lamp in the monitor
section lights while anything is soloed; click it (or Mixer > Clear All Solos, Opt-Cmd K) to clear.

**Virtual channels (V1, V2...)** are like Console's virtual inputs: another app (Ableton,
Audition...) picks a loopback device as its *output*, and Rack gets it as a channel. Every stereo
pair of a loopback device is one V channel: channels 1-2 are V1, 3-4 are V2, and so on.
- **Serato Virtual Audio** (2 channels) gives you V1.
- For more, install the free **BlackHole 16ch** (8 stereo V channels). It's a small audio driver,
  so its installer asks for your admin password once. Rack itself still installs nothing.
- In Ableton, set the audio output device to the loopback, then send tracks to 1/2, 3/4... to put
  them on V1, V2...
- Don't use the same loopback for V channels and the **Record bus out**: that would feed back, so
  Rack skips the record bus when they match.

**AUX 1-4** (middle): effect returns, each in its own colour, with 6 inserts (put a reverb, delay...
here). **FED BY** lists the channels sending to it. **PRE-FADER / POST-FADER** sets whether
channels send before or after their fader. **RETURN**: **S**olo (monitor only), **M**ute,
**REC** (the return goes on the record bus when PRINT FX is on), and the return fader.

**Monitor** (right): volume, **MUTE**, **DIM** (-20 dB) and **MONO**, 4 **monitor inserts** (e.g. a
limiter or room correction on everything you hear), and **Plays on**: your speakers or headphones
(*System default* follows the menu bar).

**Record bus** (right, below): 4 **record inserts**, and **Sends to**: a loopback device such as
**Serato Virtual Audio**, which you then pick as the input in Audition, OBS, Discord... **PRINT FX**
on: channels with their inserts, plus aux returns that have REC on. Off: channels dry. "On it" lists
what's being recorded.

**Cassette deck** (under the aux returns): records the **record bus** and plays it back, no other app
needed. It hears exactly what "Sends to" would get, after the record inserts and safety limiter, so
PRINT FX and each channel's REC decide what's on the tape. "Sends to" can stay on None.
- **Record** (Cmd R) starts a new 24-bit WAV at the mixer's sample rate in **Documents > Undertow Rack
  Recordings** (macOS asks once to allow the Documents folder). Click it again, or Stop, to save. Every take is a new file; nothing is overwritten.
  Turning Power off or quitting also saves the take. If the sample rate changes mid-take, recording
  carries on in a second file.
- **Play** (Opt-Cmd P) plays the last take, or any audio file you drop on the deck or load with the
  eject button. **PLAYS TO** picks the monitor (**MON**), the record bus (**REC**) or both; the bar next
  to it is the playback level. Soloing channels doesn't mute the tape.
- Back/forward jump 5 seconds (hold to keep going), or drag the position bar. Click the cassette for
  its menu (show the file, open the folder, eject). **View > Cassette Deck** hides the deck.

**Cast** (the **CAST** button, or Mixer > Cast to TV and Sonos): sends the monitor mix, after its inserts,
volume and limiter, to up to four DLNA TVs and any of your Sonos rooms, each with its own volume.
Tick **Sync volumes** to move them all together; the differences between them stay.

- **TVs**: the TV has to be on. Older Sonys need Settings > Network > Renderer. Samsungs may ask you to
  allow the Mac. If a TV refuses volume changes (common with a soundbar), Rack turns its stream down instead.
- **Sonos**: tick rooms to play in them. Rack stops what they're playing and groups them. When you untick
  them it stops them, unloads its stream and puts your groups back, unless
  someone else is using those speakers.
- **Another network** (a second router): click **Speaker IP...** and enter one Sonos speaker's address. Rack
  then looks for TVs on that network too, and asks your router (UPnP) to open a port for each one while casting
  (53535 for Sonos, 53541 to 53544 for TVs).
- **Delay**: each one has its own. Put the Mac next to it and click **Measure** (three chirps, timed with the
  Mac's mic), or drag by ear. Everything is held back to match the slowest.
- **Mute this Mac while casting**: turn it off and the Mac plays too, held back to match.
- Each device runs on its own clock, so Rack keeps checking how far along it is and nudges its speed (0.3% at
  most) to hold it in place. After a dropout it skips ahead. The window shows how far off each one is.
- It's uncompressed 44.1 kHz stereo and plays a few seconds late. Good for music, not video.
- Turning POWER off or quitting Rack stops everything.

**STEMS** (top): split songs into **Vocals, Drums, Bass and Instruments**, plus an **Instrumental**
(everything but the vocals). Drop files onto the window or choose them (WAV, AIFF, MP3, M4A, FLAC...);
several can be queued. The stems are saved as 24-bit WAVs at the song's own sample rate in
**Music > Undertow Rack Stems > (song name)**. The first time, Rack downloads the separation model
(Meta's HTDemucs v4, ~170 MB) from this repo's `rack-models` release; it then runs entirely on your
Mac. You can also start splitting from Terminal: `open -a "Undertow Rack" --args --split song.mp3`.

**Live stems**: click a channel's name and choose **Split into stems (live)...**. Four channels
(**Vocals, Drums, Bass, Instruments**) appear right after it, each with its own inserts, sends, pan,
solo/mute, REC and fader, so you can e.g. mute the vocals or put a plug-in on the drums of whatever
is playing. The split channel itself goes quiet; its fader sets the level going into the split. The
stems play a few seconds behind the music (the model has to hear a little of what comes next): about
5 s on a fast Mac. Rack times the model when the split starts and uses a longer step on slower Macs
(up to ~10 s behind); the channel shows the current delay. Video playing in that app won't line up
with the stems. Choose **Stop splitting into stems** to undo. Uses the same model as STEMS (downloads
it if needed), and a fair amount of CPU.

**Sizing**: drag the window edges; drag the thin gap between any two channel strips to make all
strips wider or narrower; drag the gaps left of the aux returns and left of the monitor section to
resize those. **Zoom** (top bar, or Cmd + / Cmd - / Cmd 0) scales everything from 75% to 150%; its menu
also resets panel sizes. Plug-in windows get a bar with **BYPASS** and, for VST3 plug-ins, a **size**
menu; plug-ins that allow it can be resized by dragging the window edge (many also have their own size
control, like Plugin Alliance's "100 %").

**Menu bar**: **File** (new/open/save/delete sessions, Split Songs into Stems... Cmd O), **Mixer**
(Power Shift-Cmd P, Add Channel Cmd T, monitor Mute Shift-Cmd M / Dim Shift-Cmd D / Mono, Print FX,
Close All Plug-in Windows Opt-Cmd W), **View** (zoom, reset panel sizes), **Window** (Minimize Cmd M,
Stems, open plug-in windows) and **Help** (this guide, **Copy Update Command**, show the sessions and
stems folders). **Plug-ins...** (Cmd ,) and About are in the Undertow Rack menu.

**Sessions** (top): Save, Save as..., New, Load and Delete named setups. Everything is also
remembered between launches. Closing the window quits the app.

**Plug-ins...** finds your AU and VST3 plug-ins. Run it once after installing, and after adding plug-ins.
Each plug-in is scanned in a separate process, so one that crashes or hangs is just skipped.

## Remove

Delete **Undertow Rack.app** from `~/Applications`. Its only other files are its settings and
sessions, in `~/Library/Application Support/Undertow Rack`; to remove everything in one step:

```
curl -fsSL https://raw.githubusercontent.com/JSZMoney/Undertow.Public/main/install-rack-mac.sh | bash -s -- --uninstall
```

## Notes

- Audio from Undertow Rack itself is never re-captured (no feedback).
- There's no UA DSP here: plug-ins run on the Mac, so monitoring a mic through them has some
  latency (roughly 10-20 ms on built-in speakers or wired headphones, much more on Bluetooth).
- Plug-in latency isn't compensated between channels.
- Not copied from Console: Unison (it changes the hardware preamp itself), cue mixes and talkback.

## Build

GitHub Actions (`.github/workflows/console.yml`) builds a universal app on every push that changes
`console/`, and publishes it as the `rack-latest` release plus a numbered `rack-build-N` release.
Locally: `cmake -S console -B build && cmake --build build`. JUCE 8.0.4 is downloaded automatically.
On Linux the app builds with a stand-in engine that feeds test tones, for checking the UI and mixer.

Source layout: `SystemAudio_mac.mm` (taps, inputs and outputs joined in one private aggregate device),
`SystemAudio_stub.cpp` (non-Mac stand-in), `Mixer.*` (channels, aux, monitor, record bus, sessions),
`PluginChain.*` (insert slots), `PluginScanner.*` (out-of-process scan), `Strips.*` (Console-style
widgets), `StemsPanel.*` (file stem splitting), `LiveStems.*` (live stem splitting), `TapeDeck.*` / `TapePanel.*` (cassette deck), `CastTarget.*` / `TvStream.*` / `SonosStream.*` / `Upnp.*` / `DelayMeter.*` / `CastPanel.*` (casting to a TV and Sonos), `stems/` (HTDemucs separation via ONNX Runtime; checked
against the official PyTorch demucs by `.github/workflows/rack-models.yml`), `MainComponent.*` /
`Main.cpp` (window).
