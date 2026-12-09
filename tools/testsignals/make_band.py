#!/usr/bin/env python3
"""
make_band.py - build a "band recording" for HDRx's virtual tuner: several
stations made with hdgen.py, each at its own frequency, summed into one
cs16 I/Q file with a JSON sidecar.

    make_band.py spec.json outdir

spec.json:
    {"name": "fm_band", "rate": 3000000, "center_hz": 98000000, "seconds": 24,
     "noise_dbfs": -75,
     "stations": [
        {"mode": "fm", "freq_hz": 97100000, "level": 0.12, "args": ["--programs", "2", "--call", "WAAA-FM"]},
        {"mode": "fm", "freq_hz": 97500000, "level": 0.05, "args": ["--lsb-db", "-200", "--usb-db", "-200"]}
     ]}

Each station's arguments go to hdgen.py. Needs GNU Radio + gr-nrsc5 + numpy.
"""

import json
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


def local_paths(args):
    """File arguments may be relative to this directory (specs/ uses audio/... and assets/...)."""
    out = []
    for a in args:
        a = str(a)
        if any(ext in a for ext in (".wav", ".png", ".jpg")):
            a = ",".join(p if os.path.isabs(p) else os.path.join(HERE, p) for p in a.split(","))
        out.append(a)
    return out


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    spec = json.load(open(sys.argv[1]))
    out = sys.argv[2]
    os.makedirs(out, exist_ok=True)
    rate = float(spec["rate"])
    center = float(spec["center_hz"])
    secs = float(spec["seconds"])
    n = int(rate * secs)
    parts = []
    for i, st in enumerate(spec["stations"]):
        tmp = os.path.join(out, "_station%d.cf32" % i)
        cmd = [sys.executable, os.path.join(HERE, "hdgen.py"), st["mode"], tmp,
               "--rate", str(rate), "--offset", str(st["freq_hz"] - center),
               "--seconds", str(secs), "--level", str(st.get("level", 0.1)),
               "--seed", str(11 + i)] + local_paths(st.get("args", []))
        print("station %d: %s" % (i, " ".join(cmd[2:])), flush=True)
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
        parts.append(tmp)
    name = spec.get("name", "band")
    path = os.path.join(out, name + ".cs16")
    rng = np.random.default_rng(1)
    noise = 10 ** (spec.get("noise_dbfs", -80) / 20) / np.sqrt(2)
    chunk = 1 << 20
    peak = 0.0
    with open(path, "wb") as fo:
        files = [open(p, "rb") for p in parts]
        done = 0
        while done < n:
            k = min(chunk, n - done)
            acc = (rng.standard_normal(k) + 1j * rng.standard_normal(k)) * noise
            for f in files:
                x = np.frombuffer(f.read(8 * k), dtype=np.complex64)
                acc[: len(x)] += x
            peak = max(peak, float(np.max(np.abs(acc.real))), float(np.max(np.abs(acc.imag))))
            iq = np.empty(2 * k, dtype=np.int16)
            iq[0::2] = np.clip(np.round(acc.real * 32767), -32767, 32767)
            iq[1::2] = np.clip(np.round(acc.imag * 32767), -32767, 32767)
            fo.write(iq.tobytes())
            done += k
        for f in files:
            f.close()
    for p in parts:
        os.remove(p)
        if os.path.exists(p + ".json"):
            os.remove(p + ".json")
    side = {"file": os.path.basename(path), "format": "cs16", "sample_rate": rate, "center_hz": center,
            "label": spec.get("label", name), "seconds": secs,
            "stations": [{"freq_hz": s["freq_hz"], "mode": s["mode"], "args": s.get("args", [])} for s in spec["stations"]]}
    with open(path + ".json", "w") as f:
        json.dump(side, f, indent=1)
    vj = os.path.join(out, "virtual.json")
    if spec.get("device") and not os.path.exists(vj):
        # which receiver the folder imitates (its tuning range and sample rates)
        with open(vj, "w") as f:
            json.dump({"device": spec["device"], "noise_dbfs": -100}, f)
    print("wrote %s (%.0f s, peak %.3f)" % (path, secs, peak))


if __name__ == "__main__":
    main()
