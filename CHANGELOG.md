# Changelog

## 2.2.0

- The encoder settings now follow the graphics card while you stream: faster ones as soon as a game needs the power, more beautiful ones when there is room. The encoder itself, the resolution and the frame rate never change.
- This works with the AMD and NVIDIA encoders of OBS, with nothing to choose. It is tested on AMD; nobody has tried it on an NVIDIA card yet, so please make a test stream first.
- The first bitrate change of a stream now works with AMD encoders. OBS ignored it, which cost frames when the connection got worse.

## 2.1.0

- New tab *Sound*: say which source is your microphone, your game and your music, and the plugin keeps them at the same balance, whatever game you start. It is off until you switch it on.
- Loudness is measured the way people hear it (ITU-R BS.1770). Pauses, background noise and calm scenes are not pulled up, and sudden loud moments are held back.
- Three sliders set how loud each of them should be.

## 2.0.0

- New name: *GPU Select for OBS* is now *Stream Tuner for OBS*. Installed versions update as usual.
- The bitrate of a running stream now follows your internet connection: down before frames are lost, and back up to the limit of your platform when the connection recovers. It is on by default and works with every encoder that allows it, including AMD and NVIDIA.
- The window shows live how good the connection is, or why a stream cannot be adapted.

## 1.2.0

- Warns if the option *SLI/Crossfire Capture Mode (Slow)* is switched on in a game capture although the plugin has a faster way, and switches it off with one click. It never asks while you are streaming or recording.

## 1.1.0

- Faster game capture with two graphics cards: the picture now goes from card to card with Direct3D 12 instead of through the processor. Your normal game capture sources use it by themselves.
- In our measurements with a test program (1440p, two AMD cards) the frame rate was about 3 to 10 % higher than with the option *SLI/Crossfire Capture Mode (Slow)* of OBS. If the fast way does not work on a PC, the plugin uses that option as before.

## 1.0.0

First release.

- Choose the graphics card OBS renders on, by name, from the Tools menu.
- OBS restarts itself to apply the choice.
- Game capture switches to its multi-adapter mode when OBS and the main monitor use different cards.
- Finds the chosen card again when Windows renumbers the graphics cards.
- Updates itself with one click.
- English and German.
