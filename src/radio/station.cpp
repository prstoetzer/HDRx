#include "radio/station.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>

#include "radio/nrsc5_api.h"

#include "util/applog.h"

namespace hdrx {

namespace {

std::string s_or_empty(const char *s) { return s ? std::string(s) : std::string(); }

std::string trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

std::string tm_to_string(const struct tm *t)
{
    if (!t) return "";
    char buf[64];
    strftime(buf, sizeof buf, "%Y-%m-%d %H:%M UTC", t);
    return buf;
}

template <typename T>
void push_bounded(std::vector<T> &v, const T &x, size_t max)
{
    v.push_back(x);
    if (v.size() > max) v.erase(v.begin(), v.begin() + (v.size() - max));
}

}  // namespace

// ------------------------------------------------------------------ names

const char *mime_name(uint32_t m)
{
    switch (m) {
    case NRSC5_MIME_PRIMARY_IMAGE: return "album art";
    case NRSC5_MIME_STATION_LOGO: return "station logo";
    case NRSC5_MIME_NAVTEQ: return "NAVTEQ traffic";
    case NRSC5_MIME_HERE_TPEG: return "HERE TPEG";
    case NRSC5_MIME_HERE_IMAGE: return "HERE images";
    case NRSC5_MIME_HD_TMC: return "HD TMC";
    case NRSC5_MIME_HDC: return "HDC audio";
    case NRSC5_MIME_TEXT: return "text";
    case NRSC5_MIME_JPEG: return "JPEG";
    case NRSC5_MIME_PNG: return "PNG";
    case NRSC5_MIME_TTN_TPEG_1: return "TTN TPEG 1";
    case NRSC5_MIME_TTN_TPEG_2: return "TTN TPEG 2";
    case NRSC5_MIME_TTN_TPEG_3: return "TTN TPEG 3";
    case NRSC5_MIME_TTN_STM_TRAFFIC: return "TTN STM traffic";
    case NRSC5_MIME_TTN_STM_WEATHER: return "TTN STM weather";
    default: return "unknown";
    }
}

std::string program_type_name(int type)
{
    if (type < 0) return "";
    const char *name = nullptr;
    nrsc5_program_type_name((unsigned)type, &name);
    return name ? name : strprintf("type %d", type);
}

std::string service_data_type_name(int type)
{
    const char *name = nullptr;
    nrsc5_service_data_type_name((unsigned)type, &name);
    return name ? name : strprintf("type %d", type);
}

std::string alert_category_name(int cat)
{
    const char *name = nullptr;
    nrsc5_alert_category_name((unsigned)cat, &name);
    return name ? name : strprintf("category %d", cat);
}

std::string service_mode_name(Band band, int psmi)
{
    if (psmi < 0) return "";
    if (band == Band::AM) {
        if (psmi == 1) return "MA1 (hybrid)";
        if (psmi == 2) return "MA3 (all digital)";
        return strprintf("AM mode %d", psmi);
    }
    switch (psmi) {
    case 1: return "MP1 (hybrid)";
    case 2: return "MP2 (extended hybrid)";
    case 3: return "MP3 (extended hybrid)";
    case 5: return "MP5 (extended hybrid)";
    case 6: return "MP6 (extended hybrid)";
    case 11: return "MP11 (extended hybrid)";
    default: return strprintf("MP%d", psmi);
    }
}

const char *blend_control_name(int b)
{
    switch (b) {
    case NRSC5_BLEND_DISABLE: return "disabled";
    case NRSC5_BLEND_SELECT: return "select";
    case NRSC5_BLEND_ENABLE: return "enabled";
    default: return "?";
    }
}

int program_count(const StationState &s)
{
    int n = 0;
    for (int p = 0; p < 8; p++)
        if (s.programs[p].present) n = p + 1;
    return n;
}

std::string program_label(const StationState &s, int p)
{
    std::string l = strprintf("HD%d", p + 1);
    if (p >= 0 && p < 8 && s.programs[p].type > 0) l += " \xC2\xB7 " + program_type_name(s.programs[p].type);
    return l;
}

const LotFile *album_art_for(const StationState &s, int program)
{
    if (program < 0 || program > 7) return nullptr;
    const ProgramState &ps = s.programs[program];
    if (ps.xhdr_param == 1) return nullptr;   // the station asks for its logo instead
    if (ps.xhdr_param == 0 && ps.xhdr_lot >= 0) {
        for (auto it = s.lots.rbegin(); it != s.lots.rend(); ++it)
            if ((int)it->lot == ps.xhdr_lot && (it->kind == 1 || it->port == ps.art_port || ps.art_port < 0))
                return &*it;
        return nullptr;   // announced but not received yet
    }
    for (auto it = s.lots.rbegin(); it != s.lots.rend(); ++it)
        if (it->kind == 1 && (it->program == program || (ps.art_port >= 0 && it->port == ps.art_port))) return &*it;
    return nullptr;
}

const LotFile *logo_for(const StationState &s, int program)
{
    if (program < 0 || program > 7) return nullptr;
    const ProgramState &ps = s.programs[program];
    for (auto it = s.lots.rbegin(); it != s.lots.rend(); ++it)
        if (it->kind == 2 && (it->program == program || (ps.logo_port >= 0 && it->port == ps.logo_port))) return &*it;
    if (program != 0) return logo_for(s, 0);
    for (auto it = s.lots.rbegin(); it != s.lots.rend(); ++it)
        if (it->kind == 2) return &*it;
    return nullptr;
}

// ------------------------------------------------------------------ Station

void Station::reset(Band band, double freq_hz)
{
    std::lock_guard<std::mutex> lk(mu_);
    uint64_t v = s_.version;
    s_ = StationState();
    s_.version = v + 1;
    s_.band = band;
    s_.frequency = freq_hz;
    s_.tuned_wall = wall_seconds();
    for (int p = 0; p < 8; p++) {
        rate_t0_[p] = 0;
        rate_bytes_[p] = 0;
    }
}

void Station::copy(StationState &out) const
{
    std::lock_guard<std::mutex> lk(mu_);
    out = s_;
}

uint64_t Station::version() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return s_.version;
}

bool Station::synced() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return s_.sync;
}

std::string Station::name() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return s_.name;
}

int Station::common_delay(int program) const
{
    std::lock_guard<std::mutex> lk(mu_);
    if (program < 0 || program > 7) return -1;
    return s_.programs[program].common_delay;
}

int Station::psmi() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return s_.psmi;
}

void Station::add_lot(LotFile f)
{
    f.serial = serial_++;
    // replace an older copy of the same file
    for (auto it = s_.lots.begin(); it != s_.lots.end(); ++it) {
        if (it->port == f.port && it->lot == f.lot) {
            s_.lot_bytes -= it->data ? it->data->size() : 0;
            s_.lots.erase(it);
            break;
        }
    }
    s_.lot_bytes += f.data ? f.data->size() : 0;
    s_.lots.push_back(std::move(f));
    while ((s_.lots.size() > 300 || s_.lot_bytes > 48u << 20) && s_.lots.size() > 1) {
        s_.lot_bytes -= s_.lots.front().data ? s_.lots.front().data->size() : 0;
        s_.lots.erase(s_.lots.begin());
    }
}

void Station::on_event(const nrsc5_event_t *evt, double t)
{
    std::lock_guard<std::mutex> lk(mu_);
    s_.signal_time = t;
    switch (evt->event) {
    case NRSC5_EVENT_SYNC:
        s_.sync = true;
        s_.sync_time = t;
        if (s_.first_sync_time < 0) s_.first_sync_time = t;
        s_.sync_count++;
        s_.freq_offset_hz = evt->sync.freq_offset;
        s_.psmi = evt->sync.psmi;
        s_.pli = evt->sync.pli;
        s_.hppi = evt->sync.hppi;
        s_.aabi = evt->sync.aabi;
        s_.rdbi = evt->sync.rdbi;
        log_info("nrsc5", "synchronized, %s, frequency offset %.0f Hz (%.1f s after tuning)",
                 service_mode_name(s_.band, s_.psmi).c_str(), s_.freq_offset_hz, t);
        bump();
        break;
    case NRSC5_EVENT_LOST_SYNC:
        s_.sync = false;
        s_.lost_count++;
        log_info("nrsc5", "lost synchronization (%.1f s after tuning)", t);
        for (auto &p : s_.programs) p.audio_ok = false;
        bump();
        break;
    case NRSC5_EVENT_MER:
        s_.have_mer = true;
        s_.mer_lower = evt->mer.lower;
        s_.mer_upper = evt->mer.upper;
        push_bounded(s_.mer_history, TimePoint{t, evt->mer.lower, evt->mer.upper}, 1200);
        bump();
        break;
    case NRSC5_EVENT_BER:
        s_.have_ber = true;
        s_.ber = evt->ber.cber;
        s_.ber_min = std::min(s_.ber_min, s_.ber);
        s_.ber_max = std::max(s_.ber_max, s_.ber);
        push_bounded(s_.ber_history, TimePoint{t, evt->ber.cber, 0}, 1200);
        bump();
        break;
    case NRSC5_EVENT_HDC: {
        unsigned p = evt->hdc.program;
        if (p < 8) {
            ProgramState &ps = s_.programs[p];
            ps.hdc_packets++;
            if (evt->hdc.flags & NRSC5_PKT_FLAGS_CRC_ERROR) ps.hdc_crc_errors++;
            ps.hdc_bytes += evt->hdc.count;
            rate_bytes_[p] += evt->hdc.count;
            if (rate_t0_[p] <= 0) rate_t0_[p] = t;
            if (t - rate_t0_[p] >= 2.0) {
                ps.bitrate_kbps = (float)(rate_bytes_[p] * 8 / (t - rate_t0_[p]) / 1000);
                rate_t0_[p] = t;
                rate_bytes_[p] = 0;
                bump();
            }
        }
        break;
    }
    case NRSC5_EVENT_AUDIO: {
        unsigned p = evt->audio.program;
        if (p < 8) {
            ProgramState &ps = s_.programs[p];
            bool was = ps.audio_ok;
            bool force = false;
            if (evt->audio.flags & NRSC5_AUDIO_FLAGS_UNAVAILABLE) {
                ps.frames_missing++;
                ps.audio_ok = false;
            } else if (evt->audio.flags & NRSC5_AUDIO_FLAGS_DECODING_ERROR) {
                ps.frames_error++;
                ps.audio_ok = false;
            } else {
                ps.frames_ok++;
                ps.audio_ok = true;
                ps.last_audio = t;
                if (!ps.present) { ps.present = true; force = true; }
            }
            if (force || was != ps.audio_ok || (ps.frames_ok + ps.frames_missing) % 32 == 0) bump();
        }
        break;
    }
    case NRSC5_EVENT_ID3: {
        unsigned p = evt->id3.program;
        if (p >= 8) break;
        ProgramState &ps = s_.programs[p];
        std::string title = trim(s_or_empty(evt->id3.title));
        std::string artist = trim(s_or_empty(evt->id3.artist));
        std::string album = trim(s_or_empty(evt->id3.album));
        std::string genre = trim(s_or_empty(evt->id3.genre));
        std::string comment;
        for (const nrsc5_id3_comment_t *c = evt->id3.comments; c; c = c->next) {
            std::string full = trim(s_or_empty(c->full_text));
            if (!full.empty()) {
                if (!comment.empty()) comment += " / ";
                comment += full;
            }
        }
        std::string commercial;
        if (evt->id3.commercial.price || evt->id3.commercial.description) {
            commercial = trim(s_or_empty(evt->id3.commercial.description));
            if (evt->id3.commercial.price) commercial += " (" + trim(evt->id3.commercial.price) + ")";
            if (evt->id3.commercial.seller) commercial += " from " + trim(evt->id3.commercial.seller);
            if (evt->id3.commercial.contact_url) commercial += " " + trim(evt->id3.commercial.contact_url);
        }
        bool changed = title != ps.title || artist != ps.artist || album != ps.album || genre != ps.genre ||
                       comment != ps.comment || evt->id3.xhdr.param != ps.xhdr_param ||
                       evt->id3.xhdr.lot != ps.xhdr_lot || commercial != ps.commercial;
        if (changed) {
            if ((title != ps.title || artist != ps.artist) && !title.empty()) {
                ps.played.push_front(PlayedItem{title, artist, album, wall_seconds()});
                while (ps.played.size() > 30) ps.played.pop_back();
                log_info("nrsc5", "HD%u: %s%s%s", p + 1, title.c_str(), artist.empty() ? "" : " - ", artist.c_str());
            }
            ps.title = title;
            ps.artist = artist;
            ps.album = album;
            ps.genre = genre;
            ps.comment = comment;
            ps.commercial = commercial;
            ps.ufid_owner = s_or_empty(evt->id3.ufid.owner);
            ps.ufid_id = s_or_empty(evt->id3.ufid.id);
            ps.xhdr_param = evt->id3.xhdr.param;
            ps.xhdr_lot = evt->id3.xhdr.lot;
            ps.xhdr_mime = evt->id3.xhdr.mime;
            ps.id3_time = t;
            ps.present = true;
            bump();
        }
        break;
    }
    case NRSC5_EVENT_SIG: {
        s_.sig.clear();
        for (const nrsc5_sig_service_t *sv = evt->sig.services; sv; sv = sv->next) {
            SigService ss;
            ss.type = sv->type;
            ss.number = sv->number;
            ss.name = s_or_empty(sv->name);
            if (sv->type == NRSC5_SIG_SERVICE_AUDIO && sv->audio_component)
                ss.program = sv->audio_component->audio.port;
            for (const nrsc5_sig_component_t *c = sv->components; c; c = c->next) {
                SigComponent sc;
                sc.type = c->type;
                sc.id = c->id;
                if (c->type == NRSC5_SIG_COMPONENT_AUDIO) {
                    sc.port = c->audio.port;
                    sc.audio_type = c->audio.type;
                    sc.mime = c->audio.mime;
                } else {
                    sc.port = c->data.port;
                    sc.service_data_type = c->data.service_data_type;
                    sc.aas_type = c->data.type;
                    sc.mime = c->data.mime;
                }
                ss.components.push_back(sc);
            }
            if (ss.program >= 0 && ss.program < 8) {
                ProgramState &ps = s_.programs[ss.program];
                ps.present = true;
                ps.sig_name = ss.name;
                for (auto &c : ss.components) {
                    if (c.type != NRSC5_SIG_COMPONENT_DATA) continue;
                    if (c.mime == NRSC5_MIME_PRIMARY_IMAGE) ps.art_port = c.port;
                    if (c.mime == NRSC5_MIME_STATION_LOGO) ps.logo_port = c.port;
                }
            }
            s_.sig.push_back(std::move(ss));
        }
        // files that arrived before the SIG: attach them to programs now
        for (auto &f : s_.lots) {
            for (int p = 0; p < 8; p++) {
                if (f.port == s_.programs[p].art_port && f.kind == 0) { f.kind = 1; f.program = p; }
                if (f.port == s_.programs[p].logo_port && f.kind == 0) { f.kind = 2; f.program = p; }
            }
        }
        if (!s_.have_sig) log_info("nrsc5", "service information: %zu services", s_.sig.size());
        s_.have_sig = true;
        bump();
        break;
    }
    case NRSC5_EVENT_LOT: {
        LotFile f;
        f.lot = evt->lot.lot;
        f.mime = evt->lot.mime;
        f.name = s_or_empty(evt->lot.name);
        f.port = evt->lot.component ? evt->lot.component->data.port : evt->lot.port;
        f.component_mime = evt->lot.component ? evt->lot.component->data.mime : 0;
        f.service = evt->lot.service ? evt->lot.service->number : -1;
        if (evt->lot.data && evt->lot.size)
            f.data = std::make_shared<const std::string>((const char *)evt->lot.data, (size_t)evt->lot.size);
        f.received = wall_seconds();
        f.expiry = tm_to_string(evt->lot.expiry_utc);
        if (evt->lot.service && evt->lot.service->type == NRSC5_SIG_SERVICE_AUDIO && evt->lot.service->audio_component)
            f.program = evt->lot.service->audio_component->audio.port;
        if (f.component_mime == NRSC5_MIME_PRIMARY_IMAGE) f.kind = 1;
        else if (f.component_mime == NRSC5_MIME_STATION_LOGO) f.kind = 2;
        for (int p = 0; p < 8 && f.kind == 0; p++) {
            if (f.port == s_.programs[p].art_port) { f.kind = 1; f.program = p; }
            if (f.port == s_.programs[p].logo_port) { f.kind = 2; f.program = p; }
        }
        log_info("nrsc5", "file %s (%u bytes, %s, port %04X, LOT %u)%s", f.name.c_str(), evt->lot.size,
                 mime_name(f.mime), f.port, f.lot,
                 f.kind == 1 ? " album art" : (f.kind == 2 ? " station logo" : ""));
        add_lot(std::move(f));
        bump();
        break;
    }
    case NRSC5_EVENT_LOT_FRAGMENT:
        s_.lot_fragments++;
        break;
    case NRSC5_EVENT_STREAM: {
        uint16_t port = evt->stream.component ? evt->stream.component->data.port : evt->stream.port;
        s_.port_packets[port]++;
        s_.port_bytes[port] += evt->stream.size;
        break;
    }
    case NRSC5_EVENT_PACKET: {
        uint16_t port = evt->packet.component ? evt->packet.component->data.port : evt->packet.port;
        s_.port_packets[port]++;
        s_.port_bytes[port] += evt->packet.size;
        break;
    }
    case NRSC5_EVENT_STATION_ID:
        s_.country = s_or_empty(evt->station_id.country_code);
        s_.facility_id = evt->station_id.fcc_facility_id;
        bump();
        break;
    case NRSC5_EVENT_STATION_NAME: {
        std::string n = trim(s_or_empty(evt->station_name.name));
        if (n != s_.name) {
            s_.name = n;
            if (s_.name_time < 0) s_.name_time = t;
            log_info("nrsc5", "station name: %s", n.c_str());
            bump();
        }
        break;
    }
    case NRSC5_EVENT_STATION_SLOGAN: {
        std::string v = trim(s_or_empty(evt->station_slogan.slogan));
        if (v != s_.slogan) { s_.slogan = v; bump(); }
        break;
    }
    case NRSC5_EVENT_STATION_MESSAGE: {
        std::string v = trim(s_or_empty(evt->station_message.message));
        if (v != s_.message) { s_.message = v; bump(); }
        break;
    }
    case NRSC5_EVENT_STATION_LOCATION:
        s_.have_location = true;
        s_.latitude = evt->station_location.latitude;
        s_.longitude = evt->station_location.longitude;
        s_.altitude = evt->station_location.altitude;
        bump();
        break;
    case NRSC5_EVENT_AUDIO_SERVICE_DESCRIPTOR: {
        unsigned p = evt->asd.program;
        if (p < 8) {
            ProgramState &ps = s_.programs[p];
            if (!ps.present || ps.type != (int)evt->asd.type || ps.access != (int)evt->asd.access) bump();
            ps.present = true;
            ps.type = evt->asd.type;
            ps.access = evt->asd.access;
            ps.sound_exp = evt->asd.sound_exp;
        }
        break;
    }
    case NRSC5_EVENT_DATA_SERVICE_DESCRIPTOR: {
        bool found = false;
        for (auto &d : s_.data_services)
            if (d.type == (int)evt->dsd.type && d.mime == evt->dsd.mime_type) found = true;
        if (!found) {
            s_.data_services.push_back(DataServiceInfo{(int)evt->dsd.access, (int)evt->dsd.type, evt->dsd.mime_type});
            bump();
        }
        break;
    }
    case NRSC5_EVENT_AUDIO_SERVICE: {
        unsigned p = evt->audio_service.program;
        if (p < 8) {
            ProgramState &ps = s_.programs[p];
            bool changed = !ps.have_service || ps.codec_mode != (int)evt->audio_service.codec_mode ||
                           ps.common_delay != (int)evt->audio_service.common_delay;
            ps.present = true;
            ps.have_service = true;
            ps.type = evt->audio_service.type;
            ps.access = evt->audio_service.access;
            ps.codec_mode = evt->audio_service.codec_mode;
            ps.blend_control = evt->audio_service.blend_control;
            ps.digital_gain_db = evt->audio_service.digital_audio_gain;
            ps.common_delay = evt->audio_service.common_delay;
            ps.latency = evt->audio_service.latency;
            if (changed) bump();
        }
        break;
    }
    case NRSC5_EVENT_EMERGENCY_ALERT: {
        if (evt->emergency_alert.message) {
            std::string msg = trim(evt->emergency_alert.message);
            if (!s_.alert.active || msg != s_.alert.message) {
                s_.alert.active = true;
                s_.alert.message = msg;
                s_.alert.category1 = evt->emergency_alert.category1;
                s_.alert.category2 = evt->emergency_alert.category2;
                s_.alert.location_format = evt->emergency_alert.location_format;
                s_.alert.locations.assign(evt->emergency_alert.locations,
                                          evt->emergency_alert.locations + evt->emergency_alert.num_locations);
                s_.alert.control_hex.clear();
                for (int i = 0; i < evt->emergency_alert.control_data_length; i++)
                    s_.alert.control_hex += strprintf("%02x", evt->emergency_alert.control_data[i]);
                s_.alert.received = wall_seconds();
                log_warn("nrsc5", "emergency alert: %s", msg.c_str());
                bump();
            }
        } else if (s_.alert.active) {
            s_.alert.active = false;
            s_.alert.ended = wall_seconds();
            log_info("nrsc5", "emergency alert ended");
            bump();
        }
        break;
    }
    case NRSC5_EVENT_HERE_IMAGE: {
        HereImage h;
        h.type = evt->here_image.image_type;
        h.seq = evt->here_image.seq;
        h.n1 = evt->here_image.n1;
        h.n2 = evt->here_image.n2;
        h.name = s_or_empty(evt->here_image.name);
        h.time_utc = tm_to_string(evt->here_image.time_utc);
        h.lat1 = evt->here_image.latitude1;
        h.lon1 = evt->here_image.longitude1;
        h.lat2 = evt->here_image.latitude2;
        h.lon2 = evt->here_image.longitude2;
        if (evt->here_image.data && evt->here_image.size)
            h.data = std::make_shared<const std::string>((const char *)evt->here_image.data, (size_t)evt->here_image.size);
        h.received = wall_seconds();
        h.serial = serial_++;
        // keep the newest copy of each tile
        for (auto it = s_.here.begin(); it != s_.here.end(); ++it) {
            if (it->type == h.type && it->n1 == h.n1 && (h.type == NRSC5_HERE_IMAGE_TRAFFIC || it->name == h.name)) {
                s_.here.erase(it);
                break;
            }
        }
        s_.here.push_back(h);
        if (s_.here.size() > 40) s_.here.erase(s_.here.begin());
        log_debug("nrsc5", "HERE %s image %s (%d/%d)", h.type == NRSC5_HERE_IMAGE_TRAFFIC ? "traffic" : "weather",
                  h.name.c_str(), h.n1, h.n2);
        bump();
        break;
    }
    case NRSC5_EVENT_EXCITER_INFO:
    case NRSC5_EVENT_IMPORTER_INFO: {
        bool ex = evt->event == NRSC5_EVENT_EXCITER_INFO;
        VersionInfo &v = ex ? s_.exciter : s_.importer;
        VersionInfo n;
        n.have = true;
        n.manufacturer = ex ? s_or_empty(evt->exciter_info.manufacturer_id) : s_or_empty(evt->importer_info.manufacturer_id);
        for (int i = 0; i < 4; i++) {
            n.core[i] = ex ? evt->exciter_info.core_version[i] : evt->importer_info.core_version[i];
            n.mfr[i] = ex ? evt->exciter_info.manufacturer_version[i] : evt->importer_info.manufacturer_version[i];
        }
        n.core_status = ex ? evt->exciter_info.core_status : evt->importer_info.core_status;
        n.mfr_status = ex ? evt->exciter_info.manufacturer_status : evt->importer_info.manufacturer_status;
        n.importer_connected = ex ? evt->exciter_info.importer_connected : -1;
        if (!v.have || v.manufacturer != n.manufacturer || v.importer_connected != n.importer_connected) bump();
        v = n;
        break;
    }
    case NRSC5_EVENT_LOCAL_TIME:
        if (!s_.have_local_time || s_.utc_offset_min != evt->local_time.utc_offset) bump();
        s_.have_local_time = true;
        s_.utc_offset_min = evt->local_time.utc_offset;
        s_.dst_regional = evt->local_time.dst_regional;
        s_.dst_local = evt->local_time.dst_local;
        s_.dst_schedule = evt->local_time.dst_schedule;
        break;
    case NRSC5_EVENT_LEAP_SECOND_OFFSET:
        if (!s_.have_leap) bump();
        s_.have_leap = true;
        s_.leap_pending = evt->leap_second_offset.pending_offset;
        s_.leap_current = evt->leap_second_offset.current_offset;
        s_.leap_alfn = evt->leap_second_offset.pending_alfn;
        break;
    default:
        break;
    }
}

}  // namespace hdrx
