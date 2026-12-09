// HDRx: HD Radio receiver app for Airspy Mini / R2 and Airspy HF+.
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "app.h"
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include "radio/nrsc5_api.h"
#include "util/applog.h"
#include "util/paths.h"

extern const unsigned char font_roboto_medium[];
extern const std::size_t font_roboto_medium_size;
extern const unsigned char font_cousine[];
extern const std::size_t font_cousine_size;

using namespace hdrx;

static void usage()
{
    printf("HDRx %s - HD Radio receiver for Airspy Mini / R2 and Airspy HF+\n\n"
           "  --iq FILE            play an I/Q recording (cu8, cs8, cs16, cf32, WAV)\n"
           "  --iq-format F --iq-rate SPS --iq-center HZ\n"
           "  --virtual DIR        a folder of band recordings that acts as a receiver\n"
           "  --windowed W H       window size\n"
           "  --null-audio         no audio output\n"
           "  --autotest FILE      run a UI test script (see tests/)\n"
           "  --config-dir DIR     keep settings in DIR\n"
           "  --check              start SDL and nrsc5, report, and quit\n"
           "  -v, --verbose        log to the terminal\n"
           "  --version\n",
           HDRX_VERSION);
}

int main(int argc, char **argv)
{
    AppOptions opt;
    int ww = 0, wh = 0;
    bool check = false, verbose = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--iq") opt.iq_file = next();
        else if (a == "--iq-format") opt.iq_format = next();
        else if (a == "--iq-rate") opt.iq_rate = atof(next().c_str());
        else if (a == "--iq-center") opt.iq_center = atof(next().c_str());
        else if (a == "--virtual") opt.virtual_dir = next();
        else if (a == "--windowed") { ww = atoi(next().c_str()); wh = atoi(next().c_str()); }
        else if (a == "--null-audio") opt.null_audio = true;
        else if (a == "--autotest") opt.autotest = next();
        else if (a == "--config-dir") setenv("HDRX_CONFIG_DIR", next().c_str(), 1);
        else if (a == "--check") check = true;
        else if (a == "-v" || a == "--verbose") verbose = true;
        else if (a == "--version") { printf("HDRx %s\n", HDRX_VERSION); return 0; }
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a.rfind("-psn_", 0) == 0) { /* macOS Finder argument */ }
        else if (!a.empty() && a[0] != '-' && opt.iq_file.empty()) opt.iq_file = a;
        else { fprintf(stderr, "HDRx: unknown option %s\n", a.c_str()); usage(); return 2; }
    }
    AppLog::get().set_echo(verbose || !opt.autotest.empty() || check, verbose ? LogLevel::Debug : LogLevel::Info);
    log_info("app", "HDRx %s starting", HDRX_VERSION);

    SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "1");
    SDL_SetHint(SDL_HINT_VIDEO_HIGHDPI_DISABLED, "0");
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "HDRx: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    AppSettings saved;
    saved.load(path_join(config_dir(), "settings.ini"));
    if (ww <= 0) { ww = saved.win_w; wh = saved.win_h; }
    int wx = saved.win_x >= 0 ? saved.win_x : SDL_WINDOWPOS_CENTERED;
    int wy = saved.win_y >= 0 ? saved.win_y : SDL_WINDOWPOS_CENTERED;
    SDL_Window *win = SDL_CreateWindow("HDRx", wx, wy, ww, wh, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) {
        fprintf(stderr, "HDRx: SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowMinimumSize(win, 860, 560);
    bool vsync = true;
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) {
        vsync = false;
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!ren) {
        fprintf(stderr, "HDRx: SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_RendererInfo ri;
    SDL_GetRendererInfo(ren, &ri);
    if (!(ri.flags & SDL_RENDERER_PRESENTVSYNC)) vsync = false;
    log_info("app", "SDL %s video, %s renderer%s, %s audio", SDL_GetCurrentVideoDriver(), ri.name, vsync ? " (vsync)" : "",
             SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "no");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    static std::string ini = path_join(config_dir(), "imgui.ini");
    make_dirs(config_dir());
    io.IniFilename = ini.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;   // the arrow keys tune
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    Fonts fonts;
    fonts.ui = io.Fonts->AddFontFromMemoryTTF((void *)font_roboto_medium, (int)font_roboto_medium_size, 15.0f, &fc);
    fonts.mono = io.Fonts->AddFontFromMemoryTTF((void *)font_cousine, (int)font_cousine_size, 14.0f, &fc);
    io.FontDefault = fonts.ui;
    ui::apply_style(saved.ui_scale);
    ImGui::GetStyle().FontSizeBase = 15.0f;
    ImGui::GetStyle().FontScaleMain = saved.ui_scale;
    ImGui_ImplSDL2_InitForSDLRenderer(win, ren);
    ImGui_ImplSDLRenderer2_Init(ren);

    if (check) {
        const char *nv = nullptr;
        nrsc5_get_version(&nv);
        printf("HDRx %s check: SDL %s video, %s renderer, %s audio; nrsc5 %s; %s\n", HDRX_VERSION, SDL_GetCurrentVideoDriver(),
               ri.name, SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "no", nv ? nv : "?",
               tuner_library_versions().c_str());
        auto t = list_tuners();
        for (auto &d : t) printf("  receiver: %s\n", d.label.c_str());
        // render one frame to make sure the renderer and fonts work
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        ImGui::Begin("check");
        ImGui::Text("HDRx");
        ImGui::End();
        ImGui::Render();
        SDL_RenderSetScale(ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_RenderClear(ren);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), ren);
        SDL_RenderPresent(ren);
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        printf("ok\n");
        return 0;
    }

    App *app = new App;
    app->init(win, ren, opt, fonts);
    while (!app->quit()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL2_ProcessEvent(&e);
            app->handle_event(e);
        }
        if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(50);
            continue;
        }
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        app->frame();
        ImGui::Render();
        // ImGui works in window coordinates (points), as the mouse does; SDL_Renderer works in
        // pixels, and a Retina display has two of those per point. Scale the drawing up to
        // the pixels, as Dear ImGui's own SDL_Renderer example does. Without this the UI is
        // drawn at half size in one corner, clipped, and the mouse misses what it points at.
        SDL_RenderSetScale(ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(ren, 19, 22, 27, 255);
        SDL_RenderClear(ren);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), ren);
        app->after_render();
        SDL_RenderPresent(ren);
        if (!vsync) SDL_Delay(16);
    }
    app->shutdown();
    delete app;
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
