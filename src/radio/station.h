// Everything known about the station being received, built from nrsc5's events.
// Updated on the receiver thread; the UI takes copies.
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "radio/band.h"

struct nrsc5_event_t;

namespace hdrx {

using Bytes = std::shared_ptr<const std::string>;

struct LotFile {
    uint16_t port = 0;
    unsigned lot = 0;
    std::string name;
    uint32_t mime = 0;            // file type (JPEG, PNG, text, ...)
    uint32_t component_mime = 0;  // what the SIG says the port carries (album art, logo, ...)
    Bytes data;
    double received = 0;          // wall clock
    std::string expiry;           // UTC, as text
    int program = -1;             // audio program the port belongs to, or -1
    int kind = 0;                 // 0 other, 1 album art, 2 station logo
    int service = -1;             // SIG service number
    uint64_t serial = 0;
};

struct HereImage {
    int type = 0;                 // 8 traffic, 13 weather
    int seq = 0, n1 = 0, n2 = 0;
    std::string name, time_utc;
    float lat1 = 0, lon1 = 0, lat2 = 0, lon2 = 0;
    Bytes data;
    double received = 0;
    uint64_t serial = 0;
};

struct SigComponent {
    int type = 0;                 // 0 audio, 1 data
    int id = 0;
    uint16_t port = 0;
    int service_data_type = 0;
    int aas_type = 0;             // 0 stream, 1 packet, 3 LOT
    uint32_t mime = 0;
    int audio_type = 0;
};

struct SigService {
    int type = 0;                 // 0 audio, 1 data
    int number = 0;
    std::string name;
    std::vector<SigComponent> components;
    int program = -1;             // for audio services: the program its audio component carries
};

struct DataServiceInfo {
    int access = 0, type = 0;
    uint32_t mime = 0;
};

struct PlayedItem {
    std::string title, artist, album;
    double when = 0;
};

struct ProgramState {
    bool present = false;         // announced (SIS/SIG/audio seen)
    std::string sig_name;         // "MPS", "SPS1", ...
    int type = -1;                // program type, -1 unknown
    int access = 0;
    int sound_exp = 0;
    // audio service details (SY_IDD_1017s)
    bool have_service = false;
    int codec_mode = -1, blend_control = -1, digital_gain_db = 0, common_delay = -1, latency = -1;
    // now playing (ID3 via PSD)
    std::string title, artist, album, genre, comment;
    std::string ufid_owner, ufid_id;
    std::string commercial;       // price/seller/description, as one line
    int xhdr_param = -1, xhdr_lot = -1;
    uint32_t xhdr_mime = 0;
    double id3_time = 0;
    std::deque<PlayedItem> played;
    // ports from the SIG
    int art_port = -1, logo_port = -1;
    // audio decoding
    uint64_t frames_ok = 0, frames_error = 0, frames_missing = 0;
    uint64_t hdc_packets = 0, hdc_crc_errors = 0, hdc_bytes = 0;
    float bitrate_kbps = 0;
    double last_audio = 0;
    bool audio_ok = false;        // last frame decoded
};

struct AlertState {
    bool active = false;
    std::string message;
    int category1 = -1, category2 = -1;
    int location_format = -1;
    std::vector<int> locations;
    std::string control_hex;
    double received = 0;
    double ended = 0;
};

struct VersionInfo {
    bool have = false;
    std::string manufacturer;
    int core[4] = {0, 0, 0, 0};
    int core_status = 0;
    int mfr[4] = {0, 0, 0, 0};
    int mfr_status = 0;
    int importer_connected = -1;
};

struct TimePoint {
    double t;     // seconds since tuning (signal time)
    float a, b;
};

struct StationState {
    uint64_t version = 0;
    Band band = Band::FM;
    double frequency = 0;
    double tuned_wall = 0;
    // layer 1
    bool sync = false;
    double sync_time = -1;        // signal time of the latest sync, -1 never
    double first_sync_time = -1;
    int sync_count = 0, lost_count = 0;
    float freq_offset_hz = 0;
    int psmi = -1, pli = -1, hppi = -1, aabi = -1, rdbi = -1;
    bool have_mer = false, have_ber = false;
    float mer_lower = 0, mer_upper = 0;
    float ber = 0, ber_min = 1, ber_max = 0;
    std::vector<TimePoint> mer_history;   // a = lower, b = upper
    std::vector<TimePoint> ber_history;   // a = BER
    // station information (SIS)
    std::string name, slogan, message, country;
    int facility_id = -1;
    bool have_location = false;
    float latitude = 0, longitude = 0;
    int altitude = 0;
    double name_time = -1;        // signal time when the name arrived
    ProgramState programs[8];
    std::vector<DataServiceInfo> data_services;
    std::vector<SigService> sig;
    bool have_sig = false;
    // files and images
    std::vector<LotFile> lots;    // newest last; bounded
    uint64_t lot_bytes = 0;
    std::vector<HereImage> here;  // newest last; bounded
    std::map<uint16_t, uint64_t> port_packets, port_bytes;
    uint64_t lot_fragments = 0;
    AlertState alert;
    VersionInfo exciter, importer;
    bool have_local_time = false;
    int utc_offset_min = 0, dst_regional = 0, dst_local = 0, dst_schedule = 0;
    bool have_leap = false;
    int leap_pending = 0, leap_current = 0;
    unsigned leap_alfn = 0;
    // derived
    double signal_time = 0;       // latest signal time seen
};

const LotFile *album_art_for(const StationState &s, int program);
const LotFile *logo_for(const StationState &s, int program);
int program_count(const StationState &s);     // highest present program + 1
std::string program_label(const StationState &s, int p);   // "HD1", "HD2 · Jazz"

const char *mime_name(uint32_t mime);
std::string program_type_name(int type);
std::string service_data_type_name(int type);
std::string alert_category_name(int cat);
std::string service_mode_name(Band band, int psmi);
const char *blend_control_name(int b);

class Station {
public:
    void reset(Band band, double freq_hz);
    // Called on the receiver thread for every nrsc5 event, with the signal time.
    void on_event(const nrsc5_event_t *evt, double t);
    void copy(StationState &out) const;
    uint64_t version() const;
    // Short accessors (lock internally)
    bool synced() const;
    std::string name() const;
    int common_delay(int program) const;
    int psmi() const;

private:
    void bump() { s_.version++; }
    void add_lot(LotFile f);
    mutable std::mutex mu_;
    StationState s_;
    uint64_t serial_ = 1;
    // bitrate accounting
    double rate_t0_[8] = {0};
    uint64_t rate_bytes_[8] = {0};
};

}  // namespace hdrx
