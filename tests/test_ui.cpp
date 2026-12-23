// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Runs the UI test plugin in the stand-in for X-Plane: opens, draws, clicks, moves and closes its window with both ways of
// drawing and at several UI sizes. test_ui <plugin folder with fonts/> [picture folder]
#include <XPLMDefs.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "common/png_write.h"
#include "fake_xp/fake_xplm.h"

extern "C" {
int XPluginStart(char*, char*, char*);
void XPluginStop();
int XPluginEnable();
void XPluginDisable();
}
namespace {
int fails = 0;
void check(bool ok, const char* what) { if (!ok) { ++fails; std::printf("FAIL: %s\n", what); } }
struct Px { int r, g, b; };
int SW = 0, SH = 0;
std::vector<uint8_t> S;
void shot() { S = fake::shot(SW, SH); }
Px at(double x, double y) { const uint8_t* p = &S[((size_t)(y * fake::cfg.scale) * SW + (size_t)(x * fake::cfg.scale)) * 4]; return {p[0], p[1], p[2]}; }  // from the top left, X-Plane units
bool near_px(Px p, int r, int g, int b, int tol = 2) { return std::abs(p.r - r) <= tol && std::abs(p.g - g) <= tol && std::abs(p.b - b) <= tol; }
void save(const std::string& dir, const std::string& name, int x, int y, int w, int h) {
    if (dir.empty()) return;
    const float s = fake::cfg.scale;
    const int px = (int)(x * s), py = (int)(y * s), pw = (int)(w * s), ph = (int)(h * s);
    std::vector<uint8_t> o((size_t)pw * ph * 4);
    for (int r = 0; r < ph; ++r) std::memcpy(&o[(size_t)r * pw * 4], &S[((size_t)(py + r) * SW + px) * 4], (size_t)pw * 4);
    lg::write_png_rgba(dir + "/" + name + ".png", pw, ph, o.data());
}
}  // namespace

int main(int argc, char** argv) {
    const std::string plugin = argc > 1 ? argv[1] : ".", pics = argc > 2 ? argv[2] : "";
    fake::cfg.scale = argc > 3 ? (float)std::atof(argv[3]) : 1.0f;
    const std::string mode = argc > 4 ? argv[4] : "panel";
    if (mode == "old") { fake::cfg.sdk = 430; fake::cfg.build = 124300; fake::cfg.panel_graphics = false; }
    if (mode == "nofont") fake::cfg.plugin_path = "/nowhere/win_x64/x.xpl"; else fake::cfg.plugin_path = plugin + "/win_x64/x.xpl";
    fake::begin();
    char a[256], b[256], c[256];
    check(XPluginStart(a, b, c) == 1, "plugin starts");
    XPluginEnable();
    for (int i = 0; i < 4; ++i) fake::frame();
    check(fake::windows_visible() == 1, "the window opens by itself");
    // 560 x 470 in the middle of the 1920 x 1080 screen, seen from the top left
    const int X = 680, Y = 305;
    shot();
    check(near_px(at(X + 300, Y + 6), 0x17, 0x17, 0x17), "window background is #171717");
    check(!near_px(at(X + 1, Y + 1), 0x17, 0x17, 0x17, 8), "the corner is round");
    check(near_px(at(X + 24 + 3.4, Y + 22 + 3.4), 0xF5, 0xB1, 0x4C, 6), "the icon's amber dot is there");
    check(near_px(at(X + 30, Y + 150), 0x28, 0x28, 0x28) || near_px(at(X + 30, Y + 250), 0x28, 0x28, 0x28), "the card is #282828");
    const std::string tag = mode + "-" + std::to_string((int)std::lround(fake::cfg.scale * 100));
    save(pics, "uitest-" + tag, X - 20, Y - 20, 600, 510);

    auto click = [&](int x, int y) { fake::mouse(x, 1080 - y); for (int i = 0; i < 2; ++i) fake::frame(); fake::button(true); fake::frame(); fake::frame(); fake::button(false); fake::frame(); fake::frame(); };
    const Px on = (click(X + 42, Y + 322), shot(), at(X + 24 + 6, Y + 322));
    click(X + 42, Y + 322); shot();
    const Px off = at(X + 24 + 6, Y + 322);
    check(near_px(on, 0x36, 0x36, 0x36, 6) && near_px(off, 0xF5, 0xB1, 0x4C, 6), "clicks switch the switch off and on again");
    // Drag the top strip: the window follows, and stays the same picture.
    fake::mouse(X + 300, 1080 - (Y + 30)); fake::frame(); fake::frame(); fake::button(true); fake::frame(); fake::frame();
    for (int i = 1; i <= 10; ++i) { fake::mouse(X + 300 + 10 * i, 1080 - (Y + 30) - 5 * i); fake::frame(); }
    fake::button(false); fake::frame(); fake::frame();
    shot();
    check(near_px(at(X + 100 + 24 + 3.4, Y + 50 + 22 + 3.4), 0xF5, 0xB1, 0x4C, 6), "dragging the top moves the window by the same distance");
    // Cost of one frame of it, and nothing at all when closed.
    if (mode == "panel") std::printf("%d draw calls, %d vertices\n", fake::draw_calls, fake::vertices);
    fake::mouse(X + 100 + 560 - 32, 1080 - (Y + 50 + 32)); fake::frame(); fake::frame(); fake::button(true); fake::frame(); fake::frame(); fake::button(false); fake::frame(); fake::frame();
    check(fake::windows_visible() == 0, "the X closes the window");
    fake::frame();
    check(fake::draw_calls == 0, "nothing is drawn while closed");
    check(fake::menu("Test window"), "menu item is there"); fake::frame();
    check(fake::windows_visible() == 1, "the menu opens it again");
    XPluginDisable();
    XPluginStop();
    check(fake::live_textures() == 0, "no texture is left behind");
    check(fake::errors == 0, "no X-Plane call is misused");
    std::printf("%s: %s\n", tag.c_str(), fails ? "FAILED" : "passed");
    return fails ? 1 : 0;
}
