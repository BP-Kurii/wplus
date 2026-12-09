# The program icon of w+

- `wplus.ico`: the icon of `wplus.exe` (Explorer, taskbar, shortcuts), via `wplus.rc.in`.
- `wplus-<size>.png`: the icon of every window and dialog (`QApplication::setWindowIcon`), and on Linux the `hicolor` icons installed as `share/icons/hicolor/<size>x<size>/apps/wplus.png`.

All of them come from `tools/icons/make_app_icon.py`. Without arguments it draws the placeholder (a blue tile with "w+").

## Using your own icon

1. Draw the icon as square PNGs with transparency: at least 256x256, ideally also 48, 32, 24 and 16 pixels (small sizes look sharper drawn by hand than scaled down).
2. `python -I tools/icons/make_app_icon.py --png icon-256.png --png icon-48.png --png icon-32.png --png icon-16.png`
   It replaces the PNGs here and builds `wplus.ico` from them (no library needed).
3. Rebuild w+ (`cmake --build --preset windows`). Windows caches icons; if Explorer still shows the old one, run `ie4uinit.exe -show`.
