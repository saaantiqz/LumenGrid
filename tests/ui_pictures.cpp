// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Draws the settings window in the stand-in for X-Plane and saves pictures of it.
// ui_pictures <fonts folder> <picture folder> <UI size> <page 0-6> [mouse x y (window units)]
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "common/png_write.h"
#include "fake_xp/fake_xplm.h"
#include "ui/settings_view.h"
#include "ui/xp_window.h"

namespace {
ui::Model m;
ui::View v;
void build(ui::Window& w, void*) {
    static ui::Fonts& f = const_cast<ui::Fonts&>(w.fonts());
    ui::Ui u{&f, w.scale(), w.size(), nullptr};
    ui::draw_settings(u, v, m);
}
void say(const char* s) { std::printf("%s\n", s); }
}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    fake::cfg.scale = (float)std::atof(argv[3]);
    fake::cfg.w = ui::kWindowW + 80;
    fake::cfg.h = ui::kWindowH + 80;
    fake::cfg.flat = 0x404040;
    fake::begin();
    const int page = std::atoi(argv[4]);
    v.page = (ui::Page)page;
    for (const char* n : {"Default (auto by region)", "Sharp small dots", "Dark between towns everywhere", "Performance", "Low-end PC", "Bright busy city", "VR (softer, lighter on the PC)",
                          "Classic orange sodium everywhere", "Modern white LED everywhere"}) m.presets.push_back({n, false});
    for (const char* n : {"M\xC3\xBCnchen approach", "Night cruise", "S\xC3\xA3o Paulo", "VR evening"}) m.presets.push_back({n, true});
    m.active = 0;
    m.areas = 25;
    m.areas_done = page == 0 ? 14 : 25;
    m.lights = page == 0 ? "1.2 million" : "2.1 million";
    m.draw_km = 180; m.load_km = 210;
    m.guard_fps = page == 0 ? 27 : 0;
    m.news_title = "Version 1.3";
    m.news_line = "New window, brighter horizon.";
    m.news_button = "What\xE2\x80\x99s new?";
    m.applying = page == 1 ? ui::Model::kApplied : ui::Model::kIdle;
    m.modified = page == 1;
    ui::Window w;
    if (!w.create(40, 40 + ui::kWindowH, ui::kWindowW, ui::kWindowH, argv[1], "", ui::Method::kAuto, build, nullptr, say)) return 1;
    w.show(true);
    if (argc > 6) fake::mouse(40 + std::atoi(argv[5]), 40 + ui::kWindowH - std::atoi(argv[6]));
    for (int i = 0; i < 6; ++i) fake::frame();
    int W, H;
    auto px = fake::shot(W, H);
    const std::string out = std::string(argv[2]) + "/settings-" + argv[4] + "-" + std::to_string((int)std::lround(fake::cfg.scale * 100)) + (argc > 6 ? "-mouse" : "") + ".png";
    lg::write_png_rgba(out, W, H, px.data());
    std::printf("%s, %d draw calls, %d vertices, content %.0f us, misuse %d\n", out.c_str(), fake::draw_calls, fake::vertices, w.build_us(), fake::errors);
    w.destroy();
    return fake::errors ? 1 : 0;
}
