// Pictures from the air (album art, logos, maps) and generated images as SDL textures.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "radio/station.h"

struct SDL_Renderer;
struct SDL_Texture;

namespace hdrx {

struct Tex {
    SDL_Texture *t = nullptr;
    int w = 0, h = 0;
    explicit operator bool() const { return t != nullptr; }
    ImTextureID id() const { return (ImTextureID)(intptr_t)t; }
};

class Textures {
public:
    void init(SDL_Renderer *r) { r_ = r; }
    ~Textures() { clear(); }
    // Decodes PNG/JPEG data once per key; failed decodes are remembered too.
    Tex image(uint64_t key, const Bytes &data);
    // A streaming RGBA texture (spectrum waterfalls), created or resized as needed.
    Tex rgba(const std::string &name, const uint32_t *pixels, int w, int h);
    void frame();     // ages entries; frees unused textures
    void clear();
    size_t count() const { return img_.size(); }

private:
    struct Entry {
        Tex tex;
        int last = 0;
        bool failed = false;
    };
    SDL_Renderer *r_ = nullptr;
    std::map<uint64_t, Entry> img_;
    std::map<std::string, Tex> streams_;
    int frame_ = 0;
};

// Decode an image to RGBA (for tests and saving): false on failure or if too large.
bool decode_image(const std::string &data, std::vector<uint8_t> &rgba, int &w, int &h);
bool write_png(const std::string &path, const uint8_t *rgba, int w, int h);

}  // namespace hdrx
