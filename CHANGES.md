# Changes

## 0.1.2 (2026-12-09)

- The first release on GitHub, with the app built by GitHub Actions: for Macs
  with Apple silicon and macOS 15 or later.
- Builds with Homebrew's current libusb. Homebrew's airspy and airspyhf name
  the include folder of the libusb they were built with in their pkg-config
  files; once libusb is upgraded that folder is gone, and CMake stopped there.
- The build checks that every library in the app runs on the macOS version
  the app says it needs.
- On macOS 15 the build stopped at its check of what the app loads: dyld
  writes its log lines differently there, and the check took every library
  for one from outside the app.
- Retina displays: the interface was drawn at half size in one corner,
  clipped, and clicks landed beside what they pointed at. The drawing is now
  scaled to the display's pixels each frame, as Dear ImGui's own SDL_Renderer
  example does.
- Cmd-plus, Cmd-minus and Cmd-0 make the interface larger, smaller, or
  normal size.
- The log records the window, renderer and interface sizes whenever they
  change (Diagnostics > Log, "display").

## 0.1.1 (2026-11-29)

- Builds on macOS. On the Mac's case-insensitive disk, `#include <version>`
  in Apple's C++ library found the `VERSION` files in `third_party/`; they are
  now `VERSION.txt`. The app's build target no longer shares a build folder
  with the command line receiver's (`HDRx` and `hdrx`).
- SDL 3 is bundled under both of its file names.

## 0.1.0 (2026-11-29)

- First version: the app and the command line receiver, FM and AM, the Airspy
  Mini and R2 (AM through an upconverter) and the Airspy HF+ Discovery.
