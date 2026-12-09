# Third-party code in HDRx

HDRx as a whole is distributed under the GNU General Public License, version 3
or later (see LICENSE), because it is built on nrsc5 (GPL-3.0-or-later) and
FAAD2 (GPL-2.0-or-later).

## Compiled into HDRx (in `third_party/`)

| Component | Version | License | Notes |
|---|---|---|---|
| [nrsc5](https://github.com/theori-io/nrsc5) | 3.2.0+, commit 631abc1 (2026-10-17) | GPL-3.0-or-later | The library sources only (`src/`, `include/`), unmodified. HDRx feeds it samples through `nrsc5_open_pipe`. `third_party/rtlsdr_stub` stands in for librtlsdr, which nrsc5 links but HDRx never uses. |
| [FAAD2](https://github.com/knik0/faad2) | 2.11.2 | GPL-2.0-or-later | With nrsc5's `support/faad2-hdc-support.patch` applied (HDC, the AAC variant HD Radio uses). Built as a static library with `HDC_SUPPORT`. |
| [Dear ImGui](https://github.com/ocornut/imgui) | 1.93.2 WIP (0baafdc) | MIT | Core plus the SDL2 and SDL_Renderer2 backends. License in `third_party/imgui/LICENSE.txt`. |
| [stb_image, stb_image_write](https://github.com/nothings/stb) | 6b5799b | MIT or public domain (Unlicense) | License at the end of each header. |
| [Roboto Medium](https://github.com/googlefonts/roboto), [Cousine](https://github.com/google/fonts/tree/main/apache/cousine) | | Apache-2.0 | Embedded in the app. `third_party/fonts/LICENSE-Apache-2.0.txt`. |

## Linked from Homebrew, and copied into HDRx.app by `tools/macos/build_app.sh`

| Library | License |
|---|---|
| FFTW 3 (single precision) | GPL-2.0-or-later |
| libairspy | BSD-3-Clause |
| libairspyhf | BSD-3-Clause |
| libusb 1.0 | LGPL-2.1-or-later |
| sdl2-compat and SDL 3 | zlib |

## Test material

- `samples/sample_1488375.cu8.xz` is nrsc5's `support/sample.xz`, a recording
  of KUT 90.5 FM, Austin, distributed with nrsc5.
- `samples/am_hd_test_46512.cs16.xz` and the files `tools/testsignals/` makes
  are synthetic signals generated with GNU Radio and gr-nrsc5 (GPL-3.0); the
  audio in `tools/testsignals/audio/` is synthetic (`make_assets.py`).
