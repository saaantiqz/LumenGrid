// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/ui_core.h"

#include <imgui_internal.h>  // ImFontAtlasTextureBlockQueueUpload

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "ui/icons_data.inl"

namespace ui {
namespace {

bool readable(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char h[4] = {};
    const bool ok = std::fread(h, 1, 4, f) == 4 && h[0] == 0 && h[1] == 1 && h[2] == 0 && h[3] == 0;  // a TrueType file
    std::fclose(f);
    return ok;
}

// Line height / em of a TrueType file ("hhea" ascent and descent, "head" units per em).
float line_per_em(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 1.0f;
    auto be = [&](long at, int n) { unsigned char b[4] = {}; std::fseek(f, at, SEEK_SET); if (std::fread(b, 1, n, f) != (size_t)n) return 0u; unsigned v = 0; for (int i = 0; i < n; ++i) v = v << 8 | b[i]; return v; };
    float upem = 0, asc = 0, desc = 0;
    const int tables = (int)be(4, 2);
    for (int i = 0; i < tables && i < 64; ++i) {
        const unsigned tag = be(12 + 16 * i, 4), at = be(12 + 16 * i + 8, 4);
        if (tag == 0x68656164) upem = (float)be((long)at + 18, 2);
        if (tag == 0x68686561) { asc = (float)(short)be((long)at + 4, 2); desc = (float)(short)be((long)at + 6, 2); }
    }
    std::fclose(f);
    const float k = upem > 0 ? (asc - desc) / upem : 0;
    return k > 0.5f && k < 3.0f ? k : 1.0f;
}

}  // namespace

bool (*g_clipboard_get)(std::string& out) = nullptr;
bool (*g_clipboard_set)(const std::string& text) = nullptr;
ImGuiContext* create_context(const std::string& font_dir, const std::string& xp_font_dir, Fonts& fonts) {
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // no files of its own
    io.LogFilename = nullptr;
    io.BackendPlatformName = "LumenGrid X-Plane window";
    // Glyphs are made when they are first needed, at the exact pixel size asked for.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.ConfigMacOSXBehaviors = false;  // X-Plane reports its own modifier keys, the same on every system
    ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    pio.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
        static std::string t;
        return g_clipboard_get && g_clipboard_get(t) ? t.c_str() : nullptr;
    };
    pio.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* t) { if (g_clipboard_set) g_clipboard_set(t); };

    static const char* const kFile[kWeights] = {"Montserrat-Regular.ttf", "Montserrat-Medium.ttf", "Montserrat-SemiBold.ttf", "Montserrat-Bold.ttf"};
    fonts = Fonts{};
    fonts.montserrat = true;
    for (const char* f : kFile)
        if (!readable(font_dir + f)) fonts.montserrat = false;
    if (fonts.montserrat) {
        for (int w = 0; w < kWeights; ++w)
            if (!(fonts.face[w] = io.Fonts->AddFontFromFileTTF((font_dir + kFile[w]).c_str()))) fonts.montserrat = false;
            else fonts.em[w] = line_per_em(font_dir + kFile[w]);
    }
    if (fonts.montserrat) fonts.note = "Montserrat";
    else {
        io.Fonts->Clear();
        const std::string reg = xp_font_dir + "Roboto-Regular.ttf", bold = xp_font_dir + "Roboto-Bold.ttf";
        ImFont* r = readable(reg) ? io.Fonts->AddFontFromFileTTF(reg.c_str()) : nullptr;
        ImFont* b = readable(bold) ? io.Fonts->AddFontFromFileTTF(bold.c_str()) : r;
        fonts.note = r ? "X-Plane's Roboto (Montserrat missing in " + font_dir + ")" : "built-in font (no font files found)";
        for (float& e : fonts.em) e = r ? line_per_em(reg) : 1.1f;
        if (!r) r = b = io.Fonts->AddFontDefault();
        fonts.face[kRegular] = fonts.face[kMedium] = r;
        fonts.face[kSemiBold] = fonts.face[kBold] = b ? b : r;
    }
    return ctx;
}

float font_px(const Fonts& f, Weight w, float em_px) { return std::max(6.0f, std::round(em_px * f.em[w])); }

void icon(ImDrawList* dl, Fonts& f, Icon i, ImVec2 c, float size, float stroke, ImU32 color) {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    const int px = std::max(6, (int)std::lround(size)), cell = px + 2;
    ImFontAtlasRect r;
    int id = -1;
    for (const auto& s : f.icons)
        if (s.icon == i && s.px == px) id = s.rect;
    if (id < 0) {
        id = atlas->AddCustomRect(cell, cell);
        if (id < 0 || !atlas->GetCustomRect(id, &r)) return;
        f.icons.push_back({i, px, id});
        ImTextureData* tex = atlas->TexData;
        const float k = px / 24000.0f, half = stroke / 2;
        for (int y = 0; y < cell; ++y) {
            unsigned char* out = (unsigned char*)tex->GetPixelsAt(r.x, r.y + y);
            for (int x = 0; x < cell; ++x) {
                const float qx = x - 0.5f, qy = y - 0.5f;  // pixel centre, 1 pixel border
                float best = 1e9f;
                for (const short* p = kIconPts[(int)i]; *p;) {
                    const int n = *p++;
                    for (int s = 0; s + 1 < n; ++s) {
                        const float ax = p[2 * s] * k, ay = p[2 * s + 1] * k, dx = p[2 * s + 2] * k - ax, dy = p[2 * s + 3] * k - ay, l2 = dx * dx + dy * dy;
                        const float t = l2 > 0 ? std::clamp(((qx - ax) * dx + (qy - ay) * dy) / l2, 0.0f, 1.0f) : 0.0f;
                        const float ex = ax + t * dx - qx, ey = ay + t * dy - qy;
                        best = std::min(best, ex * ex + ey * ey);
                    }
                    p += 2 * n;
                }
                const unsigned char a = (unsigned char)std::lround(std::clamp(half + 0.5f - std::sqrt(best), 0.0f, 1.0f) * 255);
                if (tex->BytesPerPixel == 1) out[x] = a;
                else { out[4 * x] = out[4 * x + 1] = out[4 * x + 2] = 255; out[4 * x + 3] = a; }
            }
        }
        ImFontAtlasTextureBlockQueueUpload(atlas, tex, r.x, r.y, cell, cell);
    }
    if (!atlas->GetCustomRect(id, &r)) return;
    const ImVec2 p(std::round(c.x - cell / 2.0f), std::round(c.y - cell / 2.0f));
    dl->AddImage(atlas->TexRef, p, ImVec2(p.x + cell, p.y + cell), r.uv0, r.uv1, color);
}

void film_grain(ImDrawList* dl, Fonts& f, ImVec2 a, ImVec2 b, int row) {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    constexpr int n = 128;
    ImFontAtlasRect r;
    if (f.grain < 0) {
        f.grain = atlas->AddCustomRect(n, n);
        if (f.grain < 0 || !atlas->GetCustomRect(f.grain, &r)) return;
        unsigned seed = 0x1D872B41;
        auto rnd = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return (seed >> 8) / 16777216.0f; };
        for (int y = 0; y < n; ++y) {
            unsigned char* o = (unsigned char*)atlas->TexData->GetPixelsAt(r.x, r.y + y);
            for (int x = 0; x < n; ++x) {
                const float dark = kGrain * (rnd() + rnd() + rnd()) / 3;  // share of brightness taken away, mostly near the middle
                const unsigned char alpha = (unsigned char)std::lround(255 * (f.linear ? 1 - std::pow(1 - dark, 2.2f) : dark));
                if (atlas->TexData->BytesPerPixel == 1) { o[x] = alpha; continue; }
                o[4 * x] = o[4 * x + 1] = o[4 * x + 2] = 255;
                o[4 * x + 3] = alpha;
            }
        }
        ImFontAtlasTextureBlockQueueUpload(atlas, atlas->TexData, r.x, r.y, n, n);
    }
    if (!atlas->GetCustomRect(f.grain, &r)) return;
    const float du = (r.uv1.x - r.uv0.x) / n, dv = (r.uv1.y - r.uv0.y) / n;
    for (float y = a.y; y < b.y; y += n)
        for (float x = a.x; x < b.x; x += n) {
            const float w = std::min<float>(n, b.x - x), h = std::min<float>(n, b.y - y);
            dl->AddImage(atlas->TexRef, {x, y}, {x + w, y + h}, {r.uv0.x, r.uv0.y + dv * row}, {r.uv0.x + du * w, r.uv0.y + dv * (row + h)}, IM_COL32_BLACK);
        }
}

void text(ImDrawList* dl, const Fonts& f, Weight w, float px, ImVec2 pos, ImU32 color, const char* s) {
    dl->AddText(f.face[w], px, ImVec2(std::round(pos.x), std::round(pos.y)), color, s);
}
ImVec2 text_size(const Fonts& f, Weight w, float px, const char* s) { return f.face[w]->CalcTextSizeA(px, 1e9f, 0.0f, s); }

void lumengrid_icon(ImDrawList* dl, ImVec2 pos, float size) {
    const float k = size / 512.0f;
    static const float kAt[3] = {80, 256, 432};
    for (int row = 0; row < 3; ++row)
        for (int c = 0; c < 3; ++c) {
            const bool lit = c == 0 || row == 2;  // the L; the others: 45 % white over the dark window, as a finished colour
            dl->AddCircleFilled(ImVec2(pos.x + kAt[c] * k, pos.y + kAt[row] * k), (lit ? 72 : 36) * k, lit ? col::kAmber : IM_COL32(0x81, 0x81, 0x81, 255), 32);
        }
}

}  // namespace ui
