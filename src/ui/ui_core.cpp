// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/ui_core.h"

#include <cmath>
#include <cstdio>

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

}  // namespace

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

    static const char* const kFile[kWeights] = {"Montserrat-Regular.ttf", "Montserrat-Medium.ttf", "Montserrat-SemiBold.ttf", "Montserrat-Bold.ttf"};
    fonts = Fonts{};
    fonts.montserrat = true;
    for (const char* f : kFile)
        if (!readable(font_dir + f)) fonts.montserrat = false;
    if (fonts.montserrat) {
        for (int w = 0; w < kWeights; ++w)
            if (!(fonts.face[w] = io.Fonts->AddFontFromFileTTF((font_dir + kFile[w]).c_str()))) fonts.montserrat = false;
    }
    if (fonts.montserrat) fonts.note = "Montserrat";
    else {
        io.Fonts->Clear();
        const std::string reg = xp_font_dir + "Roboto-Regular.ttf", bold = xp_font_dir + "Roboto-Bold.ttf";
        ImFont* r = readable(reg) ? io.Fonts->AddFontFromFileTTF(reg.c_str()) : nullptr;
        ImFont* b = readable(bold) ? io.Fonts->AddFontFromFileTTF(bold.c_str()) : r;
        fonts.note = r ? "X-Plane's Roboto (Montserrat missing in " + font_dir + ")" : "built-in font (no font files found)";
        if (!r) r = b = io.Fonts->AddFontDefault();
        fonts.face[kRegular] = fonts.face[kMedium] = r;
        fonts.face[kSemiBold] = fonts.face[kBold] = b ? b : r;
    }
    return ctx;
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
            const bool lit = c == 0 || row == 2;  // the L
            dl->AddCircleFilled(ImVec2(pos.x + kAt[c] * k, pos.y + kAt[row] * k), (lit ? 72 : 36) * k, lit ? col::kAmber : IM_COL32(255, 255, 255, 115), 32);
        }
}

}  // namespace ui
