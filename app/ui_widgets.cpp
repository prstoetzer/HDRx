// Colours, style and small drawing helpers.
#include <cmath>
#include <ctime>

#include "app.h"
#include "imgui_internal.h"
#include "util/applog.h"

namespace hdrx {
namespace ui {

const ImVec4 kAccent(0.29f, 0.60f, 1.00f, 1.0f);
const ImVec4 kAccentDim(0.16f, 0.33f, 0.58f, 1.0f);
const ImVec4 kDigital(0.24f, 0.80f, 0.52f, 1.0f);
const ImVec4 kAnalog(0.95f, 0.66f, 0.25f, 1.0f);
const ImVec4 kAlert(0.90f, 0.28f, 0.30f, 1.0f);
const ImVec4 kText(0.92f, 0.94f, 0.97f, 1.0f);
const ImVec4 kTextDim(0.58f, 0.63f, 0.70f, 1.0f);
const ImVec4 kPanel(0.105f, 0.120f, 0.145f, 1.0f);
const ImVec4 kPanel2(0.140f, 0.160f, 0.195f, 1.0f);
const ImVec4 kGood(0.24f, 0.80f, 0.52f, 1.0f);
const ImVec4 kWarn(0.95f, 0.72f, 0.25f, 1.0f);
const ImVec4 kBad(0.90f, 0.28f, 0.30f, 1.0f);

ImU32 col(const ImVec4 &c, float alpha) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha)); }

void apply_style(float scale)
{
    ImGuiStyle &s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 8;
    s.ChildRounding = 8;
    s.FrameRounding = 6;
    s.PopupRounding = 6;
    s.GrabRounding = 6;
    s.TabRounding = 6;
    s.ScrollbarRounding = 8;
    s.WindowBorderSize = 1;
    s.FrameBorderSize = 0;
    s.ItemSpacing = ImVec2(8, 6);
    s.FramePadding = ImVec2(9, 5);
    s.WindowPadding = ImVec2(12, 10);
    s.CellPadding = ImVec2(6, 3);
    ImVec4 *c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.075f, 0.085f, 0.105f, 1.0f);
    c[ImGuiCol_ChildBg] = kPanel;
    c[ImGuiCol_PopupBg] = ImVec4(0.11f, 0.125f, 0.15f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.25f, 0.29f, 0.36f, 0.55f);
    c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.19f, 0.23f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.22f, 0.25f, 0.30f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.26f, 0.30f, 0.37f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.18f, 0.205f, 0.25f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.24f, 0.28f, 0.35f, 1.0f);
    c[ImGuiCol_ButtonActive] = kAccentDim;
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.24f, 0.34f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.22f, 0.30f, 0.43f, 1.0f);
    c[ImGuiCol_HeaderActive] = kAccentDim;
    c[ImGuiCol_Tab] = ImVec4(0.14f, 0.16f, 0.20f, 1.0f);
    c[ImGuiCol_TabHovered] = ImVec4(0.24f, 0.32f, 0.46f, 1.0f);
    c[ImGuiCol_TabSelected] = ImVec4(0.18f, 0.27f, 0.42f, 1.0f);
    c[ImGuiCol_TitleBg] = ImVec4(0.08f, 0.10f, 0.13f, 0.95f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.12f, 0.20f, 0.33f, 0.97f);
    c[ImGuiCol_CheckMark] = kAccent;
    c[ImGuiCol_SliderGrab] = kAccent;
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.45f, 0.70f, 1.0f, 1.0f);
    c[ImGuiCol_PlotLines] = kAccent;
    c[ImGuiCol_PlotHistogram] = kAccent;
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.03f);
    c[ImGuiCol_Text] = kText;
    c[ImGuiCol_TextDisabled] = kTextDim;
    c[ImGuiCol_Separator] = ImVec4(0.25f, 0.29f, 0.36f, 0.6f);
    c[ImGuiCol_ResizeGrip] = ImVec4(0.29f, 0.6f, 1.0f, 0.25f);
    s.ScaleAllSizes(scale);
}

static void draw_icon(ImDrawList *dl, int icon, ImVec2 c, float r, ImU32 color)
{
    auto tri = [&](float dir, float ox) {
        dl->AddTriangleFilled(ImVec2(c.x + ox + dir * r * 0.55f, c.y), ImVec2(c.x + ox - dir * r * 0.45f, c.y - r * 0.6f),
                              ImVec2(c.x + ox - dir * r * 0.45f, c.y + r * 0.6f), color);
    };
    switch (icon) {
    case IconPrev: tri(-1, 0); break;
    case IconNext: tri(1, 0); break;
    case IconSeekPrev:
        tri(-1, -r * 0.35f);
        tri(-1, r * 0.45f);
        break;
    case IconSeekNext:
        tri(1, -r * 0.45f);
        tri(1, r * 0.35f);
        break;
    case IconRecord: dl->AddCircleFilled(c, r * 0.5f, color); break;
    case IconStop: dl->AddRectFilled(ImVec2(c.x - r * 0.42f, c.y - r * 0.42f), ImVec2(c.x + r * 0.42f, c.y + r * 0.42f), color, 2); break;
    case IconGear: {
        dl->AddCircle(c, r * 0.42f, color, 0, r * 0.18f);
        for (int i = 0; i < 8; i++) {
            float a = i * (float)M_PI / 4;
            ImVec2 p0(c.x + std::cos(a) * r * 0.52f, c.y + std::sin(a) * r * 0.52f);
            ImVec2 p1(c.x + std::cos(a) * r * 0.78f, c.y + std::sin(a) * r * 0.78f);
            dl->AddLine(p0, p1, color, r * 0.2f);
        }
        break;
    }
    case IconChart: {
        float w = r * 0.22f;
        float hs[4] = {0.35f, 0.8f, 0.55f, 1.0f};
        for (int i = 0; i < 4; i++) {
            float x = c.x - r * 0.62f + i * r * 0.36f;
            dl->AddRectFilled(ImVec2(x, c.y + r * 0.6f - hs[i] * r * 1.1f), ImVec2(x + w, c.y + r * 0.6f), color, 1);
        }
        break;
    }
    case IconMap: {
        ImVec2 p[4] = {ImVec2(c.x - r * 0.7f, c.y - r * 0.45f), ImVec2(c.x - r * 0.2f, c.y - r * 0.65f),
                       ImVec2(c.x + r * 0.25f, c.y - r * 0.45f), ImVec2(c.x + r * 0.7f, c.y - r * 0.65f)};
        for (int i = 0; i < 4; i++) dl->AddLine(p[i], ImVec2(p[i].x, p[i].y + r * 1.1f), color, r * 0.14f);
        for (int i = 0; i < 3; i++) {
            dl->AddLine(p[i], p[i + 1], color, r * 0.14f);
            dl->AddLine(ImVec2(p[i].x, p[i].y + r * 1.1f), ImVec2(p[i + 1].x, p[i + 1].y + r * 1.1f), color, r * 0.14f);
        }
        break;
    }
    case IconStar: {
        ImVec2 pts[10];
        for (int i = 0; i < 10; i++) {
            float a = -(float)M_PI / 2 + i * (float)M_PI / 5;
            float rr = (i & 1) ? r * 0.32f : r * 0.75f;
            pts[i] = ImVec2(c.x + std::cos(a) * rr, c.y + std::sin(a) * rr);
        }
        dl->AddConcavePolyFilled(pts, 10, color);
        break;
    }
    case IconSpeaker:
    case IconMute: {
        ImVec2 b0(c.x - r * 0.65f, c.y - r * 0.22f), b1(c.x - r * 0.35f, c.y + r * 0.22f);
        dl->AddRectFilled(b0, b1, color);
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.35f, c.y - r * 0.22f), ImVec2(c.x + r * 0.05f, c.y - r * 0.6f),
                              ImVec2(c.x + r * 0.05f, c.y + r * 0.6f), color);
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.35f, c.y - r * 0.22f), ImVec2(c.x + r * 0.05f, c.y + r * 0.6f),
                              ImVec2(c.x - r * 0.35f, c.y + r * 0.22f), color);
        if (icon == IconMute) {
            dl->AddLine(ImVec2(c.x + r * 0.25f, c.y - r * 0.3f), ImVec2(c.x + r * 0.75f, c.y + r * 0.3f), color, r * 0.15f);
            dl->AddLine(ImVec2(c.x + r * 0.25f, c.y + r * 0.3f), ImVec2(c.x + r * 0.75f, c.y - r * 0.3f), color, r * 0.15f);
        } else {
            dl->PathArcTo(ImVec2(c.x + r * 0.05f, c.y), r * 0.42f, -0.9f, 0.9f, 10);
            dl->PathStroke(color, 0, r * 0.13f);
            dl->PathArcTo(ImVec2(c.x + r * 0.05f, c.y), r * 0.7f, -0.9f, 0.9f, 12);
            dl->PathStroke(color, 0, r * 0.13f);
        }
        break;
    }
    case IconSearch:
        dl->AddCircle(ImVec2(c.x - r * 0.12f, c.y - r * 0.12f), r * 0.42f, color, 0, r * 0.16f);
        dl->AddLine(ImVec2(c.x + r * 0.2f, c.y + r * 0.2f), ImVec2(c.x + r * 0.62f, c.y + r * 0.62f), color, r * 0.2f);
        break;
    case IconHelp: {
        ImFont *f = ImGui::GetFont();
        float fs = r * 1.4f;
        ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, "?");
        dl->AddText(f, fs, ImVec2(c.x - ts.x / 2, c.y - ts.y / 2), color, "?");
        break;
    }
    }
}

bool icon_button(const char *id, int icon, float size, bool active, const char *tip)
{
    ImGui::PushID(id);
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, kAccentDim);
    bool pressed = ImGui::Button("##b", ImVec2(size, size));
    if (active) ImGui::PopStyleColor();
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
    ImU32 color = icon == IconRecord && active ? col(kAlert) : col(kText);
    draw_icon(ImGui::GetWindowDrawList(), icon, c, size * 0.32f, color);
    if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    ImGui::PopID();
    return pressed;
}

void lamp(const char *label, int state, const char *tip)
{
    const ImVec4 &c = state == 1 ? kGood : (state == 2 ? kWarn : (state == 3 ? kBad : ImVec4(0.3f, 0.33f, 0.38f, 1)));
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (state) dl->AddCircleFilled(ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.42f, col(c, 0.28f));
    dl->AddCircleFilled(ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.28f, col(c));
    ImGui::Dummy(ImVec2(h, h));
    ImGui::SameLine(0, 4);
    ImGui::TextUnformatted(label);
    if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
}

void meter(const char *label, float frac, ImU32 color, const char *text, float w)
{
    frac = std::max(0.0f, std::min(1.0f, frac));
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight() * 0.55f;
    float lw = label && *label ? ImGui::CalcTextSize(label).x + 8 : 0;
    if (label && *label) {
        ImGui::TextUnformatted(label);
        ImGui::SameLine(0, 8);
        p = ImGui::GetCursorScreenPos();
    }
    float bw = std::max(20.0f, w - lw);
    float y = p.y + (ImGui::GetTextLineHeight() - h) / 2;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + bw, y + h), col(ImVec4(1, 1, 1, 0.08f)), h / 2);
    if (frac > 0) dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + bw * frac, y + h), color, h / 2);
    ImGui::Dummy(ImVec2(bw, ImGui::GetTextLineHeight()));
    if (text && *text) {
        ImGui::SameLine(0, 8);
        ImGui::TextUnformatted(text);
    }
}

void graph(const char *label, const std::vector<float> &v, float lo, float hi, float w, float h, ImU32 color,
           const char *fmt, bool log10scale)
{
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col(ImVec4(0, 0, 0, 0.25f)), 4);
    auto Y = [&](float x) {
        if (log10scale) x = std::log10(std::max(x, 1e-9f));
        float t = (x - lo) / (hi - lo);
        t = std::max(0.0f, std::min(1.0f, t));
        return p.y + h - 2 - t * (h - 4);
    };
    for (int g = 1; g < 4; g++) dl->AddLine(ImVec2(p.x, p.y + h * g / 4), ImVec2(p.x + w, p.y + h * g / 4), col(ImVec4(1, 1, 1, 0.05f)));
    if (v.size() >= 2) {
        int n = (int)v.size();
        for (int i = 1; i < n; i++) {
            float x0 = p.x + w * (i - 1) / (float)(n - 1), x1 = p.x + w * i / (float)(n - 1);
            if (std::isnan(v[i - 1]) || std::isnan(v[i])) continue;
            dl->AddLine(ImVec2(x0, Y(v[i - 1])), ImVec2(x1, Y(v[i])), color, 1.5f);
        }
    }
    char buf[96];
    if (!v.empty() && !std::isnan(v.back())) {
        char val[32];
        snprintf(val, sizeof val, fmt, log10scale ? (double)v.back() : (double)v.back());
        snprintf(buf, sizeof buf, "%s  %s", label, val);
    } else {
        snprintf(buf, sizeof buf, "%s  -", label);
    }
    dl->AddText(ImVec2(p.x + 6, p.y + 3), col(kTextDim), buf);
    ImGui::Dummy(ImVec2(w, h));
}

std::string ago(double wall)
{
    double d = wall_seconds() - wall;
    if (d < 60) return strprintf("%.0f s ago", d);
    if (d < 3600) return strprintf("%.0f min ago", d / 60);
    time_t t = (time_t)wall;
    struct tm tmv;
    localtime_r(&t, &tmv);
    char buf[32];
    strftime(buf, sizeof buf, "%H:%M", &tmv);
    return buf;
}

}  // namespace ui
}  // namespace hdrx
