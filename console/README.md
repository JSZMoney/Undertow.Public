# Undertow Rack

A UAD Console-style mixer for your Mac's own audio, with no interface needed. Each app, your mic
or interface inputs, and "everything else" get their own channel strips with AU/VST3 inserts
(Undertow or anything else), aux effect buses, a monitor section and a record bus.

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

## The mixer

**Channels** (left). Click **+** to add one:
- an **app** (Spotify, Chrome...): that app's audio only;
- **Other apps**: everything that doesn't have its own channel;
- a **virtual** channel **V1, V2, V3...** (see below);
- a hardware **input** (mic, or interface inputs as mono channels or stereo pairs). Inputs from
  different devices can be used at the same time.

Apps that aren't on any channel (and when there's no Other apps channel) play normally, untouched.

Each channel strip, top to bottom:

| Control | What it does |
|---|---|
| **Name** | Click for Rename, Move left/right, Remove. The bar above it is green when the source is live, grey when the app isn't running, red when the input isn't available. |
| **PREAMP** + 4 insert slots | Click an empty slot to pick a plug-in. Click a loaded one to open it; right-click (or Ctrl-click) for Bypass, Replace, Remove. They run top to bottom. |
| **AUX 1 / AUX 2** | Post-fader sends to the two effect buses. |
| **PAN** | Double-click to centre. |
| **S / M** | Solo (hear only soloed channels) and Mute (monitor mix and sends). |
| **REC** | Puts the channel on the record bus (pre-fader, so the fader doesn't change the recording). |
| **Fader** | -inf to +12 dB. Double-click for 0 dB; double-click the number to type a value. |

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

**AUX 1 / AUX 2** (middle): effect returns with 4 inserts each (put a reverb or delay here), a
return fader and mute.

**Monitor** (right): volume, **MUTE**, **DIM** (-20 dB) and **MONO**, plus:
- **Monitor out**: your speakers or headphones (*System default* follows the menu bar).
- **Record bus out**: send the record mix to a loopback device such as **Serato Virtual Audio**,
  then pick that device as the input in Audition, OBS, Discord... **PRINT FX** on: the record bus
  gets channels with their inserts plus the aux returns. Off: channels dry.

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
widgets), `MainComponent.*` / `Main.cpp` (window).
