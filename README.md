# HDRx

An HD Radio (NRSC-5) receiver for macOS and the Airspy Mini, Airspy R2 and
Airspy HF+ Discovery. FM and AM, hybrid and all-digital, with the analog
signal blended in and time-aligned the way a car radio does it. It shows
station names, song titles, album art, station logos, the traffic and weather
maps some stations send, and emergency alerts. A diagnostics window shows
what the receiver and the decoder are doing.

The decoding is [nrsc5](https://github.com/theori-io/nrsc5) (built in as a
library), the HDC audio is FAAD2 with nrsc5's HDC patch, and the app is C++
with Dear ImGui on SDL. There is also a command line receiver, `hdrx`.

![HDRx playing WAAA-FM HD1](docs/screenshots/fm_hd1.png)

## Download

For a Mac with Apple silicon and macOS 15 or later, the
[latest release](https://github.com/prstoetzer/HDRx/releases/latest) has the
app: download `HDRx-<version>-macos-arm64.zip`, unzip it, and move HDRx.app to
Applications. It is signed ad hoc, not with an Apple Developer ID, so macOS
blocks it the first time you open it; see
[Copying the app to another Mac](#copying-the-app-to-another-mac) for the way
past that. On an Intel Mac or an older macOS, build it yourself (below).

## Build it

On an Apple silicon Mac (Intel works too), in Terminal:

```sh
git clone https://github.com/prstoetzer/HDRx.git
cd HDRx
tools/macos/build_app.sh --install
```

You need the Xcode command line tools (`xcode-select --install`) and
[Homebrew](https://brew.sh). The script:

1. installs what is missing with Homebrew: `cmake pkgconf fftw airspy airspyhf sdl2`
   (`sdl2` is sdl2-compat, which runs on SDL 3);
2. builds in `build-macos/` and runs the unit tests;
3. makes `dist/HDRx.app`, copies the Homebrew libraries into it
   (`Contents/Frameworks`) and signs it ad hoc, so the app does not need
   Homebrew to run;
4. checks that the app loads nothing from outside itself and the system, and
   decodes the two recordings in `samples/`;
5. writes `dist/HDRx-0.1.2-macos-arm64.zip`, and with `--install` copies the
   app to /Applications.

Options: `--install`, `--dmg` (also a disk image), `--no-brew` (do not run
`brew install`), `--clean` (rebuild from scratch), `--jobs N`.

A build takes a minute or two on an M-series Mac. Run the script again after
changing anything; it rebuilds only what changed.

## Receivers

| | FM (88–108 MHz) | AM (530–1710 kHz) | Sample rate HDRx uses |
|---|---|---|---|
| **Airspy HF+ Discovery** | yes | yes, directly | 912 kS/s FM, 192 kS/s AM |
| **Airspy Mini** | yes | with an upconverter | 3 MS/s |
| **Airspy R2** | yes | with an upconverter | 2.5 MS/s |

The Airspy Mini and R2 tune from 24 MHz up, so AM needs an upconverter in
front, such as the SpyVerter (120 MHz). Turn on **Settings > Receiver >
Upconverter for AM** and set its offset; HDRx then tunes 120 MHz above the AM
station. The SpyVerter is powered through the antenna cable: turn on the
**Bias tee** in the same place. Without an upconverter the AM button tells you
why it cannot tune.

The HF+ Discovery covers both bands through its one antenna port and needs no
settings. Its AGC is on (low threshold) by default; the attenuator and preamp
are in Settings > Receiver.

HDRx looks for a receiver every two seconds, so you can plug one in at any
time. With more than one connected, pick one in Settings > Receiver. Only one
program can use an Airspy at a time: quit SDR++, GQRX and the like first.

Gain on the Mini and R2: **Automatic** (the default) moves the linearity gain to
keep the signal 16–30 dB below full scale. The manual modes (linearity,
sensitivity, or LNA/mixer/VGA) are in Settings > Receiver. The status bar
shows the gain in use and the input level.

## Using the app

![The diagnostics overview on an AM station](docs/screenshots/am_diag.png)

![KUT 90.5 from nrsc5's sample recording](docs/screenshots/kut_recording.png)

- **Tune** with the arrows next to the frequency, the arrow keys, or type a
  frequency (press G or Return). **Seek** with the double arrows or ↑ / ↓.
- **HD programs** (HD1–HD8) show as buttons under the station name once the
  station's program list arrives; a green dot means that program is decoding.
  HD2 and up are digital only.
- **Presets**: ★ or P adds the station and program you are on; click one, or
  Cmd-1 to Cmd-9, to go back. Right-click a preset to rename, move or delete it.
- **Scan** (S) goes through the band and lists every station it hears in the
  sidebar, marking the HD ones. It takes about a minute on FM and a minute or
  two on AM.
- **Record** (R) writes what you hear to a WAV file in ~/Music/HDRx (Settings >
  Display and files changes the folder).
- **Maps** (M) shows the traffic and weather radar maps that some stations
  send.
- **Diagnostics** (D): see below.

What you hear: when a station is in HD, HDRx plays HD1 and falls back to the
analog signal when the digital signal drops out, with a short cross-fade.
Settings > Audio has the blend mode (**Auto**, **Digital only**, **Analog
only**) and the analog options (FM stereo, de-emphasis, AM bandwidth). The
badge at the top right says what is playing: DIGITAL, ANALOG, or NO AUDIO.

### Keys

| Key | |
|---|---|
| ← → | previous / next channel (Shift: 5 channels) |
| ↑ ↓ | seek up / down |
| 1–8 | HD1–HD8 |
| F, A, B | FM, AM, switch band |
| G or Return | type a frequency (`90.9`, `1070`) |
| Space | mute |
| + − | volume |
| S | scan |
| P | add a preset |
| Cmd-1 … Cmd-9 | presets |
| R | record |
| D | diagnostics |
| M | traffic and weather maps |
| L | show or hide the sidebar |
| Cmd-, | settings |
| Cmd-+, Cmd-−, Cmd-0 | larger, smaller, normal size (also Settings > Display and files) |
| H, ? or F1 | help |

## How the blend works

An HD Radio station sends the same program twice: as analog FM or AM, and as
HD1 inside the digital sidebands. The digital copy takes seconds longer to
reach the speaker (interleaving and decoding), so a station delays its analog
on purpose to make the two line up in a receiver. They rarely line up
exactly. HDRx measures the offset continuously by correlating the two audio
signals, and lines them up before it switches, so going between analog and
digital does not repeat or skip audio. The level of the analog is matched to
HD1 as well.

The Audio tab of the diagnostics shows the measurement: how far HD1 is from the
analog, how well the two correlate, and the level difference. If a station
sounds doubled or echoes when it blends, the **Alignment trim** there moves HD1
against the analog by hand.

On AM it can come out the other way round. In the AM signals HDRx was tested
with, the digital audio is ready about a second before the analog, so HDRx
delays the analog instead, and you hear the analog about a second after
tuning. As on FM, the offset is measured for each station.

## Diagnostics

The diagnostics window (D) has seven tabs. **Copy report** puts a text summary
of everything on the clipboard; **Save report** writes it to a file. **Record
I/Q** records exactly what nrsc5 sees (cs16 at its native rate, with a .json
file describing it), which you can play back later by dropping it on the
window.

| Tab | Shows |
|---|---|
| Overview | status lights from the receiver to the audio output, the station, MER, BER, CPU use, and graphs over time |
| RF | the receiver's whole bandwidth (spectrum and waterfall), the channel nrsc5 decodes with the digital sidebands shaded, resampling, levels, dropped samples, the gain |
| Signal | sync, service mode (MP1–MP11, MA1/MA3), frequency offset, MER and BER, AM digital settings; analog FM pilot, stereo, deviation and noise; AM carrier level, lock and modulation |
| Audio | each program's bit rate, good and bad frames, codec, blend settings and delays; what is playing, the measured alignment, level match, buffer and output levels |
| Services | station information (name, slogan, message, facility ID, location, local time, exciter and importer versions, emergency alerts), the programs and data services, and the service information (SIG) table |
| Data | files received (logos, album art, maps, others) with their ports and sizes; select one to see it or save it |
| Log | messages from the receiver, nrsc5 and the app |

MER (modulation error ratio; nrsc5 reports it on FM only) is the best single
number for digital signal quality: the higher the better, and as it falls
toward a few dB the digital audio starts to drop out. BER is the bit error
rate before error correction.

## Files

| | |
|---|---|
| Settings and presets | `~/Library/Application Support/HDRx/settings.ini` |
| Audio and I/Q recordings, saved reports and files | `~/Music/HDRx/` (Settings > Display and files changes it) |

**Playing recordings.** Drop an I/Q recording on the HDRx window to play it
instead of a receiver: nrsc5's cu8 recordings (1,488,375 S/s), cs8, cs16, cf32,
and WAV files (SDR# and SDR++ write those; the centre frequency is read from
the file or its name). A `.json` file next to a recording can give its format,
`sample_rate` and `center_hz`. If the recording is at nrsc5's native rate
(744,187.5 S/s FM, 46,511.71875 S/s AM) and has no centre frequency, the station
is assumed to be at its centre.

`samples/` has two: `sample_1488375.cu8` is KUT 90.5 FM in Austin (nrsc5's
sample recording, about 17 s), and `am_hd_test_46512.cs16` is a synthetic AM
HD station (40 s; the digital audio starts after about 13 s). The build
script unpacks them from the `.xz` files.

**Virtual receiver.** Drop a *folder* of band recordings on the window, and
HDRx treats it as a receiver: it tunes among the stations in the recordings,
scans and seeks, as with a real Airspy. Each recording needs a `.json` file with
at least `center_hz`; a `virtual.json` in the folder can say which receiver to
imitate (`"device": "airspy"` or `"airspyhf"`). `tools/testsignals/` makes such
folders from synthetic stations (it needs GNU Radio and gr-nrsc5); that is how
HDRx was tested. The virtual receiver shifts a recording without filtering it,
so when you tune away from a recording's centre, stations near its edge also
show up one sample rate away in the RF tab's wide spectrum. That copy never
reaches the channel being decoded.

## Command line receiver

The app contains the command line receiver: `HDRx.app/Contents/MacOS/hdrx-cli`.
To call it as `hdrx`:

```sh
ln -s /Applications/HDRx.app/Contents/MacOS/hdrx-cli /opt/homebrew/bin/hdrx
```

```sh
hdrx 90.9                      # listen to 90.9 FM, HD1
hdrx 90.9 2                    # HD2
hdrx 1070                      # AM (needs the HF+, or --upconverter 120 on a Mini)
hdrx -l                        # list receivers
hdrx --scan fm                 # scan and list the stations
hdrx 90.9 -o out.wav -t 60     # record a minute of audio
hdrx 90.9 --dump files/        # also save logos, album art and maps
hdrx -r samples/sample_1488375.cu8 --fast --json -    # decode a recording, print a JSON summary
```

`hdrx --help` lists every option. While playing, it prints the station's
messages (name, song titles) and every 10 seconds a status line: sync, MER,
where the audio comes from, and the input level.

## Copying the app to another Mac

The app in `dist/` carries its libraries and runs on Macs with the same or a
newer macOS (Homebrew builds its libraries for the macOS it runs on). It is
signed ad hoc, not with an Apple Developer ID, so a copy that came over the
internet or AirDrop is blocked by Gatekeeper the first time. Try to open it,
then click **Open Anyway** in System Settings > Privacy & Security; or clear
the quarantine flag, which is the way if macOS says the app is damaged:

```sh
xattr -dr com.apple.quarantine /Applications/HDRx.app
```

An app you built on the same Mac is not affected.

## Building by hand, and on Linux

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
build/hdrx_tests
```

Options: `-DHDRX_NATIVE=OFF` (do not optimize for this CPU only),
`-DHDRX_BUILD_APP=OFF` (command line only), `-DHDRX_SANITIZE=ON`,
`-DHDRX_WITH_AIRSPY=OFF`, `-DHDRX_WITH_AIRSPYHF=OFF`. On macOS this makes
`build/HDRx.app`, which still uses the Homebrew libraries in place. On Linux
the app is `build/hdrx-app`; install `libfftw3-dev libairspy-dev
libairspyhf-dev libsdl2-dev` first.

## Testing

What has been checked, and how:

- **The decoder** against nrsc5's own command line program on the KUT
  recording: the HD audio matches to within 2 LSB.
- **Synthetic stations** made with GNU Radio and gr-nrsc5: FM hybrid with one
  to three programs, album art and logos; AM hybrid; analog-only FM and AM.
  They were put together into band recordings that imitate each receiver
  (the HF+ at 912 and 192 kS/s; the Mini at 3 MS/s for FM, and for AM through
  a 120 MHz upconverter) and played through the virtual receiver, with the
  app driven by a test script: tuning, programs, presets, scan and seek on both
  bands, every diagnostics tab.
- **The analog demodulators and the blend** by unit tests (136): FM stereo
  separation (54 dB), AM synchronous detection, the alignment measurement,
  resamplers, and more. The tests run as part of the build.
- **Retina displays**: the app was run on an emulated 2x display with SDL 3.4.20
  and sdl2-compat 2.32.74, the versions Homebrew ships, with scripted clicks.
  (0.1.1 drew the interface at half size in one corner there, and clicks
  missed; 0.1.2 fixes that.)
- **The Mac packaging**: `bundle_dylibs.py` was run against the arm64 Homebrew
  bottles of these libraries and checked with LLVM's Mach-O tools; the build
  script's steps were exercised with stand-ins for the macOS commands.
- **Every change** pushed to GitHub is built on GitHub's macOS 15 runners with
  `build_app.sh`: the unit tests, the check that the app loads nothing from
  outside itself and that every library runs on the macOS the app claims, a
  window opened with `HDRx --check`, and both recordings decoded.

`tests/ui_smoke.script` is an example of the scripts that drive the app
(`HDRx --iq samples/sample_1488375.cu8 --autotest tests/ui_smoke.script`); the
commands are listed at its top.

What has not: the work above was done on Linux. HDRx has since been built with
Apple's compiler and run on an Apple silicon Mac, but none of the testing so far
had a real Airspy, a real antenna or a real AM HD station. If something goes
wrong, `build-macos/build.log`, `hdrx -v`, and the diagnostics report (Copy
report) are the places to look.

## Troubleshooting

- **No receiver**: check the cable and that no other SDR program has it open.
  `hdrx-cli -l` lists what libairspy and libairspyhf can see.
- **AM does not tune on a Mini**: turn on the upconverter (and the bias tee for
  a SpyVerter) in Settings > Receiver.
- **The station is in HD but there is no digital audio**: look at MER in the
  Signal tab. If it is in the low single digits the signal is too weak: move
  the antenna, or try the gain. Overload looks the same, so on a strong local
  station try *less* gain.
- **Audio drops out or crackles**: the Audio tab shows buffer underruns, the
  RF tab dropped samples, the status bar CPU use.
- **It sounds doubled when it blends**: the Audio tab shows whether the
  alignment was measured; the trim moves it by hand.

## Source

| | |
|---|---|
| `src/dsp/` | resamplers, FM stereo and AM synchronous demodulators, spectrum, the audio aligner |
| `src/radio/` | the receiver (tuner → channel → nrsc5 and analog → mixer), station state from nrsc5's events, the blend mixer, band plans |
| `src/tuner/` | Airspy, Airspy HF+, recordings and the virtual receiver |
| `src/audio/` | SDL audio output with drift control |
| `app/` | the app |
| `cli/` | the command line receiver |
| `tests/` | unit and decode tests |
| `tools/macos/` | the build script, library bundler, Info.plist, icon and release notes |
| `.github/workflows/` | the GitHub build: the app for every change, and the releases |
| `tools/testsignals/` | synthetic HD Radio stations and band recordings (GNU Radio + gr-nrsc5) |
| `third_party/` | nrsc5, FAAD2 with the HDC patch, Dear ImGui, stb, fonts |

## Releases

GitHub builds the app for every change pushed to `main`
(`.github/workflows/macos.yml`, with the same `build_app.sh`); the zipped app
stays on the run's page, under Artifacts, for 30 days. To publish a version:

1. set it in `CMakeLists.txt` (`project(hdrx VERSION ...)`);
2. add its entry at the top of `CHANGES.md` (`## 0.1.3 (date)`), which becomes
   the release notes;
3. commit, tag, and push both:

```sh
git tag v0.1.3
git push origin main v0.1.3
```

The workflow checks that the tag matches the version, builds and tests the
app, and publishes the release with `HDRx-0.1.3-macos-arm64.zip` attached.

## License

GPL-3.0-or-later (see LICENSE): nrsc5 is GPL-3 and FAAD2 is GPL-2-or-later.
THIRD_PARTY.md lists each component and its license.

HD Radio is a trademark of iBiquity Digital Corporation, an Xperi company. HDRx is not
affiliated with either.
