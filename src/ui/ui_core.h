// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Look of LumenGrid's windows: colours, Montserrat, the LumenGrid icon. No X-Plane calls in here, so the same code also
// draws the test pictures outside the sim. All positions and sizes are real screen pixels.
#include <imgui.h>

#include <string>
#include <vector>

#include "ui/icons.h"

namespace ui {

namespace col {
constexpr ImU32 kSidebar = IM_COL32(0x17, 0x17, 0x17, 255);
constexpr ImU32 kMain = IM_COL32(0x1C, 0x1C, 0x1C, 255);
constexpr ImU32 kCard = IM_COL32(0x28, 0x28, 0x28, 255);
constexpr ImU32 kButton = IM_COL32(0x36, 0x36, 0x36, 255);
constexpr ImU32 kButtonHot = IM_COL32(0x42, 0x42, 0x42, 255);
constexpr ImU32 kPopup = IM_COL32(0x29, 0x26, 0x22, 255);
constexpr ImU32 kBorder = IM_COL32(0x30, 0x30, 0x30, 255);
constexpr ImU32 kText = IM_COL32(0xFF, 0xFF, 0xFF, 255);
constexpr ImU32 kMenuText = IM_COL32(0xBD, 0xB8, 0xB0, 255);
constexpr ImU32 kDim = IM_COL32(0xA8, 0xA0, 0x96, 255);  // warm grey: readable on the glow
constexpr ImU32 kIcon = IM_COL32(0x96, 0x90, 0x88, 255);
// Dark glass over the window's glow; drawn by glass(), which works out the finished colour. Over kMain about 282828, 363636, 424242.
constexpr ImU32 kGlass = IM_COL32(0xFF, 0xF6, 0xEA, 14);
constexpr ImU32 kGlassButton = IM_COL32(0xFF, 0xF6, 0xEA, 18);
constexpr ImU32 kGlassHot = IM_COL32(0xFF, 0xF6, 0xEA, 32);
constexpr ImU32 kNoGlass = IM_COL32(0xFF, 0xF6, 0xEA, 0);
constexpr ImU32 kCream = IM_COL32(0xF0, 0xCB, 0x92, 255);  // where titles fade to
constexpr ImU32 kGreen = IM_COL32(0x5F, 0xC9, 0x7E, 255);  // status only
constexpr ImU32 kYellow = IM_COL32(0xE9, 0xC4, 0x4F, 255);
constexpr ImU32 kRed = IM_COL32(0xE8, 0x6A, 0x5E, 255);
constexpr ImU32 kAmber = IM_COL32(0xF5, 0xB1, 0x4C, 255);
}  // namespace col

enum Weight { kRegular, kMedium, kSemiBold, kBold, kWeights };

struct Fonts {
    ImFont* face[kWeights] = {};
    bool montserrat = false;  // false: Montserrat's files could not be read, X-Plane's own font is used
    std::string note;         // what was loaded, for the log
    float em[kWeights] = {1, 1, 1, 1};  // ImGui counts a font's whole line height, designs its "em": the factor between them
    struct IconSlot { Icon icon; int px; int rect; };
    int grain = -1;  // film grain tile in the font picture
    // How see-through colours are mixed. X-Plane 12.4.4's own drawing does it in linear light: a little white over a dark
    // window comes out far brighter than in OpenGL or a picture editor. So our surfaces are drawn in finished, solid
    // colours (kit.cpp: glass()), and the few see-through things left (grain, halos) use this.
    bool linear = false;
    std::vector<IconSlot> icons;  // line icons already drawn into the font picture, one per size used
};

// New ImGui context with LumenGrid's settings and fonts. `font_dir`: LumenGrid's fonts folder, `xp_font_dir`: X-Plane's
// (used when Montserrat is missing). Both end with a path separator. Makes the new context current.
// Copy and paste of text boxes go through these (UTF-8); set them before the first window. Null: no clipboard.
extern bool (*g_clipboard_get)(std::string& out);
extern bool (*g_clipboard_set)(const std::string& text);
ImGuiContext* create_context(const std::string& font_dir, const std::string& xp_font_dir, Fonts& fonts);

// A font size as designs give it, in screen pixels -> ImGui's size. Always whole, so no letter is ever stretched.
float font_px(const Fonts& f, Weight w, float em_px);

// A Lucide line icon centred at `c`, `size` screen pixels wide, lines `stroke` pixels wide. Drawn once per size, at that size.
void icon(ImDrawList* dl, Fonts& f, Icon i, ImVec2 c, float size, float stroke, ImU32 color);

// Fine film grain over a rectangle, one grain per screen pixel. It only darkens, by a share of the colour below: even on
// every surface, no bright specks. kGrainMean is how much darker the surface gets on average.
constexpr float kGrain = 0.30f, kGrainMean = kGrain / 2;
void film_grain(ImDrawList* dl, Fonts& f, ImVec2 a, ImVec2 b, int row = 0);  // row: first row of the tile, for thin strips

// Text with its top-left corner at `pos`, on whole pixels, `px` high.
void text(ImDrawList* dl, const Fonts& f, Weight w, float px, ImVec2 pos, ImU32 color, const char* s);
ImVec2 text_size(const Fonts& f, Weight w, float px, const char* s);

// assets/icon/lumengrid-transparent.svg from its shapes, `size` pixels wide and high: sharp at every size.
void lumengrid_icon(ImDrawList* dl, ImVec2 pos, float size);

}  // namespace ui
