# Stream Tuner for OBS

**Keeps your stream looking as good as your internet connection allows, all the time.** When your upload gets worse in the middle of a stream, viewers see a slightly softer picture instead of stuttering. It also keeps your voice, game and music at the same balance, and on PCs with two graphics cards it lets you choose the one OBS runs on.

### [⬇ Download for Windows](https://github.com/rennerdo30/obs-stream-tuner/releases/latest/download/obs-gpu-select-setup.exe)

[Deutsche Anleitung](README.de.md) · [Changelog](CHANGELOG.md) · [Report a problem](https://github.com/rennerdo30/obs-stream-tuner/issues)

![The Stream Tuner window in OBS](docs/images/dialog.png)

## Install

1. Close OBS.
2. [Download the setup](https://github.com/rennerdo30/obs-stream-tuner/releases/latest/download/obs-gpu-select-setup.exe) and open it. The setup is not code-signed, so Windows may show a blue "Windows protected your PC" window: click **More info**, then **Run anyway**.
3. Open OBS. If your PC has two graphics cards, choose one.

That is all, it works by itself from the next stream on. The settings are in OBS under **Tools > Stream Tuner**.

Needs OBS 31.1 or newer (64-bit) on Windows 10 or 11.

## Changes with your connection

While you are live, the plugin checks ten times a second whether your video really gets out.

- **Upload gets worse:** the bitrate goes down at once, before OBS has to throw many frames away.
- **Upload recovers:** it goes back up in steps, to the limit of your platform (6000 kbit/s on Twitch) or to one you set. It remembers which bitrate failed and does not run into the same wall all the time.

We streamed moving test video at 6000 kbit/s through a connection that drops to 2500 kbit/s for about half a minute, and looked at what arrives. One run each, AMD encoder, OBS 33:

| | Fixed bitrate | With Stream Tuner |
|---|---|---|
| Missing frames | 27.5 % | 0 % |
| Frame rate during the bad phase | 14 to 18 fps | 60 fps |
| Longest freeze | 4.2 s | none |

## Changes with your graphics card

A game starts, and suddenly there is less power left for the stream. While you are live, the plugin watches whether the encoder and OBS keep up.

- **It gets tight:** the encoder switches to faster settings at the next keyframe, before the stream stutters.
- **There is room again:** it goes back up, to the most beautiful settings the card can manage.
- **It would not help,** because the frames are late for another reason: the quality stays as it is.

| | Settings it chooses from |
|---|---|
| NVIDIA | Presets P1 to P7 with the matching multipass mode |
| AMD | Speed, Balanced, Quality (High Quality for AV1) |

The encoder, the resolution, the frame rate and the number of B-frames always stay as you set them. In our tests on an AMD card the settings changed every few seconds, also with a bad connection and a heavy game, and no frame was lost by it. **On NVIDIA cards nobody has tried it yet. Please make a test stream first,** for example with *Enable Bandwidth Test Mode* for Twitch in the stream settings of OBS, which nobody sees.

## Good to know

- The bitrate can change with constant bitrate (CBR) and RTMP, which is what OBS uses for Twitch, YouTube and most others. If that is not possible for a stream, the window says why.
- It takes the place of the option *Dynamically change bitrate to manage congestion* in OBS while you stream.
- On NVIDIA cards it switches *Look-ahead* off for the stream, because it causes playback problems when the bitrate changes.
- If your recordings use the encoder of the stream, their quality changes as well. Choose a separate encoder for recordings to avoid that.

## The same sound balance in every game

One game is twice as loud as the next. Switch on **Balance the sound automatically** in the *Sound* tab, say which source is your microphone, your game and your music, and the balance stays the same.

- Each source is brought to its own fixed loudness: speech at -16 LUFS, games at -26 and music at -32. Three sliders change that by up to 12 dB.
- A new game gets its level within a few seconds. Calm scenes stay calm, pauses and the noise of a fan are not pulled up, and sudden loud moments are held back.
- Nothing gets quieter just because you speak.
- Leave the volumes in the OBS mixer at 0 dB, they come on top. The tab tells you if they are not.
- *Desktop Audio* contains everything you hear. To balance game and music separately, add an *Application Audio Capture* for each in OBS.

## Two graphics cards

OBS on Windows can run on any graphics card, but has no setting for it. This plugin adds one.

- **Game capture:** normally OBS can only capture games on its own graphics card, or with its option *SLI/Crossfire Capture Mode (Slow)*. The plugin sends the picture from card to card with Direct3D 12 instead, and your normal game capture sources use that by themselves. If it does not work on your PC, the plugin switches the slow option on, and off again when it is no longer needed. If you switched the option on yourself, the plugin tells you and offers to switch it off.
- **Frame rate:** copying the picture still costs a little performance. If a game runs worse than before, try the other card.
- **Encoder:** this chooses where OBS draws the picture. Which card encodes the stream is still set in OBS under *Settings > Output*.
- **OBS does not start any more?** This can happen after a graphics card was removed. Open **Reset OBS graphics card** from the Start menu. (It resets a normal OBS installation, not a portable one.)

## Updates, privacy, uninstall

- The plugin looks for a new version when OBS starts and installs it with one click. It never asks while you are streaming or recording. You can turn this off in the same window.
- The update check downloads one small file from GitHub, which sees your IP address like any website. Nothing else is sent.
- Uninstall it in Windows under *Installed apps*. OBS then uses its default graphics card again.

## How it works

**Bitrate:** OBS reports how much video is waiting to be sent, and counts the bytes that got out. [bitrate-control.cpp](src/bitrate-control.cpp) turns that into a bitrate. It knows nothing about OBS, so the [tests](tests/bitrate-test.cpp) can run it against simulated connections.

**Sound:** an audio filter on each source measures its loudness and levels it ([leveler.cpp](src/leveler.cpp), with [tests](tests/leveler-test.cpp)). OBS saves the filters with your scenes.

**Encoder settings:** a running encoder cannot change its preset. The plugin opens a second copy of the same OBS encoder with the new settings, gives both the same frames for a moment, and lets the second one take over exactly at a keyframe ([encoder-handover.cpp](src/encoder-handover.cpp)). If anything does not fit, such as the header of the stream, the first one simply goes on. [quality-control.cpp](src/quality-control.cpp) decides when.

**Graphics card:** OBS reads the number of its graphics card from `AdapterIdx` in the `[Video]` section of `%APPDATA%\obs-studio\user.ini`, but its settings window does not show it. The plugin writes that value. It remembers the card itself, not just the number, so it notices when Windows numbers the cards differently and corrects it.

**Game capture** opens a texture that the game shares, which fails if OBS uses another card. For that one call inside OBS the plugin steps in and supplies a texture of its own ([fast-capture.cpp](src/fast-capture.cpp)). It is filled through memory that both cards can reach, a Direct3D 12 cross-adapter heap ([frame-bridge.cpp](src/frame-bridge.cpp)). The plugin changes nothing in the game itself; OBS captures it with its own unchanged hook.

The project was called *GPU Select for OBS* before. The files still carry that name, so that older versions can update.

## Build

Visual Studio 2022 with C++ and CMake 3.28 or newer:

```
cmake --preset windows-x64
cmake --build --preset windows-x64
ctest --preset windows-x64
```

The first configure downloads and builds the OBS libraries. `scripts/package.ps1` makes the setup. To release, raise the version in `buildspec.json`, add a section to `CHANGELOG.md` and push a tag such as `v1.2.3`.

## License

[GPL-2.0-or-later](LICENSE), like OBS Studio. Based on the [OBS plugin template](https://github.com/obsproject/obs-plugintemplate). `tools/nvidia-test/nvEncodeAPI.h` is from NVIDIA, under the license in that file. This is an independent project, not affiliated with the OBS Project.
