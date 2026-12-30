// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// LumenGrid's small windows, in the look of the settings window: About / What's new, the update notice, the invitation to
// Discord and the short message on the screen. No X-Plane calls.
#include "ui/kit.h"

namespace ui {

struct SmallActions { bool close = false, drag_start = false, dragging = false; };

// About and What's new, two tabs. `tab`: 0 or 1.
SmallActions draw_about(Ui& u, int& tab, const char* version, bool& open_page);
constexpr int kAboutViewW = 560, kAboutViewH = 660;

// `offer`: a newer version: download, later, skip. Else just OK.
struct NoticeAction : SmallActions { bool download = false, skip = false; };
NoticeAction draw_notice(Ui& u, const char* head, const char* text, bool offer);
constexpr int kNoticeW = 480, kNoticeH = 164;

// The invitation to Discord. It says itself that it comes only once.
struct InviteAction : SmallActions { bool join = false; };
InviteAction draw_invite(Ui& u, const char* text, const char* address);
constexpr int kInviteW = 480, kInviteH = 232;

// The whole window is the message; `t` 0..1 fades it. True: clicked away.
bool draw_message(Ui& u, const char* text, float t);
constexpr int kMessageH = 44, kMessagePad = 64;  // width: the text plus this

}  // namespace ui
