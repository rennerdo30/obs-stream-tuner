# Changelog

## 1.1.0

- Faster game capture with two graphics cards: the picture now goes from card to card with Direct3D 12 instead of through the processor. Your normal game capture sources use it by themselves.
- In our measurements with a test program (1440p, two AMD cards) the frame rate was about 3 to 10 % higher than with the *Multi-adapter Compatibility* option of OBS. If the fast way does not work on a PC, the plugin uses that option as before.

## 1.0.0

First release.

- Choose the graphics card OBS renders on, by name, from the Tools menu.
- OBS restarts itself to apply the choice.
- Game capture switches to its multi-adapter mode when OBS and the main monitor use different cards.
- Finds the chosen card again when Windows renumbers the graphics cards.
- Updates itself with one click.
- English and German.
