# GPU Select for OBS

**Choose which graphics card OBS runs on.** For streaming PCs with two graphics cards, for example one for games and one for the stream.

### [⬇ Download for Windows](https://github.com/rennerdo30/obs-gpu-select/releases/latest/download/obs-gpu-select-setup.exe)

[Deutsche Anleitung](README.de.md) · [Changelog](CHANGELOG.md) · [Report a problem](https://github.com/rennerdo30/obs-gpu-select/issues)

![The window for choosing the graphics card in OBS](docs/images/dialog.png)

OBS on Windows can run on any graphics card, but has no setting for it. This plugin adds one.

## Install

1. Close OBS.
2. [Download the setup](https://github.com/rennerdo30/obs-gpu-select/releases/latest/download/obs-gpu-select-setup.exe) and open it. The setup is not code-signed, so Windows may show a blue "Windows protected your PC" window: click **More info**, then **Run anyway**.
3. Open OBS, choose your graphics card and click **Save and restart OBS**.

To change it later, open **Tools > Choose graphics card** in OBS.

Needs OBS 31.1 or newer (64-bit) on Windows 10 or 11.

## Good to know

- **Updates:** the plugin looks for a new version when OBS starts and installs it with one click. It never asks while you are streaming or recording. You can turn this off in the same window.
- **Game capture:** normally OBS can only capture games on its own graphics card, or with its slow *SLI/Crossfire Capture Mode (Slow)* option. The plugin sends the picture from card to card with Direct3D 12 instead, and your normal game capture sources use that by themselves. If it does not work on your PC, the plugin switches the slow option on, and off again when it is no longer needed. If you switched the option on yourself, the plugin tells you and offers to switch it off.
- **Frame rate:** copying the picture still costs a little performance. If a game runs worse than before, try the other card.
- **OBS does not start any more?** This can happen after a graphics card was removed. Open **Reset OBS graphics card** from the Start menu. (It resets a normal OBS installation, not a portable one.)
- **Uninstall:** in Windows under *Installed apps*. OBS then uses its default card again.
- **Encoder:** this chooses where OBS draws the picture. Which card encodes the stream is still set in OBS under *Settings > Output*.

## Privacy

The update check downloads one small file from GitHub, which sees your IP address like any website. Nothing else is sent.

## How it works

OBS reads the number of its graphics card from `AdapterIdx` in the `[Video]` section of `%APPDATA%\obs-studio\user.ini`, but its settings window does not show it. The plugin writes that value. It remembers the card itself, not just the number, so it notices when Windows numbers the cards differently and corrects it.

Game capture opens a texture that the game shares, which fails if OBS uses another card. For that one call inside OBS the plugin steps in and supplies a texture of its own ([fast-capture.cpp](src/fast-capture.cpp)). It is filled through memory that both cards can reach, a Direct3D 12 cross-adapter heap ([frame-bridge.cpp](src/frame-bridge.cpp)). The plugin changes nothing in the game itself; OBS captures it with its own unchanged hook.

## Build

Visual Studio 2022 with C++ and CMake 3.28 or newer:

```
cmake --preset windows-x64
cmake --build --preset windows-x64
ctest --preset windows-x64
```

The first configure downloads and builds the OBS libraries. `scripts/package.ps1` makes the setup. To release, raise the version in `buildspec.json`, add a section to `CHANGELOG.md` and push a tag such as `v1.2.3`.

## License

[GPL-2.0-or-later](LICENSE), like OBS Studio. Based on the [OBS plugin template](https://github.com/obsproject/obs-plugintemplate). This is an independent project, not affiliated with the OBS Project.
