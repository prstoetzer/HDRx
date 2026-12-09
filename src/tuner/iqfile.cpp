#include "tuner/iqfile.h"

#include <cstring>

#include "util/applog.h"
#include "util/json.h"
#include "util/paths.h"
#include "util/wav.h"

namespace hdrx {

namespace {

int bytes_for(const std::string &fmt)
{
    if (fmt == "cu8" || fmt == "cs8" || fmt == "wavu8") return 2;
    if (fmt == "cs16" || fmt == "wav16") return 4;
    if (fmt == "cf32" || fmt == "wavf32") return 8;
    return 0;
}

std::string strip_ext(const std::string &p)
{
    std::string b = basename_of(p);
    size_t d = b.find_last_of('.');
    std::string dir = dirname_of(p);
    return path_join(dir, d == std::string::npos ? b : b.substr(0, d));
}

}  // namespace

bool probe_iq_file(const std::string &path, const std::string &format, double rate, double center,
                   IqFileInfo &info, std::string &err)
{
    info = IqFileInfo();
    info.path = path;
    long long size = file_size(path);
    if (size <= 0) {
        err = "cannot read " + path;
        return false;
    }
    std::string ext = extension_of(path);
    std::string notes;

    // sidecar JSON: <file>.json or <file without extension>.json
    Json side;
    for (const std::string &sp : {path + ".json", strip_ext(path) + ".json"}) {
        if (sp != path && file_exists(sp)) {
            std::string e;
            side = Json::parse_file(sp, &e);
            if (side.is_object()) {
                notes += "details from " + basename_of(sp) + "; ";
                break;
            }
        }
    }

    std::string fmt = format;
    if (fmt.empty() && side.has("format")) fmt = side.at("format").str();
    if (fmt.empty() || fmt == "wav") {
        if (ext == "wav" || ext == "rf64" || fmt == "wav") {
            WavInfo w = read_wav_header(path);
            if (!w.ok) {
                err = path + ": " + w.error;
                return false;
            }
            if (w.channels != 2) {
                err = path + ": an I/Q WAV file needs 2 channels (has " + std::to_string(w.channels) + ")";
                return false;
            }
            if (w.is_float && w.bits == 32) fmt = "wavf32";
            else if (!w.is_float && w.bits == 16) fmt = "wav16";
            else if (!w.is_float && w.bits == 8) fmt = "wavu8";
            else {
                err = path + ": unsupported WAV sample format";
                return false;
            }
            info.data_offset = w.data_offset;
            info.data_bytes = w.data_size;
            if (rate <= 0) rate = w.sample_rate;
            if (center < 0 && w.center_hz > 0) {
                center = w.center_hz;
                notes += "centre from the WAV auxi chunk; ";
            }
        }
    }
    if (fmt.empty()) {
        if (ext == "cu8" || ext == "u8" || ext == "raw" || ext == "bin") fmt = "cu8";
        else if (ext == "cs8" || ext == "s8") fmt = "cs8";
        else if (ext == "cs16" || ext == "s16" || ext == "iq16" || ext == "sc16") fmt = "cs16";
        else if (ext == "cf32" || ext == "fc32" || ext == "cfile" || ext == "iq" || ext == "c32") fmt = "cf32";
        else fmt = "cu8";
    }
    info.format = fmt;
    info.bytes_per_sample = bytes_for(fmt);
    if (info.bytes_per_sample == 0) {
        err = "unknown I/Q format '" + fmt + "' (use cu8, cs8, cs16, cf32 or wav)";
        return false;
    }
    if (info.data_bytes == 0) {
        info.data_offset = 0;
        info.data_bytes = (uint64_t)size;
    }
    if (rate <= 0 && side.has("sample_rate")) rate = side.at("sample_rate").num();
    if (center < 0 && side.has("center_hz")) center = side.at("center_hz").num();
    if (center < 0 && side.has("frequency")) center = side.at("frequency").num();
    if (center < 0) {
        double c = center_from_filename(path);
        if (c > 0) {
            center = c;
            notes += "centre from the file name; ";
        }
    }
    if (rate <= 0) {
        // nrsc5's conventions: cu8 at 1488375 S/s, cs16/cf32 at the FM native rate
        rate = fmt == "cu8" ? 1488375.0 : 744187.5;
        notes += strprintf("sample rate assumed %.1f S/s (nrsc5 convention); ", rate);
    }
    info.rate = rate;
    info.center = center;
    info.label = side.at("label").str_or(side.at("call").str_or(""));
    info.notes = notes;
    return true;
}

bool IqFileReader::open(const IqFileInfo &info, std::string &err)
{
    close();
    info_ = info;
    f_ = fopen(info.path.c_str(), "rb");
    if (!f_) {
        err = "cannot open " + info.path;
        return false;
    }
    len_ = info.data_bytes / info.bytes_per_sample;
    pos_ = 0;
    seek_sample(0);
    return true;
}

void IqFileReader::close()
{
    if (f_) fclose(f_);
    f_ = nullptr;
}

void IqFileReader::seek_sample(uint64_t s)
{
    if (!f_) return;
    if (len_) s %= len_;
    pos_ = s;
    fseeko(f_, (off_t)(info_.data_offset + s * info_.bytes_per_sample), SEEK_SET);
}

void IqFileReader::convert(const uint8_t *src, size_t n, std::complex<float> *out) const
{
    const std::string &f = info_.format;
    if (f == "cu8" || f == "wavu8") {
        for (size_t i = 0; i < n; i++)
            out[i] = {(src[2 * i] - 127.5f) * (1.0f / 128.0f), (src[2 * i + 1] - 127.5f) * (1.0f / 128.0f)};
    } else if (f == "cs8") {
        const int8_t *s = reinterpret_cast<const int8_t *>(src);
        for (size_t i = 0; i < n; i++) out[i] = {s[2 * i] * (1.0f / 128.0f), s[2 * i + 1] * (1.0f / 128.0f)};
    } else if (f == "cs16" || f == "wav16") {
        for (size_t i = 0; i < n; i++) {
            int16_t a, b;
            memcpy(&a, src + 4 * i, 2);
            memcpy(&b, src + 4 * i + 2, 2);
            out[i] = {a * (1.0f / 32768.0f), b * (1.0f / 32768.0f)};
        }
    } else {
        memcpy(out, src, n * 8);
    }
}

size_t IqFileReader::read(std::complex<float> *out, size_t n, bool loop)
{
    if (!f_ || len_ == 0) return 0;
    size_t done = 0;
    int empty = 0;
    while (done < n) {
        if (pos_ >= len_) {
            if (!loop) break;
            seek_sample(0);
        }
        size_t want = (size_t)std::min<uint64_t>(n - done, len_ - pos_);
        raw_.resize(want * info_.bytes_per_sample);
        size_t got = fread(raw_.data(), info_.bytes_per_sample, want, f_);
        if (got == 0) {
            if (!loop || ++empty > 1) break;
            seek_sample(0);
            continue;
        }
        empty = 0;
        convert(raw_.data(), got, out + done);
        done += got;
        pos_ += got;
    }
    return done;
}

}  // namespace hdrx
