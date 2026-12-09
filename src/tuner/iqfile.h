// Reading I/Q recordings: raw cu8 / cs8 / cs16 / cf32 and two-channel WAV.
#pragma once

#include <complex>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace hdrx {

struct IqFileInfo {
    std::string path;
    std::string format;     // cu8, cs8, cs16, cf32, wav16, wavf32, wavu8
    double rate = 0;
    double center = -1;     // -1 unknown
    uint64_t data_offset = 0;
    uint64_t data_bytes = 0;
    int bytes_per_sample = 8;   // per complex sample
    std::string label;      // from a sidecar
    std::string notes;      // how the rate and centre were found
    double duration() const { return rate > 0 ? (double)(data_bytes / bytes_per_sample) / rate : 0; }
};

// Works out the format, rate and centre of `path` (sidecar JSON, WAV header,
// file name, extension; nrsc5's conventions as the last resort). Values in
// `format`/`rate`/`center` override (pass ""/0/-1 to detect).
bool probe_iq_file(const std::string &path, const std::string &format, double rate, double center,
                   IqFileInfo &info, std::string &err);

class IqFileReader {
public:
    ~IqFileReader() { close(); }
    bool open(const IqFileInfo &info, std::string &err);
    void close();
    // Reads up to n samples; at the end either wraps (loop) or returns fewer.
    size_t read(std::complex<float> *out, size_t n, bool loop);
    void seek_sample(uint64_t s);
    uint64_t position() const { return pos_; }
    uint64_t length() const { return len_; }
    const IqFileInfo &info() const { return info_; }

private:
    void convert(const uint8_t *src, size_t n, std::complex<float> *out) const;
    FILE *f_ = nullptr;
    IqFileInfo info_;
    uint64_t pos_ = 0, len_ = 0;
    std::vector<uint8_t> raw_;
};

}  // namespace hdrx
