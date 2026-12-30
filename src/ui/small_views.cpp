// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/small_views.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace ui {
namespace {

const char* const kAbout[] = {
    "Real regional mix of orange sodium and white LED lamps",
    "Lamps come on gradually at dusk; late at night some streets go dark or dim, where that is the practice",
    "A few failing lamps flicker, a few are burned out",
    "Far traffic on motorways and main roads, car parks and motorway junctions",
    "House light in built-up areas, the countryside stays dark",
    "Lamps load during the loading screen, so flights start fully lit",
    "Far streets are thinned and loaded in the background to keep it light on your PC",
    "Commands for keys and buttons: see README.txt",
};
const char* const kNew[] = {
    "Far lights stay put when you turn the outside camera or drag the replay slider",
    "No more boxes at the horizon, and no white band when you look from low down",
    "Cities past 50 km no longer go dark when the camera is far from the aircraft",
    "Far cities look closer to real life: dimmer side streets, brighter avenues, mixed lamp colours",
    "Less work for the CPU, less memory, and X-Plane no longer stands still when it starts",
    "All your settings and presets are kept",
};

void begin(Ui& u, const char* id) {
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(u.size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
    ImGui::Begin(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    u.dl = ImGui::GetWindowDrawList();
    u.tip = nullptr;
}
void end() {
    ImGui::End();
    ImGui::PopStyleVar(3);
}
void drag_strip(Ui& u, SmallActions& a, float h) {
    ImGui::SetNextItemAllowOverlap();
    const Hit d = hit(u, "drag", {0, 0, u.size.x, h});
    a.drag_start = ImGui::IsItemActivated();
    a.dragging = d.held;
}

}  // namespace

SmallActions draw_about(Ui& u, int& tab, const char* version, bool& open_page) {
    SmallActions a;
    begin(u, "about");
    backdrop(u, 0);
    drag_strip(u, a, u.P(88));
    const float W = u.size.x, H = u.size.y, x0 = u.P(32), x1 = W - u.P(32);
    if (icon_button(u, "close", {W - u.P(48), u.P(20), W - u.P(16), u.P(52)}, Icon::kX)) a.close = true;
    lumengrid_icon(u.dl, {x0, u.P(28)}, u.P(44));
    title(u, 20, x0 + u.P(60), u.P(40), "LumenGrid");
    label(u, kRegular, 12, x0 + u.P(60), u.P(62), col::kDim, (std::string("Version ") + version).c_str());

    static const char* const kTabs[2] = {"About", "What\xE2\x80\x99s new"};
    segments(u, "tabs", {x0, u.P(92), x0 + u.P(248), u.P(128)}, kTabs, 2, tab);

    // The text scrolls if the window is low.
    const float top = u.P(144), bottom = H - u.P(76);
    ImGui::SetCursorScreenPos({0, top});
    ImGui::BeginChild(tab ? "new" : "about", {W, bottom - top}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav);
    ImDrawList* outer = u.dl;
    u.dl = ImGui::GetWindowDrawList();
    const float y0 = top - ImGui::GetScrollY(), tw = x1 - x0 - u.P(64);
    float y = y0;
    const char* const* list = tab ? kNew : kAbout;
    const int n = tab ? IM_ARRAYSIZE(kNew) : IM_ARRAYSIZE(kAbout);
    if (!tab) {
        const char* what = "Street lights for every city in X-Plane 12, from up close to the horizon. LumenGrid reads the roads of the scenery you already have and places street lamps along them, worldwide. X-Plane's own lamps stay up close; LumenGrid takes over where they fade.";
        y += paragraph(u, kRegular, 12, x0, y, x1 - x0, col::kMenuText, what) + u.P(16);
    }
    float h = u.P(28);
    for (int i = 0; i < n; ++i) h += paragraph(u, kRegular, 12, 0, 0, tw, 0, list[i], false) + (i ? u.P(8) : 0);
    card(u, {x0, y, x1, y + h});
    y += u.P(14);
    for (int i = 0; i < n; ++i) {
        line_icon(u, Icon::kCheck, x0 + u.P(24), y + u.P(9), 14, col::kIcon);
        y += paragraph(u, kRegular, 12, x0 + u.P(44), y, tw, IM_COL32(0xDC, 0xD8, 0xD2, 255), list[i]) + u.P(8);
    }
    y += u.P(6) + u.P(16);
    if (!tab) {
        y += paragraph(u, kMedium, 12, x0, y, x1 - x0, col::kText, "Built and optimized by Claude (Anthropic). Tested by saantiqz.");
        y += paragraph(u, kRegular, 12, x0, y + u.P(4), x1 - x0, col::kDim, "Free software, GPL v3. Window: Dear ImGui (MIT). Font: Montserrat (SIL Open Font License). Icons: Lucide (ISC).") + u.P(4);
    }
    ImGui::SetCursorScreenPos({x0, y + u.P(8)});
    ImGui::Dummy({1, 1});
    if (const float most = ImGui::GetScrollMaxY(); most > 1) {  // slim scrollbar
        const float h0 = bottom - top, bh = std::max(u.P(24), h0 * h0 / (h0 + most)), by0 = top + (h0 - bh) * ImGui::GetScrollY() / most;
        box(u, {W - u.P(14), by0, W - u.P(10), by0 + bh}, 2, IM_COL32(0x5C, 0x55, 0x4C, 255));
    }
    ImGui::EndChild();
    u.dl = outer;

    const float by = H - u.P(56);
    if (button(u, "page", {x0, by, x0 + u.P(192), by + u.P(36)}, "Download page", true, Icon::kExternalLink)) open_page = true;
    if (button(u, "ok", {x1 - u.P(96), by, x1, by + u.P(36)}, "Close")) a.close = true;
    end();
    return a;
}

NoticeAction draw_notice(Ui& u, const char* head, const char* text, bool offer) {
    NoticeAction a;
    begin(u, "notice");
    backdrop(u, 0);
    drag_strip(u, a, u.P(56));
    const float W = u.size.x, H = u.size.y, x0 = u.P(24), x1 = W - u.P(24);
    if (icon_button(u, "close", {W - u.P(44), u.P(12), W - u.P(12), u.P(44)}, Icon::kX)) a.close = true;
    lumengrid_icon(u.dl, {x0, u.P(28)}, u.P(32));
    title(u, 17, x0 + u.P(48), u.P(34), head);
    paragraph(u, kRegular, 12, x0 + u.P(48), u.P(48), x1 - x0 - u.P(48), IM_COL32(0xC8, 0xC2, 0xBA, 255), text);
    const float by = H - u.P(56), bh = u.P(36), gap = u.P(8);
    if (offer) {
        const float w = x1 - x0 - 2 * gap, w1 = std::round(w * 0.44f), w2 = std::round(w * 0.20f);
        if (button(u, "download", {x0, by, x0 + w1, by + bh}, "Download page", true, Icon::kDownload)) a.download = a.close = true;
        if (button(u, "later", {x0 + w1 + gap, by, x0 + w1 + gap + w2, by + bh}, "Later")) a.close = true;
        if (button(u, "skip", {x0 + w1 + w2 + 2 * gap, by, x1, by + bh}, "Skip this version")) a.skip = a.close = true;
    } else if (button(u, "ok", {x1 - u.P(96), by, x1, by + bh}, "OK")) a.close = true;
    end();
    return a;
}

InviteAction draw_invite(Ui& u, const char* text, const char* address) {
    InviteAction a;
    begin(u, "invite");
    backdrop(u, 0);
    drag_strip(u, a, u.P(56));
    const float W = u.size.x, H = u.size.y, x0 = u.P(24), x1 = W - u.P(24), xt = x0 + u.P(48);
    if (icon_button(u, "close", {W - u.P(44), u.P(12), W - u.P(12), u.P(44)}, Icon::kX)) a.close = true;
    lumengrid_icon(u.dl, {x0, u.P(28)}, u.P(32));
    title(u, 17, xt, u.P(34), "Join the LumenGrid Discord");
    const float y = u.P(50) + paragraph(u, kRegular, 12, xt, u.P(50), x1 - xt, IM_COL32(0xC8, 0xC2, 0xBA, 255), text);
    label(u, kMedium, 12, xt, y + u.P(10), col::kCream, address);  // to type it somewhere else, in VR for example
    const Rect once{x0, H - u.P(112), x1, H - u.P(72)};
    card(u, once);
    line_icon(u, Icon::kInfo, once.x0 + u.P(24), once.cy(), 16, col::kAmber);
    label(u, kSemiBold, 13, once.x0 + u.P(48), once.cy(), col::kText, "This is a one-time message. It will never appear again.");
    const float by = H - u.P(56), bh = u.P(36), gap = u.P(8), w = std::round((x1 - x0 - gap) * 0.64f);
    if (button(u, "join", {x0, by, x0 + w, by + bh}, "Join the Discord", true, Icon::kExternalLink)) a.join = a.close = true;
    if (button(u, "no", {x0 + w + gap, by, x1, by + bh}, "No thanks")) a.close = true;
    end();
    return a;
}

bool draw_message(Ui& u, const char* text, float t) {
    begin(u, "message");
    const Hit h = hit(u, "all", {0, 0, u.size.x, u.size.y});
    auto a = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | (ImU32)std::lround((c >> IM_COL32_A_SHIFT) * t) << IM_COL32_A_SHIFT; };
    box(u, {0, 0, u.size.x, u.size.y}, 10, a(IM_COL32(0x20, 0x1D, 0x1A, 250)), a(IM_COL32(0x5A, 0x4C, 0x3A, 255)));
    if (t > 0.5f) lumengrid_icon(u.dl, {u.P(16), std::round(u.size.y / 2 - u.P(20) / 2)}, u.P(20));  // the icon is never faded
    label(u, kMedium, 13, u.P(48), std::round(u.size.y / 2), a(col::kText), text);
    end();
    return h.clicked;
}

}  // namespace ui
