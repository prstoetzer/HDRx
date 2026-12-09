#include "util/wav.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <regex>
#include <vector>

#include "util/paths.h"

namespace hdrx {

namespace {
void put_u32(FILE *f, uint32_t v) { uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; fwrite(b, 1, 4, f); }
void put_u16(FILE *f, uint16_t v) { uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; fwrite(b, 1, 2, f); }
uint32_t get_u32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t get_u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
}  // namespace

bool WavWriter::open(const std::string &path, int rate, int channels, int bits)
{
    close();
    f_ = fopen(path.c_str(), "wb");
    if (!f_) return false;
    path_ = path;
    rate_ = rate;
    channels_ = channels;
    bits_ = bits == 32 ? 32 : 16;
    frames_ = 0;
    write_header();
    return true;
}

void WavWriter::write_header()
{
    uint64_t data_bytes = frames_ * channels_ * (bits_ / 8);
    uint32_t data32 = data_bytes > 0xFFFFFFF0ull ? 0xFFFFFFF0u : (uint32_t)data_bytes;
    fseek(f_, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f_);
    put_u32(f_, 36 + data32);
    fwrite("WAVEfmt ", 1, 8, f_);
    put_u32(f_, 16);
    put_u16(f_, bits_ == 32 ? 3 : 1);
    put_u16(f_, (uint16_t)channels_);
    put_u32(f_, (uint32_t)rate_);
    put_u32(f_, (uint32_t)(rate_ * channels_ * (bits_ / 8)));
    put_u16(f_, (uint16_t)(channels_ * (bits_ / 8)));
    put_u16(f_, (uint16_t)bits_);
    fwrite("data", 1, 4, f_);
    put_u32(f_, data32);
    fseek(f_, 0, SEEK_END);
}

void WavWriter::write_float(const float *x, size_t frames)
{
    if (!f_ || frames == 0) return;
    size_t n = frames * channels_;
    if (bits_ == 32) {
        fwrite(x, sizeof(float), n, f_);
    } else {
        std::vector<int16_t> buf(n);
        for (size_t i = 0; i < n; i++) {
            float v = std::max(-1.0f, std::min(1.0f, x[i]));
            buf[i] = (int16_t)lrintf(v * 32767.0f);
        }
        fwrite(buf.data(), sizeof(int16_t), n, f_);
    }
    frames_ += frames;
}

void WavWriter::close()
{
    if (!f_) return;
    write_header();
    fclose(f_);
    f_ = nullptr;
}

WavInfo read_wav_header(const std::string &path)
{
    WavInfo w;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) { w.error = "cannot open file"; return w; }
    uint8_t hdr[12];
    if (fread(hdr, 1, 12, f) != 12 || (memcmp(hdr, "RIFF", 4) != 0 && memcmp(hdr, "RF64", 4) != 0) ||
        memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(f);
        w.error = "not a WAV file";
        return w;
    }
    bool rf64 = memcmp(hdr, "RF64", 4) == 0;
    uint64_t ds64_data = 0;
    bool have_fmt = false;
    for (int guard = 0; guard < 64; guard++) {
        uint8_t ch[8];
        if (fread(ch, 1, 8, f) != 8) break;
        uint32_t sz = get_u32(ch + 4);
        long pos = ftell(f);
        if (memcmp(ch, "fmt ", 4) == 0) {
            uint8_t fmt[40] = {0};
            size_t rd = fread(fmt, 1, std::min<uint32_t>(sz, sizeof fmt), f);
            if (rd >= 16) {
                uint16_t tag = get_u16(fmt);
                w.channels = get_u16(fmt + 2);
                w.sample_rate = get_u32(fmt + 4);
                w.bits = get_u16(fmt + 14);
                if (tag == 0xFFFE && rd >= 26) tag = get_u16(fmt + 24);  // WAVE_FORMAT_EXTENSIBLE
                w.is_float = tag == 3;
                have_fmt = true;
            }
        } else if (memcmp(ch, "ds64", 4) == 0) {
            uint8_t d[24];
            if (fread(d, 1, 24, f) == 24) ds64_data = get_u32(d + 8) | ((uint64_t)get_u32(d + 12) << 32);
        } else if (memcmp(ch, "auxi", 4) == 0) {
            std::vector<uint8_t> a(std::min<uint32_t>(sz, 256));
            if (fread(a.data(), 1, a.size(), f) == a.size() && a.size() >= 36) w.center_hz = get_u32(a.data() + 32);
        } else if (memcmp(ch, "data", 4) == 0) {
            w.data_offset = (uint64_t)pos;
            w.data_size = (rf64 && sz == 0xFFFFFFFFu) ? ds64_data : sz;
            long long fs = file_size(path);
            if (fs > 0 && (w.data_size == 0 || w.data_offset + w.data_size > (uint64_t)fs))
                w.data_size = (uint64_t)fs - w.data_offset;
            break;
        }
        fseek(f, pos + sz + (sz & 1), SEEK_SET);
    }
    fclose(f);
    if (!have_fmt || w.data_offset == 0) { w.error = "WAV file without fmt or data chunk"; return w; }
    w.ok = true;
    return w;
}

double center_from_filename(const std::string &path)
{
    std::string b = basename_of(path);
    std::smatch m;
    static const std::regex hz("(^|[_\\-\\s])([0-9]{4,11})(\\.[0-9]+)?Hz", std::regex::icase);
    static const std::regex khz("(^|[_\\-\\s])([0-9]{2,8}(\\.[0-9]+)?)kHz", std::regex::icase);
    static const std::regex mhz("(^|[_\\-\\s])([0-9]{1,5}(\\.[0-9]+)?)MHz", std::regex::icase);
    if (std::regex_search(b, m, hz)) return atof((m[2].str() + m[3].str()).c_str());
    if (std::regex_search(b, m, khz)) return atof(m[2].str().c_str()) * 1e3;
    if (std::regex_search(b, m, mhz)) return atof(m[2].str().c_str()) * 1e6;
    return 0;
}

}  // namespace hdrx
