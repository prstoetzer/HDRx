#include "util/paths.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <pwd.h>

namespace hdrx {

std::string home_dir()
{
    const char *h = getenv("HOME");
    if (h && *h) return h;
    struct passwd *pw = getpwuid(getuid());
    return pw && pw->pw_dir ? pw->pw_dir : "/tmp";
}

std::string config_dir()
{
    if (const char *o = getenv("HDRX_CONFIG_DIR")) return o;
#ifdef __APPLE__
    return home_dir() + "/Library/Application Support/HDRx";
#else
    if (const char *x = getenv("XDG_CONFIG_HOME"))
        if (*x) return std::string(x) + "/hdrx";
    return home_dir() + "/.config/hdrx";
#endif
}

std::string data_dir()
{
    if (const char *o = getenv("HDRX_DATA_DIR")) return o;
#ifdef __APPLE__
    return home_dir() + "/Music/HDRx";
#else
    return home_dir() + "/HDRx";
#endif
}

std::string desktop_dir()
{
    std::string d = home_dir() + "/Desktop";
    return is_dir(d) ? d : home_dir();
}

bool is_dir(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool file_exists(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

long long file_size(const std::string &path)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return -1;
    return (long long)st.st_size;
}

bool make_dirs(const std::string &path)
{
    if (path.empty()) return false;
    if (is_dir(path)) return true;
    std::string cur;
    std::stringstream ss(path);
    std::string part;
    if (path[0] == '/') cur = "/";
    while (std::getline(ss, part, '/')) {
        if (part.empty()) continue;
        cur += part;
        if (!is_dir(cur) && mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) return false;
        cur += "/";
    }
    return is_dir(path);
}

std::string path_join(const std::string &a, const std::string &b)
{
    if (a.empty()) return b;
    if (b.empty()) return a;
    if (b[0] == '/') return b;
    return a.back() == '/' ? a + b : a + "/" + b;
}

std::string basename_of(const std::string &path)
{
    size_t p = path.find_last_of('/');
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string dirname_of(const std::string &path)
{
    size_t p = path.find_last_of('/');
    if (p == std::string::npos) return ".";
    if (p == 0) return "/";
    return path.substr(0, p);
}

std::string extension_of(const std::string &path)
{
    std::string b = basename_of(path);
    size_t p = b.find_last_of('.');
    if (p == std::string::npos) return "";
    std::string e = b.substr(p + 1);
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    return e;
}

std::string timestamp_for_filename()
{
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char buf[64];
    strftime(buf, sizeof buf, "%Y-%m-%d_%H%M%S", &tmv);
    return buf;
}

std::string sanitize_filename(const std::string &s)
{
    std::string out;
    for (char c : s) {
        if (c == '/' || c == '\\' || c == ':' || c == '\0' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|')
            out += '_';
        else if ((unsigned char)c >= 0x20)
            out += c;
    }
    while (!out.empty() && (out[0] == '.' || out[0] == ' ')) out.erase(0, 1);
    if (out.empty()) out = "file";
    if (out.size() > 120) out.resize(120);
    return out;
}

bool write_file(const std::string &path, const void *data, size_t size)
{
    std::string tmp = path + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size;
    ok = (fclose(f) == 0) && ok;
    if (!ok) { remove(tmp.c_str()); return false; }
    return rename(tmp.c_str(), path.c_str()) == 0;
}

bool read_file(const std::string &path, std::string &out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

}  // namespace hdrx
