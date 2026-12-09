// Unit tests for HDRx's DSP and support code. Run: build/hdrx_tests
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "dsp/aligner.h"
#include "dsp/analog.h"
#include "dsp/fft.h"
#include "dsp/firdes.h"
#include "dsp/resampler.h"
#include "radio/band.h"
#include "radio/mixer.h"
#include "util/json.h"
#include "util/ring.h"
#include "util/wav.h"

using namespace hdrx;
using cf = std::complex<float>;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                     \
    do {                                                     \
        if (cond) g_pass++;                                  \
        else {                                               \
            g_fail++;                                        \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
            printf(__VA_ARGS__);                             \
            printf("\n");                                    \
        }                                                    \
    } while (0)

// power of a tone at f in x (rate fs), via correlation
static double tone_power(const std::vector<cf> &x, double f, double fs, size_t skip)
{
    std::complex<double> acc = 0;
    size_t n = 0;
    for (size_t i = skip; i < x.size(); i++, n++) {
        double ph = -2 * M_PI * f * (double)i / fs;
        acc += std::complex<double>(x[i].real(), x[i].imag()) * std::complex<double>(std::cos(ph), std::sin(ph));
    }
    return n ? std::norm(acc / (double)n) : 0;
}

static double total_power(const std::vector<cf> &x, size_t skip)
{
    double p = 0;
    size_t n = 0;
    for (size_t i = skip; i < x.size(); i++, n++) p += std::norm(x[i]);
    return n ? p / n : 0;
}

static std::vector<cf> tone(double f, double fs, size_t n, double phase = 0)
{
    std::vector<cf> x(n);
    for (size_t i = 0; i < n; i++) {
        double ph = 2 * M_PI * f * i / fs + phase;
        x[i] = cf((float)std::cos(ph), (float)std::sin(ph));
    }
    return x;
}

static void test_chain(double in_rate, double out_rate, double pass, double stop, const char *label)
{
    dsp::ResampleChain ch;
    ch.init(in_rate, out_rate, pass, stop, 80);
    // in-band tone: passes at unit gain, clean
    for (double f : {pass * 0.9, -pass * 0.5, 1000.0}) {
        auto x = tone(f, in_rate, (size_t)(in_rate * 0.2));
        std::vector<cf> y;
        for (size_t i = 0; i < x.size(); i += 7777) ch.process(&x[i], std::min<size_t>(7777, x.size() - i), y);
        size_t skip = y.size() / 4;
        double pt = tone_power(y, f, out_rate, skip), pa = total_power(y, skip);
        double snr = 10 * std::log10(pt / std::max(pa - pt, 1e-30));
        CHECK(std::fabs(10 * std::log10(pt)) < 0.1, "%s: tone %.0f Hz gain %.3f dB", label, f, 10 * std::log10(pt));
        CHECK(snr > 65, "%s: tone %.0f Hz SNR %.1f dB", label, f, snr);
        double expect = (double)x.size() * out_rate / in_rate;
        CHECK(std::fabs((double)y.size() - expect) < 64, "%s: %zu outputs, expected %.0f", label, y.size(), expect);
        ch.reset();
    }
    // a tone that would alias into the passband must be suppressed
    double fa = out_rate - pass * 0.5;
    if (fa < in_rate / 2) {
        auto x = tone(fa, in_rate, (size_t)(in_rate * 0.2));
        std::vector<cf> y;
        ch.process(x.data(), x.size(), y);
        double p = total_power(y, y.size() / 4);
        CHECK(10 * std::log10(p + 1e-30) < -70, "%s: alias tone %.0f Hz at %.1f dB", label, fa, 10 * std::log10(p + 1e-30));
        ch.reset();
    }
    printf("  chain %-26s %s\n", label, ch.describe().c_str());
}

static void test_resamplers()
{
    test_chain(3e6, 744187.5, 210e3, 290e3, "Mini 3 MS/s -> FM");
    test_chain(6e6, 744187.5, 210e3, 290e3, "Mini 6 MS/s -> FM");
    test_chain(2.5e6, 744187.5, 210e3, 290e3, "R2 2.5 MS/s -> FM");
    test_chain(10e6, 744187.5, 210e3, 290e3, "R2 10 MS/s -> FM");
    test_chain(912e3, 744187.5, 210e3, 290e3, "HF+ 912 kS/s -> FM");
    test_chain(768e3, 744187.5, 210e3, 290e3, "HF+ 768 kS/s -> FM");
    test_chain(192e3, 46511.71875, 15.5e3, 21e3, "HF+ 192 kS/s -> AM");
    test_chain(3e6, 46511.71875, 15.5e3, 21e3, "Mini 3 MS/s -> AM");
    test_chain(1488375, 744187.5, 210e3, 290e3, "nrsc5 cu8 -> FM");
    test_chain(1488375, 46511.71875, 15.5e3, 21e3, "nrsc5 cu8 -> AM");
}

static void test_stepscale()
{
    // the audio drift resampler: 44.1 kHz in, slightly faster consumption, pitch unchanged audibly
    dsp::ResamplerC rs;
    rs.init(44100, 44100 * (1 + 1e-7), 19000, 21500, 70, 64);
    rs.set_step_scale(1.0005);
    std::vector<float> in(44100 * 2), out;
    for (int i = 0; i < 44100; i++) {
        in[2 * i] = (float)std::sin(2 * M_PI * 1000 * i / 44100.0);
        in[2 * i + 1] = in[2 * i];
    }
    rs.process(in.data(), 44100, out);
    double expect = 44100 / 1.0005;
    CHECK(std::fabs(out.size() / 2.0 - expect) < 80, "step scale: %zu frames, expected %.0f", out.size() / 2, expect);
}

static void test_fft()
{
    dsp::Fft f(1024);
    std::vector<cf> x = tone(100.0 * 48000 / 1024, 48000, 1024);
    f.forward(x.data());
    int peak = 0;
    for (int i = 1; i < 1024; i++)
        if (std::abs(x[i]) > std::abs(x[peak])) peak = i;
    CHECK(peak == 100, "FFT peak at bin %d", peak);
    CHECK(std::fabs(std::abs(x[100]) - 1024) < 1, "FFT magnitude %.2f", std::abs(x[100]));
}

static void test_band()
{
    Band b;
    double hz;
    CHECK(parse_frequency("90.9", b, hz) && b == Band::FM && std::fabs(hz - 90.9e6) < 1, "90.9");
    CHECK(parse_frequency("1070", b, hz) && b == Band::AM && std::fabs(hz - 1070e3) < 1, "1070");
    CHECK(parse_frequency("1.07M", b, hz) && b == Band::AM && std::fabs(hz - 1070e3) < 1, "1.07M");
    CHECK(parse_frequency("98100000", b, hz) && b == Band::FM && std::fabs(hz - 98.1e6) < 1, "Hz");
    CHECK(format_frequency(Band::FM, 90.9e6) == "90.9 MHz", "%s", format_frequency(Band::FM, 90.9e6).c_str());
    CHECK(format_frequency(Band::AM, 1070e3) == "1070 kHz", "%s", format_frequency(Band::AM, 1070e3).c_str());
    BandPlan fm = band_plan(Band::FM);
    CHECK(band_channels(fm).size() == 101, "%zu FM channels", band_channels(fm).size());
    CHECK(std::fabs(step_channel(fm, 90.9e6, 1) - 91.1e6) < 1, "step up");
    CHECK(std::fabs(step_channel(fm, 107.9e6, 1) - 87.9e6) < 1, "wrap");
    BandPlan am = band_plan(Band::AM);
    CHECK(band_channels(am).size() == 118, "%zu AM channels", band_channels(am).size());
}

static void test_json()
{
    Json j = Json::parse("{\"a\": 1.5, \"b\": [1, 2, \"x\\u00e9\"], \"c\": {\"d\": true}}");
    CHECK(j.is_object() && j.at("a").num() == 1.5, "json a");
    CHECK(j.at("b").size() == 3 && j.at("b")[2].str() == "x\xc3\xa9", "json b");
    CHECK(j.at("c").at("d").boolean(), "json c");
    Json k = Json::parse(j.dump(1));
    CHECK(k.dump() == j.dump(), "json round trip");
}

static void test_ring()
{
    SpscRing<int> r(8);
    int a[6] = {1, 2, 3, 4, 5, 6}, b[8];
    CHECK(r.write(a, 6) == 6, "ring write");
    CHECK(r.read(b, 4) == 4 && b[3] == 4, "ring read");
    CHECK(r.write(a, 6) == 6, "ring wrap write");
    CHECK(r.read(b, 8) == 8 && b[0] == 5 && b[7] == 6, "ring wrap read %d %d", b[0], b[7]);
}

// FM stereo demodulator: synthesise MPX with L = 1 kHz, R = 3 kHz and check separation
static void test_fm_stereo()
{
    const double fs = 744187.5;
    const size_t n = (size_t)(fs * 2.0);
    std::vector<cf> x(n);
    double ph = 0;
    const double kf = 2 * M_PI * 75e3 / fs;
    for (size_t i = 0; i < n; i++) {
        double t = i / fs;
        double l = 0.4 * std::sin(2 * M_PI * 1000 * t), r = 0.4 * std::sin(2 * M_PI * 3000 * t);
        double mpx = 0.45 * (l + r) + 0.45 * (l - r) * std::sin(2 * M_PI * 38000 * t) + 0.09 * std::sin(2 * M_PI * 19000 * t);
        ph += kf * mpx;
        x[i] = cf((float)std::cos(ph), (float)std::sin(ph));
    }
    dsp::FmStereoDemod d;
    d.init(fs, 44100);
    d.set_deemphasis_us(0);
    std::vector<float> out;
    for (size_t i = 0; i < n; i += 2160) d.process(&x[i], std::min<size_t>(2160, n - i), out);
    size_t frames = out.size() / 2, skip = frames * 3 / 4;   // after the stereo blend has settled
    auto pw = [&](int ch, double f) {
        std::complex<double> acc = 0;
        for (size_t i = skip; i < frames; i++)
            acc += (double)out[2 * i + ch] * std::exp(std::complex<double>(0, -2 * M_PI * f * i / 44100.0));
        return std::norm(acc / (double)(frames - skip));
    };
    double l1 = pw(0, 1000), l3 = pw(0, 3000), r1 = pw(1, 1000), r3 = pw(1, 3000);
    double sep_l = 10 * std::log10(l1 / (l3 + 1e-20)), sep_r = 10 * std::log10(r3 / (r1 + 1e-20));
    auto st = d.status();
    CHECK(st.pilot_locked, "pilot not locked (pilot %.3f)", st.pilot);
    CHECK(sep_l > 40 && sep_r > 40, "stereo separation L %.1f dB, R %.1f dB", sep_l, sep_r);
    CHECK(std::fabs(frames - 88200.0) < 200, "FM output %zu frames", frames);
    printf("  FM stereo: separation L %.1f dB R %.1f dB, pilot %.3f, noise %.1f dB\n", sep_l, sep_r, st.pilot, st.noise_db);
}

static void test_am()
{
    const double fs = 46511.71875;
    const size_t n = (size_t)(fs * 1.5);
    std::vector<cf> x(n);
    std::mt19937 rng(3);
    std::normal_distribution<float> g(0, 1);
    for (size_t i = 0; i < n; i++) {
        double t = i / fs;
        double a = 0.3 * (1 + 0.6 * std::sin(2 * M_PI * 800 * t));
        double ph = 2 * M_PI * 37.0 * t + 0.7;   // 37 Hz carrier offset
        // quadrature interference that a synchronous detector rejects
        double q = 0.05 * std::sin(2 * M_PI * 2500 * t);
        std::complex<double> s = std::complex<double>(a, q) * std::exp(std::complex<double>(0, ph));
        x[i] = cf((float)s.real() + 0.002f * g(rng), (float)s.imag() + 0.002f * g(rng));
    }
    dsp::AmSyncDemod d;
    d.init(fs, 44100, 5000);
    std::vector<float> out;
    for (size_t i = 0; i < n; i += 270) d.process(&x[i], std::min<size_t>(270, n - i), out);
    auto st = d.status();
    size_t frames = out.size() / 2, skip = frames / 2;
    auto pw = [&](double f) {
        std::complex<double> acc = 0;
        for (size_t i = skip; i < frames; i++) acc += (double)out[2 * i] * std::exp(std::complex<double>(0, -2 * M_PI * f * i / 44100.0));
        return std::norm(acc / (double)(frames - skip));
    };
    double p800 = pw(800), p2500 = pw(2500);
    CHECK(st.carrier_locked, "AM carrier not locked");
    CHECK(std::fabs(st.carrier_offset_hz - 37) < 2, "AM carrier offset %.1f Hz", st.carrier_offset_hz);
    CHECK(10 * std::log10(p800 / (p2500 + 1e-20)) > 30, "AM quadrature rejection %.1f dB", 10 * std::log10(p800 / (p2500 + 1e-20)));
    printf("  AM: offset %.1f Hz, 800 Hz tone %.1f dB, quadrature 2.5 kHz %.1f dB\n", st.carrier_offset_hz,
           10 * std::log10(p800), 10 * std::log10(p2500 + 1e-20));
}

// The aligner finds a known lag between two copies of noise-like audio
static void test_aligner()
{
    const double rate = 44100;
    const double lag = 3.217;
    const size_t n = (size_t)(rate * 16);
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> u(-1, 1);
    std::vector<float> src(n + (size_t)(lag * rate) + 10);
    float env = 0.3f;
    for (size_t i = 0; i < src.size(); i++) {
        if (i % 2205 == 0) env = 0.05f + 0.6f * (u(rng) * 0.5f + 0.5f);
        src[i] = env * u(rng);
    }
    size_t L = (size_t)std::llround(lag * rate);
    std::vector<float> a(n), d(n);
    for (size_t i = 0; i < n; i++) {
        d[i] = src[i + L];          // digital is ahead
        a[i] = 0.7f * src[i];       // analog lags, 3 dB quieter
    }
    dsp::Aligner al;
    al.init(rate, -2, 10, 6);
    dsp::Aligner::Result r;
    bool got = false;
    for (size_t i = 0; i + 256 <= n; i += 256) {
        al.push(&a[i], &d[i], 256, true, true);
        if (al.update(r, 4.0)) got = true;
    }
    CHECK(got && r.valid, "aligner gave no result");
    CHECK(std::fabs(r.lag_s - lag) < 0.002, "aligner lag %.4f s (expected %.4f), score %.2f/%.2f", r.lag_s, lag, r.score, r.fine_score);
    CHECK(std::fabs(r.level_db - 3.1) < 0.5, "aligner level %.2f dB", r.level_db);
    printf("  aligner: lag %.4f s (true %.4f), envelope %.2f, waveform %.2f, level %+.2f dB\n", r.lag_s, lag, r.score,
           r.fine_score, r.level_db);
}

static void test_mixer()
{
    // analog only, then digital arriving: the mixer must switch to digital after the lag
    Mixer m;
    m.reset(false);
    MixerConfig c;
    c.volume = 1;
    c.auto_align = false;
    c.auto_level = false;
    m.set_config(c);
    m.set_default_lag(1.0);
    std::vector<float> got;
    m.set_output([&](const float *lr, size_t n) { got.insert(got.end(), lr, lr + 2 * n); });
    std::vector<float> a(2 * 2048, 0.25f);
    std::vector<int16_t> d(2 * 2048, 16384);
    for (int blk = 0; blk < 200; blk++) {   // ~9.3 s
        m.push_analog(a.data(), 2048);
        if (blk >= 40) m.push_digital(0, d.data(), 2048, true);
        m.flush();
    }
    auto st = m.status();
    CHECK(st.source == AudioSource::Digital, "mixer source %s", audio_source_name(st.source));
    CHECK(!got.empty() && std::fabs(got[got.size() - 2] - 0.5f) < 1e-3, "last sample %.3f", got.empty() ? -1 : got[got.size() - 2]);
    // early output is analog
    CHECK(got.size() > 44100 * 2 * 2 && std::fabs(got[2 * 44100 * 2] - 0.25f) < 1e-3, "early sample %.3f", got.size() > 44100 * 4 ? got[44100 * 4] : -1);
}

static void test_wav()
{
    const char *p = "/tmp/hdrx_test.wav";
    WavWriter w;
    CHECK(w.open(p, 48000, 2, 16), "wav open");
    float x[8] = {0, 0.5f, -0.5f, 1, 0, 0, 0.25f, -0.25f};
    w.write_float(x, 4);
    w.close();
    WavInfo i = read_wav_header(p);
    CHECK(i.ok && i.channels == 2 && i.sample_rate == 48000 && i.data_size == 16, "wav header");
    CHECK(center_from_filename("baseband_98100000Hz_12-00-00_29-11-2026.wav") == 98100000, "SDR++ name");
    CHECK(center_from_filename("SDRSharp_20261129_170000Z_1070000Hz_IQ.wav") == 1070000, "SDR# name");
    CHECK(center_from_filename("HDSDR_20261129_170000Z_1070kHz_RF.wav") == 1070000, "HDSDR name");
}

int main()
{
    printf("HDRx unit tests\n");
    test_ring();
    test_json();
    test_band();
    test_fft();
    test_wav();
    test_resamplers();
    test_stepscale();
    test_fm_stereo();
    test_am();
    test_aligner();
    test_mixer();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
