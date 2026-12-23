// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Look of LumenGrid's windows: colours, Montserrat, the LumenGrid icon. No X-Plane calls in here, so the same code also
// draws the test pictures outside the sim. All positions and sizes are real screen pixels.
#include <imgui.h>

#include <string>

namespace ui {

namespace col {
constexpr ImU32 kSidebar = IM_COL32(0x17, 0x17, 0x17, 255);
constexpr ImU32 kMain = IM_COL32(0x1C, 0x1C, 0x1C, 255);
constexpr ImU32 kCard = IM_COL32(0x28, 0x28, 0x28, 255);
constexpr ImU32 kButton = IM_COL32(0x36, 0x36, 0x36, 255);
constexpr ImU32 kButtonHot = IM_COL32(0x42, 0x42, 0x42, 255);
constexpr ImU32 kPopup = IM_COL32(0x26, 0x26, 0x26, 255);
constexpr ImU32 kBorder = IM_COL32(0x30, 0x30, 0x30, 255);
constexpr ImU32 kText = IM_COL32(0xFF, 0xFF, 0xFF, 255);
constexpr ImU32 kMenuText = IM_COL32(0xB1, 0xB1, 0xB1, 255);
constexpr ImU32 kDim = IM_COL32(0x81, 0x81, 0x81, 255);
constexpr ImU32 kIcon = IM_COL32(0x86, 0x86, 0x86, 255);
constexpr ImU32 kAmber = IM_COL32(0xF5, 0xB1, 0x4C, 255);
}  // namespace col

enum Weight { kRegular, kMedium, kSemiBold, kBold, kWeights };

struct Fonts {
    ImFont* face[kWeights] = {};
    bool montserrat = false;  // false: Montserrat's files could not be read, X-Plane's own font is used
    std::string note;         // what was loaded, for the log
};

// New ImGui context with LumenGrid's settings and fonts. `font_dir`: LumenGrid's fonts folder, `xp_font_dir`: X-Plane's
// (used when Montserrat is missing). Both end with a path separator. Makes the new context current.
ImGuiContext* create_context(const std::string& font_dir, const std::string& xp_font_dir, Fonts& fonts);

// Text with its top-left corner at `pos`, on whole pixels, `px` high.
void text(ImDrawList* dl, const Fonts& f, Weight w, float px, ImVec2 pos, ImU32 color, const char* s);
ImVec2 text_size(const Fonts& f, Weight w, float px, const char* s);

// assets/icon/lumengrid-transparent.svg from its shapes, `size` pixels wide and high: sharp at every size.
void lumengrid_icon(ImDrawList* dl, ImVec2 pos, float size);

}  // namespace ui
