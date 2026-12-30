// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// A stand-in for X-Plane, for tests outside the sim: the X-Plane calls LumenGrid's windows use, a mouse, a frame loop and
// a picture of the screen. Panel Graphics is drawn in software (and checked for misuse); on Windows, OpenGL is real.
#include <array>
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
    std::vector<std::array<int, 4>> monitors;  // full-screen ones: left, top, right, bottom
    bool paint = true;            // false: check and count everything, but make no picture (much faster)
    bool echo = true;             // log lines to the console
    double lat0 = 0, lon0 = 0;    // origin of the local coordinates on a round earth; 0, 0: a flat world around 52 N 4 E
    int load_frames = 0;          // frames until an object asked for is loaded (0: at once), then 8 a frame
    int loads_a_frame = 8;        // at most this many of them finish in one frame
    double create_blocks_ms = 0;  // while X-Plane loads scenery, making the first instance of a frame holds it this long
    double create_us = 0;         // making an instance takes this long (in X-Plane 96-187 us on average, in real flights' logs)
    bool read_objects = false;    // read the lights of every object that is loaded, for each_light()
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
// For running the whole plugin
bool command(const char* name);                       // press a bound command
void set(const char* dataref, double v);
extern int sim_keys, sim_clicks;                      // keys and clicks that reached the sim itself
void key(char c, int vkey, int flags = 0);            // to the window with the keyboard, else to the sim
void focus_sim();                                     // the user clicked the sim: the keyboard goes back to it
bool keyboard_taken();
extern bool refuse_windows, never_draw;               // X-Plane that makes no plugin windows, or never draws them
struct Geo { int l, t, r, b; bool vr, popped; };
bool drawing_window(Geo& g);                          // inside a draw callback: which window
std::string menu_names();
extern int widgets_made, instances;
struct Placed { double x, y, z; float value[8]; const void* obj; };  // where an instance was last put, its dataref values, its object
const Placed& placed(const void* instance);
extern size_t placements;
extern void (*load_asked)(const void* obj, void* ref);  // an object is asked for (plugin's own ref)
// What X-Plane would draw (cfg.read_objects): the lights of every instance, from the object files themselves.
struct ObjLight { float x, y, z, cd; uint8_t r, g, b; };
struct DrawnInstance { double x, y, z; const std::vector<ObjLight>* lights; size_t shown, hidden, blocks; };
struct LightCall { const void* inst; double x, y, z; float cd; uint8_t r, g, b; const char* hidden_by; };  // place in local coordinates; the dataref that hides it, or null
float* values(void* instance, size_t& id);  // of its datarefs; id: no two instances ever have the same
void each_light(void (*f)(const LightCall&, void*), void* ref, std::vector<DrawnInstance>* list = nullptr);
struct ObjCalls { size_t load, unload, create, destroy; };  // since the start
extern ObjCalls calls;
extern double read_ms;                                 // time the stand-in itself took to read object files
size_t objects_loaded(size_t* lights = nullptr);       // held now, and the lights in them
extern std::string widget_texts;
extern std::string log_text;
extern std::string off_main;  // an X-Plane call made on another thread than the one that called begin(): its name (X-Plane is not made for that)
}  // namespace fake
