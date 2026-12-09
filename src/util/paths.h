#pragma once

#include <string>

namespace hdrx {

// ~/Library/Application Support/HDRx on macOS, $XDG_CONFIG_HOME/hdrx or ~/.config/hdrx
// elsewhere. HDRX_CONFIG_DIR overrides it (used by the tests).
std::string config_dir();
// Where recordings, reports and saved images go by default (~/Music/HDRx on macOS,
// ~/HDRx elsewhere). HDRX_DATA_DIR overrides it.
std::string data_dir();
std::string desktop_dir();
std::string home_dir();

bool make_dirs(const std::string &path);
bool file_exists(const std::string &path);
bool is_dir(const std::string &path);
long long file_size(const std::string &path);
std::string path_join(const std::string &a, const std::string &b);
std::string basename_of(const std::string &path);
std::string dirname_of(const std::string &path);
std::string extension_of(const std::string &path);  // lower case, without the dot
std::string timestamp_for_filename();               // 2026-11-29_131500
std::string sanitize_filename(const std::string &s);
bool write_file(const std::string &path, const void *data, size_t size);
bool read_file(const std::string &path, std::string &out);

}  // namespace hdrx
