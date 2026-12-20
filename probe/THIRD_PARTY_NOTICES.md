# Third-party code in the probe

## Civ-Autoloader (MIT)

`source/probe_font.{h,c}`, `source/probe_gfx.{h,c}` and the display set-up in
`source/probe_main.c` (`try_display`, `start_display`, `start_font`) are
adapted from the Switch 2 updater of Sean's Civ-Autoloader
(`packages/installer/switch2/source/`: `font.c`, `font.h`, `ui.c`, `main.c`),
<https://github.com/SeanHeuc/Civ-Autoloader>. The layout, the texts and the
screens of the probe (`probe_view.c`) are ours; the look (dark cards, a coloured
timed log, a bar at the bottom) follows that project's panel.

```
MIT License

Copyright (c) 2026 Sean

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

The MIT licence is compatible with this repository's GPLv3-or-later. Only the
files of the Switch 2 updater listed above were read; none of the repository's
GPL, AGPL or other components is used.

## stb_truetype (public domain / MIT)

`source/third_party/stb_truetype.h`, v1.28, from
<https://github.com/nothings/stb> (Sean Barrett), with one change: the four
bitmap-size products that CodeQL flagged (`gbm.w * gbm.h`, `pw*ph` twice, `w * h`)
are computed as `size_t` so they cannot overflow `int` before the allocation or
the `memset`. It does not check
the font file it is given; the probe only ever hands it the console's own shared
fonts, which are system data, never a file from the SD card.
