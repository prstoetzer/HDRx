#!/usr/bin/env python3
"""
hdgen.py - make NRSC-5 (HD Radio) test signals with GNU Radio and gr-nrsc5.

Writes one station as complex baseband IQ at any sample rate, optionally
shifted by a frequency offset, with the analog host (FM stereo or AM) delayed
by the diversity delay the way a real exciter does it.

    hdgen.py fm out.cf32 --rate 3000000 --programs 2 --call WXYZ-FM
    hdgen.py am out.cf32 --rate 192000 --call WXYZ

Needs GNU Radio 3.10 and gr-nrsc5 (https://github.com/argilo/gr-nrsc5), which
in turn needs the HDC encoder from https://github.com/argilo/fdk-aac
(branch hdc-encoder). Only the test tools need these; HDRx itself does not.

Output is raw interleaved float32 I/Q ("cf32"). A JSON sidecar
(<out>.json) records the sample rate, offset and station details, which
tests/compose_band.py and HDRx's virtual tuner read.
"""

import argparse
import json
import math
import os
import sys
import time

import pmt
from gnuradio import analog, blocks, fft, filter, gr
from gnuradio.fft import window
from gnuradio.filter import firdes, pfb

import nrsc5

HERE = os.path.dirname(os.path.abspath(__file__))
FM_NATIVE = 744187.5
AM_NATIVE = 46511.71875
AUDIO_RATE = 44100


def program_type(name):
    return getattr(nrsc5.program_type, name.upper())


def post_meta(block, text):
    data = list(text.encode("utf-8"))
    block._post(pmt.intern("set_meta"),
                pmt.cons(pmt.PMT_NIL, pmt.init_u8vector(len(data), data)))


class FmStation(gr.top_block):
    def __init__(self, a):
        gr.top_block.__init__(self, "hdgen fm", catch_exceptions=True)
        n = a.programs
        rate = a.rate

        # ---- digital: HDC + PSD per program, SIS/SIG, LOT, L2, L1 (MP1)
        names = ["MPS"] + ["SPS%d" % i for i in range(1, n)]
        types = [program_type(t) for t in (a.types.split(",") * 8)[:n]]
        sis = nrsc5.sis_encoder(
            mode=nrsc5.pids_mode.FM, short_name=a.call, slogan=a.slogan,
            message=a.message, program_names=names, program_types=types,
            data_types=[], data_mime_types=[], latitude=a.lat,
            longitude=a.lon, altitude=a.alt, country_code="US",
            fcc_facility_id=a.facility)
        l2 = nrsc5.l2_encoder(n, 0, 146176, a.data_bytes, nrsc5.blend.ENABLE,
                              ccc_width=24)
        l1 = nrsc5.l1_fm_encoder(1)
        self.l2 = l2
        bitrates = [int(x) for x in (a.bitrates.split(",") * 8)[:n]]
        titles = (a.titles.split("|") * 8)[:n]
        artists = (a.artists.split("|") * 8)[:n]
        wavs = (a.wav.split(",") * 8)[:n]
        self.lots = []
        for p in range(n):
            src = blocks.wavfile_source(wavs[p], True)
            # each program gets its own audio: shift the start so they differ
            skip = blocks.skiphead(gr.sizeof_float, int(AUDIO_RATE * 3.1 * p))
            skip_r = blocks.skiphead(gr.sizeof_float, int(AUDIO_RATE * 3.1 * p))
            hdc = nrsc5.hdc_encoder(2, bitrates[p])
            self.connect((src, 0), skip, (hdc, 0))
            self.connect((src, 1 if src.channels() > 1 else 0), skip_r, (hdc, 1))
            self.connect(hdc, (l2, p))
            psd = nrsc5.psd_encoder(p, titles[p], artists[p], 128)
            self.connect(psd, (l2, n + p))
            self.msg_connect((l1, "clock"), (psd, "clock"))
            art_lot = 1000 + 10 * p
            logo_lot = 1001 + 10 * p
            if a.art:
                art = nrsc5.lot_encoder(a.art, art_lot, 0x1000 + 2 * p)
                self.msg_connect((l2, "ready"), (art, "ready"))
                self.msg_connect((art, "aas"), (l2, "aas"))
                self.lots.append(art)
                post_meta(psd, "lot%d\n" % art_lot)
            if a.logo:
                logo = nrsc5.lot_encoder(a.logo, logo_lot, 0x1001 + 2 * p)
                self.msg_connect((l2, "ready"), (logo, "ready"))
                self.msg_connect((logo, "aas"), (l2, "aas"))
                self.lots.append(logo)
        self.msg_connect((l1, "clock"), (sis, "clock"))
        self.msg_connect((l2, "ready"), (sis, "ready"))
        self.msg_connect((sis, "aas"), (l2, "aas"))
        self.connect(l2, (l1, 0))
        self.connect(sis, (l1, 1))

        # OFDM: per-bin power, IFFT, cyclic extension + pulse shaping, inversion
        k = math.sqrt((135 / 128) * (1 / 2) * (1 / 191))
        scale = blocks.multiply_const_vcc(
            [10 ** (a.lsb_db / 20) * k] * 1024 + [10 ** (a.usb_db / 20) * k] * 1024)
        ifft = fft.fft_vcc(2048, False, window.rectangular(2048), True, 1)
        rep = blocks.repeat(gr.sizeof_gr_complex * 2048, 2)
        v2s = blocks.vector_to_stream(gr.sizeof_gr_complex, 2048)
        keep = blocks.keep_m_in_n(gr.sizeof_gr_complex, 2160, 4096, 0)
        shape = blocks.vector_source_c(
            [math.sin(math.pi / 2 * i / 112) for i in range(112)] + [1] * (2048 - 112)
            + [math.cos(math.pi / 2 * i / 112) for i in range(112)], True, 1, [])
        mul = blocks.multiply_cc(1)
        conj = blocks.conjugate_cc()
        self.connect(l1, scale, ifft, rep, v2s, keep, (mul, 1))
        self.connect(shape, (mul, 0))
        self.connect(mul, conj)
        digital = conj                                   # at 744187.5 S/s

        add = blocks.add_cc(1)
        self.connect(digital, (add, 0))

        # ---- analog host: FM stereo MPX, delayed by the diversity delay
        nin = 1
        if a.analog != "none":
            mpx_rate = AUDIO_RATE * 4                    # 176400
            src = blocks.wavfile_source(wavs[0], True)
            delay_l = blocks.delay(gr.sizeof_float, int(AUDIO_RATE * a.delay))
            delay_r = blocks.delay(gr.sizeof_float, int(AUDIO_RATE * a.delay))
            pre_l = analog.fm_preemph(AUDIO_RATE, 75e-6)
            pre_r = analog.fm_preemph(AUDIO_RATE, 75e-6)
            up_l = filter.rational_resampler_fff(4, 1)
            up_r = filter.rational_resampler_fff(4, 1)
            self.connect((src, 0), delay_l, pre_l, up_l)
            self.connect((src, 1 if src.channels() > 1 else 0), delay_r, pre_r, up_r)
            gain = blocks.multiply_const_ff(0.45 * a.audio_gain)
            if a.analog == "stereo":
                lpr = blocks.add_ff(1)
                lmr = blocks.sub_ff(1)
                self.connect(up_l, (lpr, 0)); self.connect(up_r, (lpr, 1))
                self.connect(up_l, (lmr, 0)); self.connect(up_r, (lmr, 1))
                # pilot and subcarrier cross zero together with positive slope (47 CFR 73.322)
                c38 = analog.sig_source_f(mpx_rate, analog.GR_SIN_WAVE, 38000, 1, 0)
                p19 = analog.sig_source_f(mpx_rate, analog.GR_SIN_WAVE, 19000, 0.1, 0)
                dsb = blocks.multiply_ff(1)
                self.connect(lmr, (dsb, 0)); self.connect(c38, (dsb, 1))
                mpx = blocks.add_ff(1)
                self.connect(lpr, gain, (mpx, 0))
                g2 = blocks.multiply_const_ff(0.45 * a.audio_gain)
                self.connect(dsb, g2, (mpx, 1))
                self.connect(p19, (mpx, 2))
            else:
                mpx = blocks.add_ff(1)
                self.connect(up_l, (mpx, 0)); self.connect(up_r, (mpx, 1))
                mpx2 = blocks.multiply_const_ff(0.45 * a.audio_gain)
                self.connect(mpx, mpx2)
                mpx = mpx2
            # MPX at 176400 -> 744187.5 (x135/32), then FM with 75 kHz peak deviation
            up = filter.rational_resampler_fff(135, 32)
            fmmod = analog.frequency_modulator_fc(2 * math.pi * 75e3 / FM_NATIVE)
            lpf = filter.fir_filter_ccf(1, firdes.low_pass(1, FM_NATIVE, 110e3, 20e3,
                                                           window.WIN_HAMMING, 6.76))
            self.connect(mpx, up, fmmod, lpf, (add, nin))
            nin += 1

        if a.snr is not None:
            amp = 10 ** ((max(a.lsb_db, a.usb_db) - a.snr) / 20) * math.sqrt(2048 / 191)
            noise = analog.noise_source_c(analog.GR_GAUSSIAN, amp, a.seed)
            self.connect(noise, (add, nin))
            nin += 1

        finish(self, a, add, FM_NATIVE, rate)


class AmStation(gr.top_block):
    def __init__(self, a):
        gr.top_block.__init__(self, "hdgen am", catch_exceptions=True)
        rate = a.rate
        types = [program_type(a.types.split(",")[0])]
        sis = nrsc5.sis_encoder(
            mode=nrsc5.pids_mode.AM, short_name=a.call, slogan=a.slogan,
            message=a.message, program_names=["MPS"], program_types=types,
            data_types=[], data_mime_types=[], latitude=a.lat,
            longitude=a.lon, altitude=a.alt, country_code="US",
            fcc_facility_id=a.facility)
        psd = nrsc5.psd_encoder(0, a.titles.split("|")[0], a.artists.split("|")[0], 64)
        l2a = nrsc5.l2_encoder(1, 0, 3750, 4, nrsc5.blend.ENABLE, ccc_width=1)
        l2d = nrsc5.l2_encoder(0, 0, 24000, 2048, nrsc5.blend.ENABLE, ccc_width=24)
        l1 = nrsc5.l1_am_encoder(1, rdb=0, hpp=0, pl=0, aab=0)
        hdc = nrsc5.hdc_encoder(1, int(a.bitrates.split(",")[0]))
        wav = a.wav.split(",")[0]
        src = blocks.wavfile_source(wav, True)
        self.connect((src, 0), hdc, (l2a, 0))
        self.connect(psd, (l2a, 1))
        self.lots = []
        if a.art:
            art = nrsc5.lot_encoder(a.art, 1000, 0x1000)
            self.msg_connect((l2d, "ready"), (art, "ready"))
            self.msg_connect((art, "aas"), (l2d, "aas"))
            self.lots.append(art)
            post_meta(psd, "lot1000\n")
        if a.logo:
            logo = nrsc5.lot_encoder(a.logo, 1001, 0x1001)
            self.msg_connect((l2d, "ready"), (logo, "ready"))
            self.msg_connect((logo, "aas"), (l2d, "aas"))
            self.lots.append(logo)
        self.msg_connect((l1, "clock"), (l2d, "clock"))
        self.msg_connect((l1, "clock"), (psd, "clock"))
        self.msg_connect((l1, "clock"), (sis, "clock"))
        self.msg_connect((l2a, "ready"), (sis, "ready"))
        self.msg_connect((sis, "aas"), (l2a, "aas"))
        self.connect(sis, (l1, 0))
        self.connect(l2a, (l1, 1))
        self.connect(l2d, (l1, 2))
        ifft = fft.fft_vcc(256, False, window.rectangular(256), True, 1)
        shaper = nrsc5.am_pulse_shaper()
        dig_gain = blocks.multiply_const_cc(10 ** (a.digital_db / 20))
        self.connect(l1, ifft, shaper, dig_gain)
        add = blocks.add_cc(1)
        self.connect(dig_gain, (add, 0))
        nin = 1
        if a.analog != "none":
            src2 = blocks.wavfile_source(wav, True)
            delay = blocks.delay(gr.sizeof_float, int(AUDIO_RATE * a.delay))
            lpf = filter.fir_filter_fff(1, firdes.low_pass(1, AUDIO_RATE, 4500, 1000,
                                                           window.WIN_HAMMING, 6.76))
            mod = blocks.multiply_const_ff(0.8 * a.audio_gain)
            carrier = blocks.add_const_ff(1)
            f2c = blocks.float_to_complex(1)
            rs = pfb.arb_resampler_ccf(AM_NATIVE / AUDIO_RATE, taps=None, flt_size=32)
            self.connect(src2, delay, lpf, mod, carrier, f2c, rs, (add, nin))
            nin += 1
        if a.snr is not None:
            # carrier-to-noise ratio in 20 kHz
            amp = math.sqrt(10 ** (-a.snr / 10) * AM_NATIVE / 20e3)
            noise = analog.noise_source_c(analog.GR_GAUSSIAN, amp, a.seed)
            self.connect(noise, (add, nin))
        finish(self, a, add, AM_NATIVE, rate)


def finish(tb, a, src, native, rate):
    out = src
    if abs(rate - native) > 1e-6:
        rs = pfb.arb_resampler_ccf(rate / native, taps=None, flt_size=64, atten=100)
        tb.connect(out, rs)
        out = rs
    if a.offset:
        rot = blocks.rotator_cc(2 * math.pi * a.offset / rate, False)
        tb.connect(out, rot)
        out = rot
    level = blocks.multiply_const_cc(a.level)
    head = blocks.head(gr.sizeof_gr_complex, int(rate * a.seconds))
    sink = blocks.file_sink(gr.sizeof_gr_complex, a.out, False)
    sink.set_unbuffered(False)
    tb.connect(out, level, head, sink)
    tb.head = head
    tb.nitems = int(rate * a.seconds)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["fm", "am"])
    ap.add_argument("out", help="output file (raw cf32)")
    ap.add_argument("--rate", type=float, default=None,
                    help="output sample rate (default: native 744187.5 FM / 46511.71875 AM)")
    ap.add_argument("--offset", type=float, default=0.0, help="frequency offset in Hz")
    ap.add_argument("--seconds", type=float, default=30.0)
    ap.add_argument("--programs", type=int, default=1, help="audio programs (FM: 1-4)")
    ap.add_argument("--call", default=None, help="station short name, e.g. WXYZ-FM")
    ap.add_argument("--slogan", default="Test signal from hdgen.py")
    ap.add_argument("--message", default="Generated with GNU Radio and gr-nrsc5")
    ap.add_argument("--types", default="news,classical,jazz,rock")
    ap.add_argument("--bitrates", default=None, help="kbit/s per program, e.g. 48000,24000")
    ap.add_argument("--titles", default="Test Title One|Second Program|Third|Fourth")
    ap.add_argument("--artists", default="Test Artist|HD2 Artist|HD3 Artist|HD4 Artist")
    ap.add_argument("--wav", default=os.path.join(HERE, "audio", "music.wav"),
                    help="44.1 kHz WAV per program, comma separated")
    ap.add_argument("--art", default=os.path.join(HERE, "images", "album_art.jpg"))
    ap.add_argument("--logo", default=os.path.join(HERE, "images", "logo.png"))
    ap.add_argument("--analog", choices=["stereo", "mono", "none"], default=None)
    ap.add_argument("--delay", type=float, default=None,
                    help="diversity delay of the analog audio, seconds (FM 4.458, AM 5.5)")
    ap.add_argument("--lsb-db", type=float, default=-20.0, help="FM lower sideband power, dBc")
    ap.add_argument("--usb-db", type=float, default=-20.0, help="FM upper sideband power, dBc")
    ap.add_argument("--digital-db", type=float, default=0.0, help="AM digital gain, dB")
    ap.add_argument("--snr", type=float, default=None,
                    help="FM: SNR per sideband, dB; AM: C/N in 20 kHz, dB (default: no noise)")
    ap.add_argument("--audio-gain", type=float, default=1.0)
    ap.add_argument("--data-bytes", type=int, default=4000)
    ap.add_argument("--level", type=float, default=0.25, help="output scale")
    ap.add_argument("--lat", type=float, default=38.8816)
    ap.add_argument("--lon", type=float, default=-77.0910)
    ap.add_argument("--alt", type=float, default=100.0)
    ap.add_argument("--facility", type=int, default=12345)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    fm = a.mode == "fm"
    if a.rate is None:
        a.rate = FM_NATIVE if fm else AM_NATIVE
    if a.call is None:
        a.call = "WXYZ-FM" if fm else "WXYZ"
    if a.bitrates is None:
        a.bitrates = "48000,24000,16000,16000" if fm else "17900"
    if a.analog is None:
        a.analog = "stereo" if fm else "mono"
    if a.delay is None:
        a.delay = 4.458 if fm else 5.5
    if not fm:
        a.programs = 1
    a.art = a.art if a.art and os.path.exists(a.art) else None
    a.logo = a.logo if a.logo and os.path.exists(a.logo) else None

    tb = FmStation(a) if fm else AmStation(a)
    # run until the file is complete; some flowgraphs never finish on their own
    tb.start()
    while tb.head.nitems_written(0) < tb.nitems:
        time.sleep(0.1)
    time.sleep(0.2)
    tb.stop()
    tb.wait()
    meta = {
        "format": "cf32", "sample_rate": a.rate, "offset_hz": a.offset,
        "mode": a.mode, "call": a.call, "programs": a.programs,
        "seconds": a.seconds, "analog": a.analog, "diversity_delay": a.delay,
        "snr": a.snr, "titles": a.titles.split("|")[:a.programs],
        "artists": a.artists.split("|")[:a.programs],
    }
    with open(a.out + ".json", "w") as f:
        json.dump(meta, f, indent=1)
    print("wrote %s (%.1f s at %.2f S/s)" % (a.out, a.seconds, a.rate))


if __name__ == "__main__":
    main()
