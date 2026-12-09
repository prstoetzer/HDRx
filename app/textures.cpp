#include "textures.h"

#include <SDL.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "util/applog.h"

namespace hdrx {

bool decode_image(const std::string &data, std::vector<uint8_t> &rgba, int &w, int &h)
{
    if (data.empty() || data.size() > (64u << 20)) return false;
    int comp = 0;
    if (!stbi_info_from_memory((const stbi_uc *)data.data(), (int)data.size(), &w, &h, &comp)) return false;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
    stbi_uc *px = stbi_load_from_memory((const stbi_uc *)data.data(), (int)data.size(), &w, &h, &comp, 4);
    if (!px) return false;
    rgba.assign(px, px + (size_t)w * h * 4);
    stbi_image_free(px);
    return true;
}

bool write_png(const std::string &path, const uint8_t *rgba, int w, int h)
{
    return stbi_write_png(path.c_str(), w, h, 4, rgba, w * 4) != 0;
}

Tex Textures::image(uint64_t key, const Bytes &data)
{
    auto it = img_.find(key);
    if (it != img_.end()) {
        it->second.last = frame_;
        return it->second.tex;
    }
    Entry e;
    e.last = frame_;
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (r_ && data && decode_image(*data, px, w, h)) {
        SDL_Texture *t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (t) {
            SDL_UpdateTexture(t, nullptr, px.data(), w * 4);
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
            e.tex = Tex{t, w, h};
        }
    } else {
        e.failed = true;
    }
    img_[key] = e;
    return e.tex;
}

Tex Textures::rgba(const std::string &name, const uint32_t *pixels, int w, int h)
{
    Tex &t = streams_[name];
    if (!t.t || t.w != w || t.h != h) {
        if (t.t) SDL_DestroyTexture(t.t);
        t.t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        t.w = w;
        t.h = h;
        if (t.t) SDL_SetTextureBlendMode(t.t, SDL_BLENDMODE_BLEND);
    }
    if (t.t) SDL_UpdateTexture(t.t, nullptr, pixels, w * 4);
    return t;
}

void Textures::frame()
{
    frame_++;
    if (frame_ % 120 != 0) return;
    for (auto it = img_.begin(); it != img_.end();) {
        if (frame_ - it->second.last > 1800) {
            if (it->second.tex.t) SDL_DestroyTexture(it->second.tex.t);
            it = img_.erase(it);
        } else {
            ++it;
        }
    }
}

void Textures::clear()
{
    for (auto &kv : img_)
        if (kv.second.tex.t) SDL_DestroyTexture(kv.second.tex.t);
    img_.clear();
    for (auto &kv : streams_)
        if (kv.second.t) SDL_DestroyTexture(kv.second.t);
    streams_.clear();
}

}  // namespace hdrx
