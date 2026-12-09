# Test signals

Synthetic HD Radio stations for testing HDRx without a receiver or an
antenna. They need GNU Radio 3.10 with
[gr-nrsc5](https://github.com/argilo/gr-nrsc5) (and its HDC encoder) and numpy.

| | |
|---|---|
| `hdgen.py` | one FM or AM station, hybrid or analog only: programs, titles, album art, logo, SNR, levels; writes cf32 I/Q with a .json |
| `make_assets.py` | the synthetic audio (`audio/`) and pictures (`images/`), and logos and album art for any call sign |
| `make_band.py` | several stations summed into one band recording (cs16 + .json) for the virtual receiver |
| `specs/` | the four band recordings HDRx was tested with |

To make the two virtual receivers:

```sh
python3 make_assets.py
mkdir -p assets
for c in WAAA WBBB WCCC WDDD WFFF WGGG WHHH WIII; do
    python3 make_assets.py --logo $c assets/logo_$c.png --art "$c" assets/art_$c.jpg
done
python3 make_band.py specs/mini_fm.json ~/hdrx-bands/mini   # Airspy Mini: FM band at 3 MS/s
python3 make_band.py specs/mini_am.json ~/hdrx-bands/mini   # Airspy Mini: AM through a 120 MHz upconverter
python3 make_band.py specs/hf_fm.json ~/hdrx-bands/hf       # Airspy HF+: FM at 912 kS/s
python3 make_band.py specs/hf_am.json ~/hdrx-bands/hf       # Airspy HF+: AM at 192 kS/s
```

Then drop `~/hdrx-bands/mini` or `~/hdrx-bands/hf` on the HDRx window, or
`hdrx -r ~/hdrx-bands/mini 97.1`. Each recording takes a few minutes to make
and is 50–430 MB.

The stations, in the specs: Mini FM, WAAA-FM 97.1 (HD, 2 programs), 97.5
(analog), WBBB-FM 98.1 (HD), WCCC-FM 98.7 (HD, 3 programs), 99.1 (analog);
Mini AM, WDDD 980 (HD), 1030 (analog); HF+ FM, WFFF-FM 97.7 (HD, 2
programs), WGGG-FM 98.1 (HD); HF+ AM, WHHH 960 (HD), 1000 (analog), WIII
1030 (HD), 1070 (analog).
