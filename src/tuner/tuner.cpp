#include "tuner/tuner.h"

#include "util/applog.h"
#include "util/paths.h"

namespace hdrx {

std::vector<TunerInfo> list_tuners()
{
    std::vector<TunerInfo> out;
    list_airspy(out);
    list_airspyhf(out);
    return out;
}

std::unique_ptr<Tuner> open_tuner(const TunerSpec &spec, std::string &err)
{
    const std::string &d = spec.driver;
    if (d == "file") return open_file_tuner(spec, err);
    if (d == "virtual") return open_virtual_tuner(spec.path, spec.realtime, err);
    if (d == "airspy") return open_airspy(spec.serial, err);
    if (d == "airspyhf") return open_airspyhf(spec.serial, err);
    if (d.empty()) {
        if (!spec.path.empty()) {
            TunerSpec s = spec;
            if (is_dir(spec.path)) return open_virtual_tuner(spec.path, spec.realtime, err);
            s.driver = "file";
            return open_file_tuner(s, err);
        }
        auto list = list_tuners();
        for (auto &t : list) {
            std::string e;
            auto tu = t.driver == "airspy" ? open_airspy(t.serial, e) : open_airspyhf(t.serial, e);
            if (tu) return tu;
            err = e;
        }
        if (list.empty()) err = "no Airspy or Airspy HF+ receiver found";
        return nullptr;
    }
    err = "unknown receiver type '" + d + "'";
    return nullptr;
}

}  // namespace hdrx
