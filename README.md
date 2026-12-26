# Stream Tuner for OBS

**Keeps your stream looking as good as your internet connection allows, all the time.** When your upload gets worse in the middle of a stream, viewers see a slightly softer picture instead of stuttering. For streaming PCs with two graphics cards, it also lets you choose the one OBS runs on.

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

Good to know:

- It works with constant bitrate (CBR) and RTMP, which is what OBS uses for Twitch, YouTube and most others. If a stream cannot be adapted, the window says why.
- It takes the place of the option *Dynamically change bitrate to manage congestion* in OBS while you stream.
- On NVIDIA cards it switches *Look-ahead* off for the stream, because it causes playback problems when the bitrate changes.
- If your recordings use the encoder of the stream, their quality changes as well. Choose a separate encoder for recordings to avoid that.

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
