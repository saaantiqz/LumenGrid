// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// A stand-in for X-Plane, for tests outside the sim: the X-Plane calls LumenGrid's windows use, a mouse, a frame loop and
// a picture of the screen. Panel Graphics is drawn in software (and checked for misuse); on Windows, OpenGL is real.
#include <cstdint>
#include <string>
#include <vector>

namespace fake {
struct Config {
    int w = 1920, h = 1080;       // screen, in X-Plane units
    float scale = 1.0f;           // X-Plane's UI size
    int sdk = 440, build = 124419;
    bool panel_graphics = true;
    bool gl_flipped = true;       // OpenGL pictures upside down with face culling on, as a Vulkan bridge may do it
    int flat = -1;                // background: one colour (0xRRGGBB) instead of a night sky
    std::string plugin_path;      // what XPLMGetPluginInfo reports
    std::string system_path;
};
extern Config cfg;
extern int errors;                  // misuse of the X-Plane calls
extern int draw_calls, vertices;    // of the last frame
bool begin();                       // screen (and OpenGL) ready
void mouse(int x, int y);           // move, X-Plane units
void button(bool down);
void wheel(int clicks);
void frame();                       // one frame of the sim
bool menu(const char* item);        // choose a plugin menu item
std::vector<uint8_t> shot(int& w, int& h);  // the screen, RGBA, top row first
int windows_visible();
int live_textures();
}  // namespace fake
