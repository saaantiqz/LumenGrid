// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// LumenGrid streaming test: street lamps on the real roads X-Plane draws, everywhere around the camera
// out to the horizon, like an open-world game streams a city:
//   - 1x1 degree tiles within the horizon radius are read nearest first on low-priority worker threads
//     (scenery_packs.ini + library.txt + DSF road networks + .net lamp rules -> lamps; ground height from
//     terrain probes near the aircraft, from the base-mesh DSF's terrain vertices further out);
//   - each tile is a quadtree of pieces, like a game's LOD tree: ~430 m pieces near the aircraft, bigger ones further
//     out. The nearest start at X-Plane's own lamp LOD distance (X-Plane's lamps, with their road light, cover the
//     closest ring). From 4 km out, which lamps a piece draws depends on where the camera is (far_look.h): whole
//     streets, thinned evenly, always the same lamps whatever the size of the piece they are in;
//   - band objects are written and loaded on demand, nearest first; a level switches only when every
//     piece it switches to is loaded, so nothing goes dark while streaming;
//   - X-Plane itself skips whatever is off screen, so turning the camera never pops anything;
//   - tiles well past the horizon are unloaded and their files deleted.
// Built and optimized by Claude. Our own code, except what is in third_party (see its README.md).

#include <XPLMCamera.h>
#include <XPLMDataAccess.h>
#include <XPLMDisplay.h>
#include <XPLMGraphics.h>
#include <XPLMInstance.h>
#include <XPLMMenus.h>
#include <XPLMPlanes.h>
#include <XPLMPlugin.h>
#include <XPLMProcessing.h>
#include <XPLMScenery.h>
#include <XPLMUtilities.h>
#include <XPStandardWidgets.h>
#include <XPWidgets.h>

#include "common/geo.h"
#include "common/log.h"
#include "common/platform.h"
#include "common/xp_orient.h"
#include "lamps/placer.h"
#include "scenery/airports.h"
#include "scenery/scenery.h"
#include "spike/far_look.h"
#include "spike/lamp_obj.h"
#include "spike/stream_logic.h"
#include "spike/tile_cache.h"
#include "ui/settings_view.h"
#include "ui/small_views.h"
#include "ui/xp_window.h"


#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace lg;
using geo::Vec3;
using spike::Settings;
using spike::Radii;
using spike::radii_for;
using spike::ground_dist;
using spike::tile_near_from;
using spike::settings_to_text;
using spike::settings_from_text;
using namespace spike;  // distance constants (stream_logic.h)

namespace {

// ---- configuration ------------------------------------------------------------------------------
constexpr const char* kVersion = "2.1";
// What a piece shows by its distance: near (every lamp; X-Plane draws its own cars, buildings and lamps up close),
// middle (every lamp, cars and buildings too), far (spike::far_lights: the lamps wanted from anywhere the camera may soon be),
// and lean: the far lamps again, only what the camera needs now. The far one is loaded as a reserve (LeanFile).
constexpr int kNumBands = 4, kFarBand = 2, kLeanBand = 3;
constexpr bool is_far(int band) { return band >= kFarBand; }
struct BandSpec { float near_m, far_m; };
const BandSpec kBands[kFarBand + 1] = {{0, 2500}, {2500, 4000}, {4000, 600000}};
// Adaptive split tree (like a game's terrain quadtree): each tile is the root; a node splits into its four
// quarters whenever the camera is nearer than kSplitK times the node's size, down to kTreeDepth (~430 m).
// So every piece has the size its distance needs: ~400 m pieces under the aircraft, ~5 km at 20 km,
// ~75 km near the horizon. A node's band is chosen from its nearest point; with this rule its far side is
// at most ~1.35x further, so it is never drawn with much more detail than can be seen.
constexpr int kTreeDepth = 8;      // 1 degree / 2^8: ~430 m leaves
constexpr int kNumLevels = kTreeDepth + 1;
constexpr double kSplitK = 4.0;
// A piece is shown from about kSplitK times its size (the smallest: from anywhere, or in a far tile from where it is read
// again with every level). Pieces of the finest level, of level 3 and the whole tile keep the lamps that can still be
// wanted from there at the finest quality (spike::KeepRule); those in between read them from the finer ones.
constexpr double kFarTileFromM = 50000.0;
inline double shown_from(int depth, int max_depth, double size_m) {
    if (depth == kTreeDepth) return 0.0;
    return std::max(0.9 * kSplitK * size_m, max_depth < kTreeDepth ? kFarTileFromM : 0.0);
}
constexpr int kKeepDepth = 3;
inline bool keeps_lamps(int depth, int max_depth) { return depth == max_depth || depth == kKeepDepth || depth == 0; }
// X-Plane draws its own street-lamp objects (with their road light pools and glow) out to ATTR_LOD 750 m,
// stretched by its LOD settings. Our near objects start at the same ATTR_LOD distance, so X-Plane applies the
// same stretch to both: its lamps up close, ours from where they fade.
constexpr float kXpLampLodM = 750.0f;
constexpr double kHyst = 0.06;
constexpr double kProbeM = 60000.0;                // tiles this close are measured with terrain probes
constexpr int kElevN = 256;                        // DSF terrain grid per tile (~400 m)
constexpr int kMaxInFlight = 6, kMaxInFlightSeen = 24;  // files X-Plane loads at once; the second for lights on screen or waited for
// Dusk switch-on: photocells turn lamps on one by one around sunset. Published value = share of switch-on
// groups that are on (0, 1/4, ..., 1); objects hide group k while it is <= (k + 0.5) / 4.
constexpr const char* kDuskDataref = "lumengrid/dusk";
constexpr const char* kNightDataref = "lumengrid/night";      // 1 during late-night hours (switch-off, dimming)
constexpr const char* kFlickerDataref = "lumengrid/flicker";  // 0..1 sawtooth driving failing lamps
constexpr const char* kGlowDataref[4] = {"lumengrid/glow0", "lumengrid/glow1", "lumengrid/glow2", "lumengrid/glow3"};  // spike::LightFx::glow_dataref
constexpr const char* kOffDataref = "lumengrid/off";  // spike::LightFx::off_dataref
constexpr int kFxN = 8;  // values every instance gets: dusk, night, flicker, glow at its four corners, the part of its lamps that is off
constexpr double kNightStartH = 0.5, kNightEndH = 5.0;              // local time
constexpr double kFlickerCycleS = 40.0;
std::atomic<float> g_cd_scale{1.0f};  // light size option, read by the workers when writing light files
std::atomic<float> g_color{0.0f};     // lamp colour option (-1 orange .. 1 white), read by the workers too
std::atomic<float> g_far_power{0.5f};     // FarView::power (0.25 + settings merge_boost), read by the workers
std::atomic<int> g_write_night{0};    // late-night state the workers write (-1: both, switched by animation)
constexpr double kDuskStartDeg = 1.5, kDuskFullDeg = -3.0;  // sun elevation: first lamps on, all on

// ---- small helpers ------------------------------------------------------------------------------
double qpc_us() { return plat::now_us(); }
inline uint64_t key2(int i, int j) { return ((uint64_t)(uint32_t)(i + (1 << 20)) << 32) | (uint32_t)(j + (1 << 20)); }

// ---- tiles and cells ----------------------------------------------------------------------------
using Lights = std::vector<spike::LodLight>;

// One piece of a tile: what a worker knows of it. A big area has 100,000 of them and more, and most are never close enough to
// be of use, so each is small, and the rest (Cell) is only made for a piece when it is first looked at (piece()).
struct Node {
    std::shared_ptr<const spike::PieceSrc> src;  // its lamps and where its own frame stands; never null
    const std::string* dir = nullptr;            // the tile's folder, of its Tree
    float radius = 0, size_m = 0;
    float top = 0;              // height of the highest lamp in its square, metres above sea level
    int cell = -1;              // in g_cells, once it was looked at
    int32_t first_kid = 0;      // its quarters lie next to each other, this many places after it
    // Nothing below it can change until the camera has gone on to `due` (g_odo), until `due_s` seconds, and but for the turns
    // in `turns` (reserve_turn): walks go past it. due 0: look at it. See Rest.
    float due = 0, due_s = 0;
    uint32_t seen = 0;          // the walk that last looked at it (g_walk_no)
    uint16_t turns = 0;
    uint8_t ix = 0, iy = 0;     // its square: 1 / 2^level degree
    uint8_t level : 4, n_kids : 4;
    bool sub = false, kids_live = false;  // shown as its quarters; one of them may still show something
    bool kids_in = false;       // walks look at its quarters too
    Node() : level(0), n_kids(0) {}
    struct Kids { Node* b; int n; Node* begin() const { return b; } Node* end() const { return b + n; } int size() const { return n; } bool empty() const { return !n; } };
    Kids kids() const { return {const_cast<Node*>(this) + first_kid, n_kids}; }
};
static_assert(kTreeDepth <= 8, "Node::ix, level");
// What the distances of a piece are measured from (cell_near).
struct Eye {
    double cx = 0, cy = 0, cz = 0;  // where lamps are chosen from (local)
    double ax = 0, ay = 0, az = 0;  // the aircraft, or the middle of the round (g_craft_x)
    bool fixed = false, passing = false;  // fixed_lights(), passing_by()
};
struct Walked { Eye eye; double t = 0; uint32_t mode = 0; };  // a tile's last walk: from where, when, and g_mode then
struct Tree {
    std::string dir;
    Walked last;
    std::vector<Node> nodes;    // [0]: the whole tile. Never grows once built: pieces find their quarters by place
    size_t lamp_bytes = 0;
};

// Everything a tile needs while it is being built; handed between worker and main thread, one at a time.
struct TileWork {
    int lat = 0, lon = 0;
    std::vector<lamps::RoadLamp> lamps;
    scen::ElevGrid elev;
    std::vector<std::string> report;
    lamps::PlaceStats st;
    double read_ms = 0, build_ms = 0;
    bool probe = false;
    lamps::PlaceOptions opt;  // which lights to place (menu), fixed when the tile is read
    std::vector<lamps::OffZone> zones;  // user's "off near these airports" circles touching this tile
    int max_depth = kTreeDepth;  // far tiles keep only the coarse levels (a far view never needs street detail)
    // Disk cache: the key it was read under, the files it was read from; or lamps and heights taken from the cache.
    std::string cache_key;
    std::vector<std::string> deps;
    bool from_cache = false;
    std::shared_ptr<const spike::HillTile> hills;
    std::vector<float> cground;    // ground under each lamp, if known when it is read
    bool exact = false;            // from the mesh's triangles
    struct Check { double lat, lon; float ground; };
    std::vector<Check> checks;     // a few lamps to compare with X-Plane's own ground (check_ground)
    double lat0 = 0, lon0 = 0, dlat = 0, dlon = 0;  // probe lattice
    std::vector<std::pair<int, int>> keys;
    std::unordered_map<uint64_t, uint32_t> index;
    std::vector<float> lat_h;
    size_t probed = 0, probe_miss = 0;
    std::shared_ptr<Tree> tree;
};

// What a far light file was written for (spike/far_look.h), and how its lights are shown now.
struct FarFile {
    uint8_t states = 0;                    // spike::glow_states
    float near_t[4] = {}, far_t[4] = {};   // spike::glow_near and glow_far at the piece's corners, as written into it
    // Lamps are off where they are seen flat (spike::flat_share). Far files hold them as from above, and it goes by the corners
    // (LightFx::thin); lean files hold them as flat as they were seen then, with some to spare, and it is one part of all (off_dataref).
    // Lean files for a very flat view are like the far ones. Finer steps for those (1), and still finer ones for far files with two
    // strengths (2): LightFx::fine.
    bool thin = false, spare = false;
    uint8_t fine = 0;
    float flat[4] = {1, 1, 1, 1};          // with `spare`: the light its lamps have at the corners
    bool has_reach = false;                // it holds a reach light (see tick_reach),
    float reach[3] = {};                   // and where (earth frame)
};
struct FarShown : FarFile {
    float share[4] = {};                   // share of its lamps in their far strength at the corners, in quarters; below 0: that many are off
    float part = 1;                        // with `spare`: the part of its lamps that is on, in eighths
    Vec3 lit;                              // where the camera was (earth frame) when the shares were worked out
    double lit_mid = 0;                    // spike::ground_light_mid then
    float off = 1;                         // how many times too bright or dim the piece still was, at its worst corner
    bool fresh = true;                     // its instance has not been shown yet: all at once
    uint32_t eased = 0;                    // the frame of the last step (glow_shares)
};
// A piece's lean file (docs/07-optimization.md): lamps that share a spot on the screen are one light, and each has only the
// strength it needs. Good for cameras near the line between two places; for others the piece shows its far file.
struct LeanFile {
    int places = 0;         // other camera places it has lamps for: none in the cockpit
    bool ring = false;      // for all places around the aircraft (Ring)
    Vec3 from, to;         // earth frame
    float beside = 0, above = 0;  // metres the camera may be off that line, to the side and in height
    float spot = 0;        // spike::SpotView::spot
    float night = 0;       // g_fx[1] it was written for
    float lit[4] = {};     // light at the piece's corners (light_at), if its lamps have one strength
    float flat = 0;        // spike::FarView::flat, seen from `from`
    uint32_t both = 0;     // lamps in two strengths
    FarFile glow;
    // Lamps the ground hides are left out (HillCut): then it is only for places near cut_at.
    bool cut = false;
    Vec3 cut_at{};
    float cut_above = 0;
    uint32_t cut_ver = 0, cut_hills = 0;  // the look at the ground its writer had, 0: none
};
struct Lean {
    LeanFile file, now;    // the newest one; the one that is loaded
    FarShown shown;
    bool ok = false;       // the loaded one does for the camera as it is
    bool late = false;     // but not for much longer: time for the next
    float off = 0;         // how far the camera is from the places it is for (1: at their edge)
    float wrong = 1;       // so many times too much or too little light
    uint32_t ver = 0;      // g_lean_ver when this was found
    uint32_t cut_new = 0;  // the look at the ground that found hidden lamps in it (CutWork::ver)
};
enum : uint8_t { kInSight, kMaybe, kBehind, kBack };  // Cell::hill: kMaybe: behind the ground, not for long yet; kBack: just came into sight
// Every frame goes through thousands of these, and memory is what that waits for: what a walk needs of a piece that stays as it
// is lies together in the first three cache lines.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // (padded at its end: that is what it is for)
#endif
struct alignas(64) Cell {
    double lx = 0, ly = 0, lz = 0, radius = 0, size_m = 0;
    double near_m = 1e12;
    double edge_m = 1e12;    // the distance compared with how far lights are drawn: with an outside view that from the aircraft
    double tree_m = 1e12;    // the distance that decides how big the pieces are here (tree_near)
    // ---- 64
    double jitter = 1;       // want_band
    double stamp = 0;        // when it was last within reach (unloading)
    double sky_t = 0;        // when the walk last asked what is between it and the camera
    int want = -1, cur = -1, tgt = -1;
    int prep = -1;           // past the drawn distance: the band made ready for when it comes in
    uint8_t fstate[kNumBands] = {};  // 0 none, 1 queued, 2 written, 3 failed
    bool loading[kNumBands] = {};
    bool stale[kNumBands] = {};      // loaded object is from an older generation: shown until the new one is in
    bool pos_ok = false, pose_ok = false;
    uint8_t hill = kInSight; // what is between it and the camera (behind_hill)
    bool sky = false;        // in g_sky_cells
    uint8_t fade_step = 255; // fade-in step (0..kFadeSteps), 255: not fading
    bool split_cam = false;  // its pieces are shown because the camera is close, not the aircraft
    bool alive = false;
    bool must_show = false;  // its instance was taken down for a brightness swap: shown again at once
    bool in = false;         // walks of its tile look at it, or go past it because nothing there can change (Node::due)
    uint8_t marks = 0;       // what its last walk did: kStamped (stamp), kAsked (sky_t), kNear (split_t)
    // ---- 128
    XPLMObjectRef obj[kNumBands] = {};
    std::unique_ptr<Lean> lean;      // once it had a lean file
    double split_t = 0;      // when it was last near enough to be shown as its four quarters (walk)
    double walk_t = 0;       // when a walk last looked at it
    const Walked* tw = nullptr;  // its tile's last walk
    Node* node = nullptr;
    int up = -1;             // the piece it is a quarter of
    double hill_t = 0;       // since when it is kMaybe
    XPLMInstanceRef inst = nullptr;
    // ---- 192
    FarShown far_now;        // its loaded far lights
    uint32_t gen = 0;
    int level = 0;  // tree depth
    double lat = 0, lon = 0, h = 0;
    Vec3 at, e, n, u;        // the same place in the earth frame, and its own axes: east, north, up. Worked out once (piece)
    float box[4] = {};       // cell_box
    std::string path;  // without "_<band>.obj"
    std::shared_ptr<const spike::PieceSrc> src;
    uint32_t lights[kNumBands] = {};
    bool flick[kNumBands] = {};
    float far_spot = 0;      // SpotView::spot of the far file
    XPLMDrawInfoDouble_t pose{};
    uint32_t ver_all = 0, ver_flick = 0;  // which dusk/night and flicker values its instance has been given
    uint16_t wg[kNumBands] = {};          // light-file generation of each band's file (brightness changes)
    double fade_t0 = 0;
    bool dissolving = false; // coming in while the one it replaces goes (g_dissolves)
    uint8_t ghosts = 0;      // instances on their way out that still use its objects
    bool dying = false;      // its tile was replaced or unloaded: freed a slice per frame, never shown again
    bool hidden = false;     // instance made hidden: its tile is waiting to take over from the one it replaces
    int32_t live_pos = -1;   // index in g_live while it has an instance
    uint32_t held_n = 0;     // lights its instance holds
    float seen[3] = {};      // the camera (piece frame, metres) when its far band was last written
    uint32_t been = 0;       // which of g_been its far band was written with
    uint32_t change_been = ~0u, change_of = 0;  // change_since: the newest of g_been and the file it was last worked out for,
    float change_more = 0, change_less = 0;     // and what it was
    spike::FarView::At flown{};  // and how much further on along the flight: `seen` is there already (flown_on)
    uint32_t hole = 0, soon = 0;  // frame in which it last had nothing to show although it should; or its parent waited for it
    uint32_t checked = 0;    // g_view_ver when it was last looked at (tick_views)
    uint32_t wait_from = 0, wait_last = 0;  // first and last frame it waited to be up to date before it takes over (up_to_date)
    FarFile far_file;        // the newest file of them
    float dusk_sent = 0;     // the dusk value its instance was last given
    uint32_t both = 0, both_n = 0;  // lamps held in two strengths: in its far file, in its instance
    float top = 0;           // Node::top
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif
spike::BlockList<Cell> g_cells;
enum : uint8_t { kStamped = 1, kAsked = 2, kNear = 4 };  // Cell::marks
double g_walk_t = 0;  // the time of this frame's walk through them (select_lamps)
// Files stay loaded this long after they were last of use; close by, all of a piece's: an outside view that goes up and
// down wants the same ones again seconds later, and loading them over and over left no room for anything else.
constexpr double kKeepS = 15.0, kKeepNearM = 15000.0;
std::vector<int> g_free_cells;
// Cells with an instance, so per-frame work and counts never scan every cell (1.2: up to 3 million cells,
// and the 10 s status line scanned them all twice).
std::vector<int> g_live;
// For each of these: where the camera was when its glow was worked out, and how far it may go before that is due again
// (tick_follow). Kept apart from the pieces, so looking at thousands of them every frame costs next to nothing.
struct GlowDue { Vec3 at; double off = 0; };  // off 0: look at the piece itself
std::vector<GlowDue> g_glow_due;
// The same for the other looks through the shown pieces: what each needs to know to go past, side by side.
double g_went = 0;                     // metres the camera went (tick_camera)
std::vector<double> g_glow_from;       // g_glow_due need not be looked at before g_went is this
std::vector<uint32_t> g_live_checked;  // Cell::checked, or kNotFar
std::vector<uint32_t> g_live_lean;     // g_lean_look when tick_leans found that it needs nothing
constexpr uint32_t kNotFar = ~0u;
std::vector<double> g_spare;           // for each of g_cells: from when on it may have files loaded that it does not need (0: look now)
constexpr double kNever = 1e300;
// Something about the piece is not as its last walk left it: the next one looks at it again. (What is above a piece that is to be
// looked at is too, see rest_of.)
void wake(Cell& c) {
    if (c.live_pos >= 0) g_live_lean[c.live_pos] = 0;
    for (Cell* p = &c; p->node && p->node->due > 0; p = &g_cells[p->up]) {
        p->node->due = 0;
        if (p->up < 0) break;
    }
}
size_t g_held = 0;       // lights held by all instances
size_t g_both = 0;       // of these, lamps held in two strengths (one of them hidden)
size_t g_src_bytes = 0;  // lamp data of all cells
size_t g_fx_clean = 0;   // live cells checked in a row with nothing to update (pace_fx stops at g_live.size())
// ---- X-Plane object calls, timed ----------------------------------------------------------------
// X-Plane can hold an instance or object call for a long time while it loads its own scenery (1.2 flight
// logs: frames of 0.4-1.7 s right after a tile came in, when a whole tile's lights changed in one frame).
// Every call is timed. Once one blocks, or a frame's calls add up, this frame makes no more switches; and the
// number of switches a frame may make follows what the calls have cost lately.
constexpr int kSwitchesPerFrame = 48;
constexpr double kXpBlockUs = 2000.0;  // a single call this slow: X-Plane is busy
constexpr double kXpFrameUs = 2500.0;  // all object calls of one frame,
constexpr double kXpSeenUs = 4000.0;   // and while pieces on screen are waiting (a fast swing of an outside view)
int g_switch_budget = 0;
int g_switch_denied = 0;    // switches put off this frame (budget): the picture is not settled yet
int g_seen_denied = 0, g_seen_first = 0;  // of those, pieces the camera sees or that show nothing: this frame and the last
double g_xp_frame_us = 0;   // this frame's object calls
double g_xp_limit_us = kXpFrameUs;  // and how long they may take
double g_xp_make_us = 130;  // what making an instance costs lately; after one that blocked, at once more. (The other calls cost next to
                            // nothing: with all of them in it, hundreds of moves hid what a new instance costs, and 48 a frame took 7 ms)
bool g_xp_busy = false;     // this frame: no more switches
// While X-Plane loads scenery, making one instance held it for 0.1 to 3.5 s (2.0 test flights, five times in one of them).
// It says when it loads, so nothing is changed then but what somebody would miss: pieces that show nothing, and those whose
// lean file is of no use for where the camera is now. After a call that blocked, not even that for a while. Loading that
// goes on and on (streamed ground pictures) must not hold the lights up for ever: after kHoldS they go on, a few a frame.
constexpr double kHoldS = 20.0, kHoldEndS = 2.0;  // kHoldEndS without loading: the next one counts as a new one
constexpr double kStallUs = 20000.0;              // a call this slow is a freeze one sees
constexpr double kStallPauseS = 2.0;              // no changes for this long after one; twice that after the next, up to 8 times
constexpr double kStallOverS = 10.0;              // no other one for this long after the pause: short pauses again
constexpr int kHeldChanges = 8;                   // a frame, while it loads
struct Hold {
    bool loading = false, on = false;             // X-Plane loads scenery; we hold changes back
    double from = -1, last = -1e18;               // when this loading began, when X-Plane last said so
    double quiet_until = 0, pause_s = kStallPauseS;
    int left = 0;                                 // changes left this frame while holding
    uint32_t stalls = 0, stalls_loading = 0;      // since the start (log)
    double on_s = 0, loading_s = 0;
} g_hold;
XPLMDataRef dr_scen_load = nullptr;
void hold_tick(double now, double dt) {
    g_hold.loading = dr_scen_load && XPLMGetDatai(dr_scen_load) != 0;
    if (g_hold.loading) {
        if (now - g_hold.last > kHoldEndS * 1e6) g_hold.from = now;
        g_hold.last = now;
    } else if (now - g_hold.last > kHoldEndS * 1e6 && now > g_hold.quiet_until + kStallOverS * 1e6) g_hold.pause_s = kStallPauseS;
    g_hold.on = g_hold.loading && now - g_hold.from < kHoldS * 1e6;
    g_hold.left = now < g_hold.quiet_until ? 0 : kHeldChanges;
    if (g_hold.on) g_hold.on_s += dt;
    if (g_hold.loading) g_hold.loading_s += dt;
}
struct XpStat { uint32_t n = 0, slow = 0; double us = 0, max = 0; };
XpStat g_xps[4], g_xpf[4];  // create, destroy, position, unload: since the last status line / this frame
const char* const kXpNames[4] = {"create", "destroy", "position", "unload"};
void xp_note(int k, double t0) {
    const double us = qpc_us() - t0;
    for (XpStat* s : {&g_xps[k], &g_xpf[k]}) { ++s->n; s->us += us; s->max = std::max(s->max, us); if (us > kXpBlockUs) ++s->slow; }
    g_xp_frame_us += us;
    if (k == 0) g_xp_make_us += (std::min(us, 5000.0) - g_xp_make_us) * (us > kXpBlockUs ? 0.5 : 0.05);
    if (us > kXpBlockUs || g_xp_frame_us > g_xp_limit_us) g_xp_busy = true;
    if (us > kStallUs) {
        ++g_hold.stalls;
        if (g_hold.loading) ++g_hold.stalls_loading;
        const double now = qpc_us();
        if (now > g_hold.quiet_until) {  // (several in one frame are one event)
            g_hold.quiet_until = now + g_hold.pause_s * 1e6;
            g_hold.pause_s = std::min(2 * g_hold.pause_s, 8 * kStallPauseS);
        }
        g_hold.left = 0;
    }
    if (g_xp_busy) g_switch_budget = 0;
}
XPLMInstanceRef xp_create(XPLMObjectRef o, const char** drefs) { const double t = qpc_us(); XPLMInstanceRef i = XPLMCreateInstance(o, drefs); xp_note(0, t); return i; }
void xp_destroy(XPLMInstanceRef i) { const double t = qpc_us(); XPLMDestroyInstance(i); xp_note(1, t); }
void xp_pos(XPLMInstanceRef i, const XPLMDrawInfoDouble_t* p, const float* fx) { const double t = qpc_us(); XPLMInstanceSetPositionDouble(i, p, fx); xp_note(2, t); }
void xp_unload(XPLMObjectRef o) { const double t = qpc_us(); XPLMUnloadObject(o); xp_note(3, t); }
// Switches this frame may make: what g_xp_limit_us buys at the recent cost, 1..48.
int xp_switch_allowance() {
    if (g_xp_busy || g_hold.on || qpc_us() < g_hold.quiet_until) return 0;
    if (g_hold.loading) return kHeldChanges;
    return std::clamp((int)(g_xp_limit_us / (10 + g_xp_make_us)), 1, kSwitchesPerFrame);
}
void xp_frame_start() {
    g_xp_frame_us = 0;
    g_xp_limit_us = g_seen_denied > 0 ? kXpSeenUs : kXpFrameUs;
    g_xp_busy = false;
    for (XpStat& s : g_xpf) s = XpStat{};
}

void inst_made(int ci) {
    Cell& c = g_cells[ci];
    c.far_now.fresh = true;
    if (c.lean) c.lean->shown.fresh = true;
    c.live_pos = (int32_t)g_live.size();
    g_live.push_back(ci);
    g_glow_due.emplace_back();
    g_glow_from.push_back(0);
    g_live_checked.push_back(is_far(c.cur) ? c.checked : kNotFar);
    g_live_lean.push_back(0);
    g_spare[ci] = 0;
    c.held_n = c.cur >= 0 ? c.lights[c.cur] : 0;
    g_held += c.held_n;
    c.both_n = c.cur == kFarBand ? c.both : c.cur == kLeanBand ? c.lean->now.both : 0;
    g_both += c.both_n;
}
// The piece lets go of its instance; the caller destroys it, or keeps it on its way out.
XPLMInstanceRef inst_take(int ci) {
    Cell& c = g_cells[ci];
    XPLMInstanceRef inst = c.inst;
    if (!inst) return nullptr;
    c.inst = nullptr;
    c.dissolving = false;
    g_held -= c.held_n;
    c.held_n = 0;
    g_both -= c.both_n;
    c.both_n = 0;
    if (c.live_pos >= 0 && c.live_pos < (int32_t)g_live.size() && g_live[c.live_pos] == ci) {
        const int last = g_live.back();
        g_live[c.live_pos] = last;
        auto drop = [at = c.live_pos](auto& v) { v[at] = v.back(); v.pop_back(); };
        drop(g_glow_due); drop(g_glow_from); drop(g_live_checked); drop(g_live_lean);
        g_cells[last].live_pos = c.live_pos;
        g_live.pop_back();
        if (g_fx_clean < g_live.size()) g_fx_clean = 0;  // order changed mid-sweep: sweep again
    }
    c.live_pos = -1;
    g_spare[ci] = 0;  // (what it showed)
    return inst;
}
void inst_drop(int ci) {
    if (XPLMInstanceRef i = inst_take(ci)) xp_destroy(i);
}

enum TileState { T_QUEUED, T_READING, T_PROBE, T_BUILDING, T_READY, T_EMPTY };
struct Tile {
    int lat = 0, lon = 0;
    uint32_t gen = 0;
    int state = T_QUEUED;
    int depth = kTreeDepth;      // finest tree level built
    std::shared_ptr<Tile> repl;  // the same tile being read again (new options, or finer levels): shown when ready
    double repl_t0 = 0;
    bool fresh = false;          // just swapped in: its first lights replace others, so they don't fade in
    bool handing = false;        // replacement: everything it shows is loaded; its instances are being made, hidden
    bool revealing = false;      // just took over: the sweep is still showing it (not walked meanwhile)
    double near_m = 0;
    bool idle = false;           // at its last walk nothing was asked for, waited for or changed; and where the camera was then
    Vec3 walked_from;
    std::shared_ptr<TileWork> work;
    std::shared_ptr<Tree> tree;  // when T_READY
    size_t lamps = 0;
    std::string dir;
};
std::map<std::pair<int, int>, Tile> g_tiles;
struct Reveal {
    struct Item { double lon; int cell; uint32_t gen; };
    std::pair<int, int> tile{};
    std::vector<Item> items;
    size_t i = 0;
};
Reveal g_reveal;  // the one tile handover sweep in progress
uint32_t g_tile_gen = 0;

// ---- worker threads -----------------------------------------------------------------------------
enum JobType { J_READ, J_BUILD, J_WRITE, J_DELETE_DIR, J_FREE, J_SKY, J_CUT, kJobTypes };
// What the ground hides from the camera, now and where it is going (tick_sky).
constexpr double kSkySpare = 20.0, kSkySpareStay = 10.0;  // metres a piece's highest lamp must be below the line of sight to go, and to stay away
struct SkyWork {
    spike::Skyline::Tiles tiles;
    struct Eye { double lat, lon, h; } eye[2];
    int n = 1;
    double far_m = 0;
    spike::Skyline sky[2];
    struct Piece { int cell; uint32_t gen; double south, west, size; float top; uint8_t hid; };  // hid: 0 in sight, 1 just hidden, 2 with room to spare
    std::vector<Piece> pieces;
    std::vector<uint32_t> changed;  // those whose `hid` is not what it was
    uint8_t hidden(const Piece& p) const {
        for (const double spare : {kSkySpare, kSkySpareStay}) {
            bool hid = true;
            for (int k = 0; k < n && hid; ++k) hid = sky[k].hides(p.south, p.west, p.south + p.size, p.west + p.size, p.top, spare);
            if (hid) return spare == kSkySpare ? 2 : 1;
        }
        return 0;
    }
    void look() {
        for (int k = 0; k < n; ++k) sky[k].look(tiles, eye[k].lat, eye[k].lon, eye[k].h, far_m);
        for (size_t i = 0; i < pieces.size(); ++i)
            if (const uint8_t h = hidden(pieces[i]); h != pieces[i].hid) { pieces[i].hid = h; changed.push_back((uint32_t)i); }
    }
};
// A look at what the ground hides, lamp by lamp, from everywhere near the camera (tick_cut).
struct CutWork {
    spike::HillCut cut;
    Vec3 at;
    uint32_t ver = 0, hills = 0;
    spike::Skyline::Tiles tiles;
    double lat = 0, lon = 0, h = 0, far_m = 0;
    struct Piece { int cell; uint32_t gen; uint32_t shown; std::shared_ptr<const spike::PieceSrc> src; bool worth; };
    std::vector<Piece> pieces;  // those on screen: would a file without the hidden lamps have fewer?
    void look() {
        cut.look(tiles, lat, lon, h, far_m);
        tiles.clear();
        for (Piece& p : pieces) {
            size_t n = 0, hid = 0;
            auto count = [&](const spike::PieceSrc& s) {
                const auto f = cut.frame(s.lat, s.lon, s.h);
                const auto own = spike::own_lights(s);
                for (size_t i = 0; i < own.size(); i += 8, ++n) hid += cut.hides(f, own[i].x, own[i].y, own[i].z);
            };
            count(*p.src);
            for (const auto& s : p.src->parts) count(*s);
            p.worth = n && (double)hid / n * p.shown >= 10;
            p.src.reset();
        }
    }
};
struct Job {
    JobType type;
    double prio = 0;  // smaller first
    int lat = 0, lon = 0;
    uint32_t gen = 0;  // tile gen (READ/BUILD) or cell gen (WRITE)
    std::shared_ptr<TileWork> work;
    int cell = -1, band = -1;
    std::shared_ptr<const spike::PieceSrc> src;
    float lod_near = 0;
    spike::FarView view;    // WRITE, far band: where the camera is, and the quality
    float box[4] = {};      // WRITE, far band: the piece's box (cell_box)
    spike::SpotView spots;  // WRITE, lean band: where the camera may be
    float share[4] = {};    // WRITE, lean band with one strength: FarShown::share to take it from
    float now[4] = {};      // WRITE, lean band with `thin`: FarShown::share as it is now
    bool even = false;      // WRITE: `now` is known
    bool late = false, keep_both = false;  // WRITE, lean band: late at night; lamps in both strengths
    bool thin = false, spare = false;      // WRITE, far bands: as in FarFile
    int on = 8;                            // WRITE, with `spare`: eighths of its lamps that are on now
    uint8_t fine = 0;
    std::string old_path;   // WRITE: the file it replaces, already loaded: deleted
    double clat = 0, clon = 0;  // WRITE: the piece's origin (districts for late night)
    lamps::NightPolicy night{};
    std::string path;
    uint16_t wgen = 0;  // WRITE: light-file generation
    std::shared_ptr<SkyWork> sky;       // SKY
    std::shared_ptr<CutWork> look;      // CUT
    std::shared_ptr<const CutWork> cut; // WRITE, lean band: lamps behind the ground are left out
    std::shared_ptr<const void> trash;  // FREE: big data to let go of on a worker, not on X-Plane's main thread
    // results
    bool ok = false;
    uint32_t count = 0, flick = 0, both = 0;  // both: lamps written in two strengths
    bool less = false;  // WRITE: `cut` left some out
    bool has_reach = false;
    float reach[3] = {};  // WRITE, far bands: the reach light, in the piece's frame
};
// Loading profile (benchmark suite): worker time per job kind.
std::atomic<int64_t> g_prof_us[kJobTypes]{};
std::atomic<int> g_prof_n[kJobTypes]{};
std::mutex g_mx;
std::condition_variable g_cv;
std::vector<Job> g_jobs;       // pending
std::vector<Job> g_done;       // finished, for the main thread
std::atomic<bool> g_quit{false};
std::vector<std::thread> g_workers;
std::atomic<int> g_jobs_running{0};

// Scenery context, owned by worker 0 (the only one that reads scenery).
std::vector<std::string> g_packs;
scen::Library g_lib;
thread_local std::vector<std::pair<std::string, std::shared_ptr<scen::NetDef>>> t_net_cache;  // per reader thread
std::string g_xp_root, g_dir, g_gen_dir, g_rel_gen;
std::atomic<bool> g_scenery_ready{false};
std::string g_pack_note;
std::mutex g_head_mx;
std::unordered_map<std::string, lamps::LampHead> g_head_cache;  // model file -> light position
scen::AirportIndex g_airports;                                 // written once by worker 0, then read-only
std::atomic<bool> g_airports_ready{false};
// Disk cache of placed lamps (spike/tile_cache.h). Fingerprints are set by worker 0 before g_scenery_ready.
std::string g_cache_dir, g_scen_fp, g_apt_fp;
int g_xp_ver = 0;
std::atomic<int> g_cache_hits{0}, g_cache_misses{0}, g_cache_saves{0};
// Benchmark suite: tiles are read from the scenery, not the cache (which is still written), so its first visits
// measure loads from the scenery; the user's cache files stay as they are.
std::atomic<bool> g_cache_read_off{false};
std::string hex64(uint64_t v) { char b[20]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v); return b; }
// Everything that decides which lamps a tile gets and where, except the files it is read from (checked
// separately): version, settings, scenery order and libraries, airports, the tile's DSF in every pack.
std::string cache_key_start() { return std::string("LumenGrid ") + kVersion + " lamps 7|"; }
std::string tile_cache_key(const TileWork& w, bool probe) {
    if (!g_airports_ready || g_scen_fp.empty() || g_apt_fp.empty()) return "";  // the flag first: it publishes the strings
    char b[256];
    std::snprintf(b, sizeof b, "X-Plane %d|tile %+03d%+04d|probe %d|motorway %d country %d traffic %.3f houses %.3f extras %.3f|",
                  g_xp_ver, w.lat, w.lon, probe ? 1 : 0, w.opt.motorway, w.opt.country, w.opt.traffic, w.opt.houses, w.opt.extras);
    std::string k = cache_key_start() + b;
    for (const auto& z : w.zones) { std::snprintf(b, sizeof b, "off %.5f %.5f %.0f|", z.lat, z.lon, z.r_m); k += b; }
    char folder[16], name[16];
    std::snprintf(folder, sizeof folder, "%+03d%+04d", (int)std::floor(w.lat / 10.0) * 10, (int)std::floor(w.lon / 10.0) * 10);
    std::snprintf(name, sizeof name, "%+03d%+04d", w.lat, w.lon);
    uint64_t h = spike::fnv1a("dsf");
    for (const auto& pk : g_packs) h = spike::fnv1a(spike::file_sig(pk + "Earth nav data/" + folder + "/" + name + ".dsf") + "\n", h);
    return k + "scenery " + g_scen_fp + "|airports " + g_apt_fp + "|dsf " + hex64(h);
}

// The main thread never waits for a worker: those run at low priority, and one that holds g_mx while other programs or
// X-Plane's own threads have all cores can keep it for a second. What it wants done is kept here until the list is free.
bool g_sync_load = false;  // preload: blocking loads, no fades, no per-frame limits
struct Raise { int cell, band; double prio; };
std::vector<Job> g_out;       // main thread: jobs not handed over yet
std::vector<Raise> g_raises;  // ...and files that became more urgent
bool g_purge_writes = false;  // files of cells that go away need not be written
void purge_writes();          // (g_mx held)
bool flush_jobs() {
    if (g_out.empty() && g_raises.empty() && !g_purge_writes) return true;
    std::unique_lock<std::mutex> lk(g_mx, std::defer_lock);
    if (g_sync_load) lk.lock();
    else if (!lk.try_lock()) return false;
    for (Job& j : g_out) g_jobs.push_back(std::move(j));
    g_out.clear();
    for (const Raise& r : g_raises)
        for (Job& j : g_jobs) if (j.type == J_WRITE && j.cell == r.cell && j.band == r.band) { j.prio = std::min(j.prio, r.prio); break; }
    g_raises.clear();
    if (g_purge_writes) purge_writes();
    lk.unlock();
    g_cv.notify_all();
    return true;
}
void push_job(Job j) {  // main thread
    g_out.push_back(std::move(j));
    if (g_sync_load) flush_jobs();
}

void job_read(Job& j) {
    TileWork& w = *j.work;
    double t0 = qpc_us();
    // Disk cache first (a tile read without probes can use one read with probes: better heights).
    w.cache_key = tile_cache_key(w, w.probe);
    if (!w.cache_key.empty() && !g_cache_read_off) {
        std::vector<std::string> keys;
        if (!w.probe) keys.push_back(tile_cache_key(w, true));
        keys.push_back(w.cache_key);
        for (const auto& key : keys) {
            const std::string path = g_cache_dir + spike::cache_file_name(w.lat, w.lon, key);
            spike::CachedTile ct;
            std::string why;
            if (!spike::cache_load(path, key, w.lat, w.lon, ct, &why)) {
                if (why != "no file") log("stream: tile %+03d%+04d: cache file not used (%s): reading the scenery", w.lat, w.lon, why.c_str());
                continue;
            }
            spike::cache_touch(path);
            w.lamps = std::move(ct.lamps);
            w.cground = std::move(ct.ground);
            w.st.road_km = ct.road_km;
            w.hills = std::move(ct.hills);
            w.from_cache = true;
            w.read_ms = (qpc_us() - t0) / 1000.0;
            ++g_cache_hits;
            j.ok = true;
            return;
        }
        ++g_cache_misses;
    }
    scen::TileReport rep;
    scen::Unpacked unpacked;
    auto nets = scen::gather_tile_networks(w.lat, w.lon, g_packs, g_lib, t_net_cache, rep, &unpacked);
    for (const auto& n : nets) {  // files the lamps come from (the cache checks them when it is used)
        w.deps.push_back(n.dsf_path);
        for (const auto& d : n.def_paths)
            if (!d.empty()) w.deps.push_back(d);
    }
    // Base mesh: ground height and open water, in one read. No base mesh at all: open ocean. X-Plane's own is packed and holds the roads
    // too: then before the lamps are placed, so that what was unpacked can go.
    lamps::TileMasks masks;
    scen::GroundMesh mesh;
    std::string base, err;
    bool have_ground = false;
    auto read_ground = [&] {
        base = scen::base_mesh_path(w.lat, w.lon, g_packs);
        masks.no_base_mesh = base.empty();
        if (!base.empty()) scen::read_dsf_terrain_file(base, w.lat, w.lon, kElevN, w.elev, lamps::kMaskN, lamps::kDeepWaterM, masks.water, err, &mesh, &unpacked);
        unpacked = {};
        have_ground = true;
    };
    if (!unpacked.path.empty()) read_ground();
    auto keep = [&](double la, double lo) { return la >= w.lat && la < w.lat + 1 && lo >= w.lon && lo < w.lon + 1; };
    // Light position of each lamp rule's model (and its OBJECT_ALT alternatives, averaged), as X-Plane resolves
    // it here: so our lamps sit on X-Plane's lamp heads, not at the pole foot.
    std::unordered_map<const scen::LampRule*, lamps::LampHead> heads;
    auto head_of = [&](const scen::LampRule& r) {
        auto it = heads.find(&r);
        if (it != heads.end()) return it->second;
        lamps::LampHead sum;
        int n = 0;
        auto add = [&](const std::string& vpath) {
            std::string file = g_lib.resolve(vpath, w.lat + 0.5, w.lon + 0.5);
            if (file.empty()) return;
            w.deps.push_back(file);
            lamps::LampHead h;
            {
                std::lock_guard<std::mutex> lk(g_head_mx);
                auto c = g_head_cache.find(file);
                if (c != g_head_cache.end()) h = c->second;
                else {
                    h = g_head_cache[file] = lamps::read_lamp_head(file);
                    if (h.ok) log("stream: lamp model %s: light %.2f m up, %.2f m out on the arm (%s)", vpath.c_str(), h.y, -h.z, h.light ? lamps::kXpLightNames[h.light] : "own light");
                    else log("stream: lamp model %s: no light found, using a typical height", vpath.c_str());
                }
            }
            if (!h.ok) return;
            if (h.light && sum.nlights < 8) sum.lights[sum.nlights++] = h.light;
            sum.x += h.x; sum.y += h.y; sum.z += h.z;
            ++n;
        };
        add(r.obj);
        for (auto& a : r.alts) add(a);
        if (n) { sum.x /= n; sum.y /= n; sum.z /= n; sum.ok = true; }
        return heads[&r] = sum;
    };
    auto built = lamps::built_map(nets);  // built-up areas over all packs together (towns split across packs)
    for (auto& n : nets) lamps::place_lamps(n, keep, w.lamps, w.st, head_of, w.opt, &built);
    w.report = std::move(rep.lines);
    if (!w.lamps.empty()) {
        if (!have_ground) read_ground();
        if (!base.empty()) w.deps.push_back(base);
        w.hills = spike::hill_tile(mesh.v, mesh.tri);
        if (g_airports_ready) g_airports.mask(w.lat, w.lon, lamps::kMaskN, masks.airport);
        auto fs = lamps::filter_lamps(w.lamps, 0, w.lat, w.lon, masks);
        if (fs.water || fs.airport || masks.no_base_mesh)
            w.report.push_back("removed " + std::to_string(fs.water) + " lights on open water, " + std::to_string(fs.airport) + " on airport ground" +
                               (masks.no_base_mesh ? " (no base mesh: ocean tile)" : "") + (err.empty() ? "" : " [mesh: " + err + "]"));
        if (size_t zn = lamps::filter_zones(w.lamps, 0, w.zones))
            w.report.push_back("removed " + std::to_string(zn) + " lights near airports on the user's \"off near\" list");
        // The ground under each lamp from the triangles X-Plane draws. (Terrain probes every 250 m, as before, left one lamp in
        // eight over 2 m too high in the hills of Los Angeles, some over 12 m.)
        if (!mesh.tri.empty() && !w.lamps.empty()) {
            std::vector<scen::LL> at;
            at.reserve(w.lamps.size());
            for (const auto& l : w.lamps) at.push_back({l.lon, l.lat});
            mesh.heights(w.lat, w.lon, at, w.cground);
            size_t none = 0;
            for (size_t i = 0; i < at.size(); ++i) if (std::isnan(w.cground[i])) { ++none; w.cground[i] = w.elev.at(at[i].lat, at[i].lon); }
            if (none > at.size() / 100) w.cground.clear();  // not a mesh this can read: probes, or the coarse grid
            else {
                w.probe = false;
                w.cache_key = tile_cache_key(w, true);  // as good as it gets, near or far
            }
        }
        if (w.probe) {  // lattice corners for terrain probes on the main thread
            const double kx = 111320.0 * std::cos((w.lat + 0.5) * geo::kDeg), ky = 110574.0;
            w.lat0 = w.lat;
            w.lon0 = w.lon;
            w.dlat = 250.0 / ky;
            w.dlon = 250.0 / kx;
            for (auto& l : w.lamps) {
                int i = (int)std::floor((l.lat - w.lat0) / w.dlat), jj = (int)std::floor((l.lon - w.lon0) / w.dlon);
                for (int a = 0; a < 2; ++a)
                    for (int b = 0; b < 2; ++b)
                        if (w.index.emplace(key2(i + a, jj + b), (uint32_t)w.keys.size()).second) w.keys.push_back({i + a, jj + b});
            }
            w.lat_h.assign(w.keys.size(), NAN);
        }
    }
    std::sort(w.deps.begin(), w.deps.end());
    w.deps.erase(std::unique(w.deps.begin(), w.deps.end()), w.deps.end());
    // A tile without lamps (sea, desert) is saved here; one with lamps after its ground heights are known (build).
    if (w.lamps.empty() && !w.cache_key.empty() &&
        spike::cache_save(g_cache_dir + spike::cache_file_name(w.lat, w.lon, w.cache_key), w.cache_key, w.lat, w.lon, w.lamps, {}, w.st.road_km, w.deps))
        ++g_cache_saves;
    w.read_ms = (qpc_us() - t0) / 1000.0;
    j.ok = true;
}

float lamp_ground(const TileWork& w, const lamps::RoadLamp& l) {
    if (!w.keys.empty()) {
        double fi = (l.lat - w.lat0) / w.dlat, fj = (l.lon - w.lon0) / w.dlon;
        int i = (int)std::floor(fi), jj = (int)std::floor(fj);
        double ti = fi - i, tj = fj - jj, h = 0, wt = 0;
        for (int a = 0; a < 2; ++a)
            for (int b = 0; b < 2; ++b) {
                auto it = w.index.find(key2(i + a, jj + b));
                if (it == w.index.end()) continue;
                float v = w.lat_h[it->second];
                if (std::isnan(v)) continue;
                double k = (a ? ti : 1 - ti) * (b ? tj : 1 - tj) + 1e-6;
                h += v * k;
                wt += k;
            }
        if (wt > 0.5) return (float)(h / wt);
    }
    return w.elev.at(l.lat, l.lon);
}

// X-Plane's own street lights as its lights.txt defines them (read once at start; never written).
spike::XpLight g_xpl[lamps::kNumXpLights];
void read_xp_lights() {
    FILE* f = std::fopen((g_xp_root + "Resources/bitmaps/world/lites/lights.txt").c_str(), "rb");
    if (!f) { log("stream: X-Plane's lights.txt not readable: lamps keep LumenGrid's own intensities up close"); return; }
    char line[1024];
    int found = 0;
    while (std::fgets(line, sizeof line, f)) {
        char kw[32], name[96];
        float r, g, b, a, cd;
        if (std::sscanf(line, " %31s %95s %f %f %f %f %fcd", kw, name, &r, &g, &b, &a, &cd) != 7 || std::strcmp(kw, "BILLBOARD_HW")) continue;
        const int id = lamps::xp_light_id(name);
        if (!id || g_xpl[id].cd > 0 || cd <= 0) continue;
        const float m = std::max({r, g, b, 1e-3f});
        g_xpl[id] = {{r / m, g / m, b / m}, cd};
        ++found;
    }
    std::fclose(f);
    log("stream: X-Plane street lights read from lights.txt: %d of %d (e.g. %s %.0f cd)", found, lamps::kNumXpLights - 1, lamps::kXpLightNames[1], g_xpl[1].cd);
}
// Lights of `idx` lamps in the frame of a cell anchored at (lat, lon, h): those a cell shown from `from_m` on needs.
std::shared_ptr<const spike::PieceSrc> cell_lights(const TileWork& w, const uint32_t* idx, size_t n_idx, const std::vector<float>& ground, double lat, double lon,
                                          double h, double from_m, std::vector<uint32_t>* kept) {
    Vec3 e, n, u;
    geo::enu_axes(lat, lon, e, n, u);
    Vec3 O = geo::to_ecef(lat, lon, h);
    const spike::QualitySpec finest = spike::quality_spec(3);
    const spike::KeepRule rule(from_m, finest.alpha, finest.rows);
    auto p = std::make_shared<spike::PieceSrc>();
    p->lat = lat; p->lon = lon; p->h = h;
    std::vector<spike::LodLight> ls;
    ls.reserve(from_m <= 0 ? n_idx : 0);
    for (size_t k = 0; k < n_idx; ++k) {
        const uint32_t i = idx[k];
        const auto& l = w.lamps[i];
        if (from_m > 0 && !rule.keep(l)) continue;
        if (kept) kept->push_back(i);
        Vec3 d = geo::to_ecef(l.lat, l.lon, ground[i] + l.head_m) - O;
        ls.push_back(spike::lamp_light(l, (float)d.dot(e), (float)d.dot(u), (float)-d.dot(n), g_xpl));
    }
    p->own = spike::pack_lights(ls);
    return p;
}

void job_build(Job& j) {
    TileWork& w = *j.work;
    double t0 = qpc_us();
    std::vector<float> ground;
    const bool exact = w.cground.size() == w.lamps.size();
    if (exact) ground = std::move(w.cground);
    if (!exact || !w.from_cache) {
        ground.resize(w.lamps.size());
        if (!exact) for (size_t i = 0; i < w.lamps.size(); ++i) ground[i] = lamp_ground(w, w.lamps[i]);
        w.exact = exact;
        if (!w.cache_key.empty() &&
            spike::cache_save(g_cache_dir + spike::cache_file_name(w.lat, w.lon, w.cache_key), w.cache_key, w.lat, w.lon, w.lamps, ground, w.st.road_km, w.deps, w.hills.get()) &&
            ++g_cache_saves % 40 == 0)
            spike::cache_trim(g_cache_dir, spike::kCacheMaxBytes);
    }
    for (size_t i = 0, step = std::max<size_t>(1, w.lamps.size() / 2000); i < w.lamps.size(); i += step) w.checks.push_back({w.lamps[i].lat, w.lamps[i].lon, ground[i]});
    // Quadtree over the tile: node (depth d, ix, iy) covers 1/2^d degree. Leaves first, then parents by key.
    const int N = 1 << kTreeDepth;
    struct Acc { double la = 0, lo = 0, h = 0, top = -1e9; uint32_t n = 0, end = 0; };  // its lamps: the n before order[end]
    std::vector<std::vector<Acc>> lvl(w.max_depth + 1);  // every square of a level, row by row
    for (int d = 0; d <= w.max_depth; ++d) lvl[d].resize((size_t)1 << 2 * d);
    std::vector<uint16_t> at(w.lamps.size());  // its square in the finest level
    static_assert(kTreeDepth <= 8, "at");
    for (size_t i = 0; i < w.lamps.size(); ++i) {
        const auto& l = w.lamps[i];
        const int ix = std::clamp((int)((l.lon - w.lon) * N), 0, N - 1), iy = std::clamp((int)((l.lat - w.lat) * N), 0, N - 1);
        const double hh = ground[i] + l.head_m;
        at[i] = (uint16_t)(iy << kTreeDepth | ix);
        for (int d = w.max_depth; d >= 0; --d) {
            Acc& a = lvl[d][(size_t)(iy >> (kTreeDepth - d)) << d | (size_t)(ix >> (kTreeDepth - d))];
            a.la += l.lat; a.lo += l.lon; a.h += hh; a.top = std::max(a.top, hh); ++a.n;
        }
    }
    std::vector<uint32_t> order;  // the lamps of the level that is being made, square after square
    auto sort_level = [&](int d) {
        uint32_t past = 0;
        for (Acc& a : lvl[d]) { a.end = past; past += a.n; }
        order.resize(at.size());
        const int sh = kTreeDepth - d;
        for (size_t i = 0; i < at.size(); ++i) order[lvl[d][(size_t)(at[i] >> kTreeDepth >> sh) << d | (size_t)((at[i] & (N - 1)) >> sh)].end++] = (uint32_t)i;
    };
    auto radius = [&](double la, double lo, double s, double w_, double n_, double e_) {
        double r = 0;
        for (double cla : {s, n_})
            for (double clo : {w_, e_}) r = std::max(r, ground_dist(la, lo, cla, clo));
        return r;
    };
    const double kx = 111320.0 * std::cos((w.lat + 0.5) * geo::kDeg);
    auto tree = std::make_shared<Tree>();
    tree->dir = j.path;
    std::vector<Node>& nodes = tree->nodes;
    size_t total = 0;
    for (const auto& l : lvl) for (const Acc& a : l) total += a.n > 0;
    nodes.reserve(total);
    std::unordered_map<size_t, std::vector<uint32_t>> kept;  // the lamps of the bigger pieces that have their own
    auto add = [&](int d, uint32_t ix, uint32_t iy, const Acc& a) {
        const double deg = 1.0 / (1 << d), s = w.lat + iy * deg, wst = w.lon + ix * deg;
        const double lat = a.la / a.n, lon = a.lo / a.n, h = a.h / a.n;
        Node n;
        n.level = (uint8_t)d; n.ix = (uint8_t)ix; n.iy = (uint8_t)iy;
        n.dir = &tree->dir;
        n.top = (float)a.top;
        n.radius = (float)radius(lat, lon, s, wst, s + deg, wst + deg);
        n.size_m = (float)std::max(deg * 110574.0, deg * kx);
        if (keeps_lamps(d, w.max_depth)) n.src = cell_lights(w, &order[a.end - a.n], a.n, ground, lat, lon, h, shown_from(d, w.max_depth, n.size_m), d < w.max_depth ? &kept[nodes.size()] : nullptr);
        else {  // a piece in between: made of the lamps of the next finer level that keeps some, below
            auto p = std::make_shared<spike::PieceSrc>();
            p->lat = lat; p->lon = lon; p->h = h;
            n.src = std::move(p);
        }
        nodes.push_back(std::move(n));
    };
    sort_level(0);
    if (lvl[0][0].n) add(0, 0, 0, lvl[0][0]);
    int sorted = 0;
    std::vector<int> parent(nodes.size(), -1);
    for (size_t i = 0; i < nodes.size(); ++i) {  // each one's quarters go to the end: level after level, brothers together
        const int d = nodes[i].level + 1;
        if (d > w.max_depth) break;
        if (d != sorted && keeps_lamps(d, w.max_depth)) { sort_level(d); sorted = d; }
        nodes[i].first_kid = (int32_t)(nodes.size() - i);
        for (uint32_t q = 0; q < 4; ++q) {
            const uint32_t ix = nodes[i].ix * 2u + (q & 1), iy = nodes[i].iy * 2u + (q >> 1);
            const Acc& a = lvl[d][(size_t)iy << d | ix];
            if (!a.n) continue;
            add(d, ix, iy, a);
            parent.push_back((int)i);
            ++nodes[i].n_kids;
        }
    }
    std::unordered_map<int, std::vector<size_t>> below;  // of each bigger piece with its own: the next smaller ones that have theirs
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!keeps_lamps(nodes[i].level, w.max_depth) || !nodes[i].src->own.size()) continue;
        int p = parent[i];
        for (; p >= 0 && !keeps_lamps(nodes[p].level, w.max_depth); p = parent[p])
            std::const_pointer_cast<spike::PieceSrc>(nodes[p].src)->parts.push_back(nodes[i].src);  // nobody else has it yet
        if (p >= 0) below[p].push_back(i);
    }
    // Those have nearly the same lamps: the bigger piece keeps only which. The smaller of them first, as the biggest goes by theirs.
    std::vector<uint16_t> number((size_t)N * N), which;
    for (const int level : {kKeepDepth, 0}) for (auto& [p, list] : below) {
        if (nodes[p].level != level) continue;
        std::vector<std::shared_ptr<const spike::PieceSrc>> from;
        const int d = nodes[list[0]].level, sh = kTreeDepth - d;
        for (size_t k : list) { number[(size_t)nodes[k].iy << d | nodes[k].ix] = (uint16_t)from.size(); from.push_back(nodes[k].src); }
        which.clear();
        for (uint32_t i : kept[p]) which.push_back(number[(size_t)(at[i] >> kTreeDepth >> sh) << d | (size_t)((at[i] & (N - 1)) >> sh)]);
        auto& src = const_cast<spike::PieceSrc&>(*nodes[p].src);
        spike::fold(src, std::move(from), which, shown_from(level, w.max_depth, nodes[p].size_m));
    }
    for (const Node& n : nodes) tree->lamp_bytes += n.src->bytes();
    w.tree = std::move(tree);
    w.lamps.clear();
    w.lamps.shrink_to_fit();
    std::string dir = g_gen_dir + j.path;  // tile folder; its objects name lamp_alb.png next to them
    plat::make_dir(dir);
    spike::write_palette_textures(dir + plat::kSep);
    w.build_ms = (qpc_us() - t0) / 1000.0;
    j.ok = true;
}

void job_write(Job& j) {
    const Lights in = spike::piece_lights(*j.src);
    Lights out;
    if (is_far(j.band)) spike::far_lights(in, j.view, out);
    else
        for (spike::LodLight l : in)
            if ((j.band > 0 || !l.far_only) && spike::near_light(l, j.band == 0)) out.push_back(l);  // nearest: X-Plane's own cars and buildings are there
    // Lamp colour option: street lamps only (traffic and windows keep their colours).
    if (const float cs = g_color.load(); cs != 0)
        for (auto& l : out)
            if (l.cls == spike::kClsStreet || l.cls == spike::kClsMotorway) { float c[3] = {l.r, l.g, l.b}; spike::shift_color(c, cs); l.r = c[0]; l.g = c[1]; l.b = c[2]; }
    spike::LightFx fx;
    fx.dusk_dataref = kDuskDataref;
    fx.night_state = g_write_night.load();
    fx.night_dataref = fx.night_state < 0 ? kNightDataref : nullptr;
    fx.flicker_dataref = kFlickerDataref;
    fx.night_off = j.night.off;
    // Late at night (00:30-05:00) roads empty and households sleep, everywhere: most traffic and about half
    // of the house light are gone.
    fx.cls_night_off[1] = 0.65f;
    fx.cls_night_off[2] = 0.5f;
    fx.night_dim = j.night.dim;
    fx.night_half = j.night.half;
    fx.hwy_off = j.night.hwy_off;
    fx.lat0 = j.clat;
    fx.lon0 = j.clon;
    fx.cd_scale = g_cd_scale.load();
    fx.flicker = j.band == 0;
    // Aiming tested 2026-12-11: X-Plane's directional falloff is far stronger than its notes suggest; from 2,000 m
    // most of the city is seen at a shallow angle and the far lamps faded. Off: lamps shine evenly again.
    fx.aim = false;
    for (int i = 0; i < 4; ++i) fx.box[i] = j.box[i];
    if (j.band == kLeanBand) {
        // As the far file shows them now: late at night or not, each lamp in the strength it has. Then one light for each spot.
        spike::night_lights(out, fx, j.late);
        fx.night_dataref = nullptr;
        fx.night_state = -1;
        if (!j.keep_both)
            for (auto& l : out) if (l.cd_far > 0) { if (j.share[spike::glow_corner(l, fx.box)] > spike::glow_on(l)) l.cd = l.cd_far; l.cd_far = 0; }
        if (j.cut) {
            const auto f = j.cut->cut.frame(j.src->lat, j.src->lon, j.src->h);
            const size_t had = out.size();
            out.erase(std::remove_if(out.begin(), out.end(), [&](const spike::LodLight& l) { return j.cut->cut.hides(f, l.x, l.y, l.z); }), out.end());
            j.less = out.size() < had;
        }
        spike::share_spots(out, j.spots);
        if (j.spare) spike::even_out(out, j.on);
        if (j.even) spike::even_corners(out, j.box, j.now, j.fine, j.spots.eye[0], j.view.wide);
    }
    if (j.band == kFarBand && j.spots.spot > 0) spike::share_spots(out, j.spots);
    for (const auto& l : out) j.both += l.cd_far > 0;
    if (j.both || j.thin) for (int i = 0; i < 4; ++i) fx.glow_dataref[i] = kGlowDataref[i];
    fx.thin = j.thin; fx.fine = j.fine;
    if (j.spare) fx.off_dataref = kOffDataref;
    if (j.has_reach) fx.reach = j.reach;
    j.count = (uint32_t)out.size();
    // Nothing to draw from here: a file with its invisible triangle only, never an empty object.
    std::vector<spike::LodLevel> one = {{out.empty() ? std::max(1.0f, j.lod_near) : j.lod_near, 1000000, std::move(out)}};
    spike::FxCounts fc;
    j.ok = spike::write_lights_fx(j.path, one, fx, &fc);
    j.flick = (uint32_t)fc.flicker;
    if (!j.old_path.empty()) plat::delete_file(j.old_path);
}

void delete_dir(const std::string& dir) {
    for (const auto& e : plat::list_dir(dir))
        if (g_quit) return;  // (the next start takes what is left)
        else if (!e.is_dir) plat::delete_file(dir + plat::kSep + e.name);
    plat::remove_dir(dir);
}

void worker_main(int id) {
    plat::lower_thread_priority();
    if (id == 0) {
        g_packs = scen::scenery_pack_order(g_xp_root);
        g_lib.load(g_packs, g_xp_root);
        bool hide = false;
        for (auto& pk : g_packs)
            if (pk.find("LumenGrid_hide_default_streetlights") != std::string::npos) hide = true;
        g_pack_note = hide ? "WARNING: the old LumenGrid_hide_default_streetlights pack is still installed: X-Plane's near street lamps and their road "
                             "light are hidden. Remove it (tools/install_hide_pack.ps1 -Remove) and restart X-Plane."
                           : "X-Plane draws street lamps (and their road light) up close; LumenGrid takes over where they fade.";
        // Disk cache: scenery order and every library.txt; then trim to its size limit.
        {
            uint64_t h = spike::fnv1a("packs");
            for (const auto& pk : g_packs) h = spike::fnv1a(spike::file_sig(pk + "library.txt") + "\n", h);
            g_scen_fp = hex64(h);
            plat::make_dir(g_cache_dir.substr(0, g_cache_dir.size() - 1));
            size_t removed = 0;
            const uint64_t bytes = spike::cache_trim(g_cache_dir, spike::kCacheMaxBytes, &removed, cache_key_start());
            log("stream: lamp cache: %.0f MB in %s (limit %.0f MB%s)", bytes / 1048576.0, g_cache_dir.c_str(), spike::kCacheMaxBytes / 1048576.0,
                removed ? (", " + std::to_string(removed) + " old files removed").c_str() : "");
        }
        // Airport ground (apt.dat): ~1-2 s, before the first tile so every tile gets the same mask. Cached on disk.
        double ta = qpc_us();
        std::unordered_map<std::string, bool> seen;
        auto files = scen::apt_dat_files(g_packs, g_xp_root);
        {
            uint64_t h = spike::fnv1a("apt");
            for (const auto& f : files) h = spike::fnv1a(spike::file_sig(f) + "\n", h);
            g_apt_fp = hex64(h);
        }
        const std::string akey = std::string("LumenGrid airports 2|") + kVersion + "|" + g_apt_fp;
        const bool acached = g_airports.load(g_cache_dir + "airports.lga", akey);
        if (!acached) {
            for (auto& f : files) g_airports.add_file(f, seen);
            g_airports.save(g_cache_dir + "airports.lga", akey);
        }
        g_airports_ready = true;
        log("stream: airports: %zu apt.dat files, %zu airports, %zu areas kept free of street lights (%.1f s%s)", files.size(), g_airports.airports,
            g_airports.polys.size(), (qpc_us() - ta) / 1e6, acached ? ", from the cache" : "");
        g_scenery_ready = true;
        g_cv.notify_all();  // wake the second reader
    }
    // Worker 0: anything. Worker 2: a second scenery reader (reads and builds), so tiles stream about twice as
    // fast at cruise. Worker 1: file writes and deletes only, so new lamps never wait behind a tile read.
    auto takes = [id](const Job& x) {
        if (id == 0) return true;
        if (id == 2) return g_scenery_ready.load() && (x.type == J_READ || x.type == J_BUILD);
        return x.type == J_WRITE || x.type == J_DELETE_DIR || x.type == J_FREE || x.type == J_SKY;
    };
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(g_mx);
            g_cv.wait(lk, [&] {
                if (g_quit) return true;
                for (auto& x : g_jobs)
                    if (takes(x)) return true;
                return false;
            });
            if (g_quit) return;
            int best = -1;
            for (int i = 0; i < (int)g_jobs.size(); ++i) {
                if (!takes(g_jobs[i])) continue;
                if (best < 0 || g_jobs[i].prio < g_jobs[best].prio) best = i;
            }
            j = std::move(g_jobs[best]);
            if (best + 1 < (int)g_jobs.size()) g_jobs[best] = std::move(g_jobs.back());  // (the order of the list means nothing)
            g_jobs.pop_back();
            ++g_jobs_running;
        }
        const double tj = qpc_us();
        switch (j.type) {
            case J_READ: job_read(j); break;
            case J_BUILD: job_build(j); break;
            case J_WRITE: job_write(j); break;
            case J_DELETE_DIR:
                delete_dir(j.path);
                if (!j.old_path.empty()) plat::remove_dir(j.old_path);  // (only once it is empty)
                j.ok = true;
                break;
            case J_FREE: j.trash.reset(); break;
            case J_SKY: j.sky->look(); break;
            case J_CUT: j.look->look(); break;
            case kJobTypes: break;
        }
        g_prof_us[j.type] += (int64_t)(qpc_us() - tj);
        ++g_prof_n[j.type];
        if (j.type == J_FREE) { std::lock_guard<std::mutex> lk(g_mx); --g_jobs_running; continue; }
        std::lock_guard<std::mutex> lk(g_mx);
        --g_jobs_running;
        g_done.push_back(std::move(j));
    }
}

// ---- main-thread state --------------------------------------------------------------------------
XPLMProbeRef g_probe = nullptr;
std::vector<TileWork::Check> g_checks;  // see check_ground
XPLMFlightLoopID g_loop = nullptr;
XPLMDataRef dr_px, dr_py, dr_pz;  // aircraft local position (the view is not placed yet while X-Plane loads)
XPLMDataRef dr_avx = nullptr, dr_avy = nullptr, dr_avz = nullptr;  // aircraft velocity, m/s
double g_last_lat = 0, g_last_lon = 0;  // camera at the last frame (to tell a jump from a scenery shift)
bool g_have_last = false;
double g_cx = 0, g_cy = 0, g_cz = 0;  // where lamps are chosen from: the camera, or the aircraft during preload
bool g_preload_pending = false;
double g_pre_lat = 0, g_pre_lon = 0, g_pre_t = -1e18;  // where and when the last preload ran
bool g_pre_redone = false;
XPLMDataRef dr_zulu, dr_gpu, dr_vx, dr_vy, dr_vz, dr_lat_ref, dr_lon_ref, dr_sun, dr_xp_lights, dr_dusk_own;
float g_fx[kFxN] = {1.0f, 0.0f, 0.0f};  // dusk, night, flicker: the values every instance gets (glow: its own, never these)
float& g_dusk = g_fx[0];
uint32_t g_ver_all = 1, g_ver_flick = 1;  // bumped on a change; see pace_fx()
float fx_get(void* ref) { return g_fx[(intptr_t)ref]; }
XPLMDataRef dr_night_own = nullptr, dr_flicker_own = nullptr, dr_glow_own[4] = {}, dr_off_own = nullptr, dr_local_time = nullptr, dr_run_time = nullptr;
// Per-step plugin time for the status line (sum and max over the window, microseconds).
enum { S_TILES, S_DONE, S_PROBE, S_WALK, S_LOAD, S_UNLOAD, S_FX, S_REAP, S_COMFORT, S_UI, kSteps };
const char* const kStepNames[kSteps] = {"tiles", "results", "probes", "walk", "loads", "unloads", "effects", "reap", "fpsguard", "window"};
double g_step_acc[kSteps] = {};  // benchmark suite: sums over a measuring round (never reset by the status line)
// Loading profile (benchmark suite): object loads on the main thread.
double g_prof_objload_us = 0;  // request to callback, summed
size_t g_prof_objloads = 0;
double g_step_sum[kSteps] = {}, g_step_max[kSteps] = {};
inline void step_time(int k, double us) { g_step_sum[k] += us; g_step_max[k] = std::max(g_step_max[k], us); g_step_acc[k] += us; }
XPLMMenuID g_menu = nullptr;
int g_mi_on = 0, g_mi_off = 0;
bool g_on = true;
// 1.2 efficiency switches (all on; the benchmark suite turns them off one by one to measure each).
struct Tune {
    bool stagger = true;       // far tiles walked every 4th frame
    bool day_off = true;       // no instances in daylight
    bool static_night = false; // late-night state written into the files: measured no gain, and a rewrite of every
                               // file at the late-night switch; off (1.2 suite)
};
Tune g_tune;
bool g_day_off = false;            // daylight: instances taken down
spike::QualitySpec g_qspec = spike::quality_spec(2);
int g_quality = 2;
XPLMDataRef dr_paused = nullptr, dr_fov = nullptr, dr_win_w = nullptr, dr_win_h = nullptr, dr_vis = nullptr, dr_zulu_w = nullptr, dr_vr = nullptr;
int g_far_budget = 0;  // far light files that may still be written again this frame (the view moved on)
int g_less_budget = 0;  // the same, for those that hold more lamps than it takes by now
size_t g_why[6] = {};  // files written again: lamps missing, wrong strength, more lamps than needed, glow; pieces that took over from others; out of reach
size_t g_holes = 0;     // pieces that had nothing to show although they should, added up over the frames since the last status line
int g_views_left = 0;   // pieces tick_views may still look at this frame
int g_asks_left = 0;    // new light files the walk may still ask for this frame
size_t g_open = 0;      // files pieces want that are not there yet, added up over the walks
int g_walk_all = 0;     // frames in which every tile is walked, whatever the turns
size_t g_seen_waiting = 0;  // loads for lights on screen that did not start last frame
int g_glow_budget = 0;  // the same, for those about to miss a lamp strength (spike::glow_outdated)
void set_quality(int q) {
    g_quality = std::clamp(q, 0, 3);
    g_qspec = spike::quality_spec(g_quality);
}
double g_cam_lat = 0, g_cam_lon = 0, g_cam_alt = 0, g_radius = kMinRadiusM, g_vis_radius = kMinRadiusM;
double g_ref_x = NAN, g_ref_y = 0, g_ref_z = 0;
double g_last_tile_update = 0;
lamps::PlaceOptions g_opt;  // menu: which lights to place
int g_range_km = 0;         // settings: how far out lamps are shown (0: to the horizon)
Settings g_set;             // the user's settings (window, prefs file, presets)
FpsGuard g_guard;           // settings: FPS guard (shortens the distance while the frame rate is low)
std::vector<lamps::OffZone> g_zones;  // settings: "off near these airports", resolved from apt.dat
int g_alt_level = 0;        // high-altitude dimming level now in the light files (0-3)
float g_alt_factor = 1.0f;  // its brightness factor
int eff_range_km() { return spike::guarded_range_km(g_range_km, g_guard.limit_km); }
uint32_t g_frame = 0;
int g_loads_pending = 0, g_loads_failed = 0;
double g_sync_deadline = 1e300;  // preload: no new synchronous loads after this time
int g_pose_budget = 0;  // pose precomputes left this frame  // preload while X-Plane loads: objects load at once, not in the background
size_t g_loads_done = 0, g_unloads = 0, g_writes_done = 0, g_swaps = 0, g_tiles_built = 0, g_unload_cursor = 0;
double g_probe_ms = 0;

struct LoadRef { int cell; uint32_t gen; int band; uint16_t wg; double t_req; FarFile far_file; LeanFile lean; };
// Fade-in steps (see tick_fades).
constexpr int kFadeSteps = 4, kFadeSets = 48, kDissolveSets = 200;  // (X-Plane takes about 1 us for each)
constexpr double kFadeS = 1.6, kFadeFastS = 0.4;
constexpr double kReadyS = 0.12;  // from making the new instances to the first step of a dissolve: a frame or two for X-Plane
XPLMDrawInfoDouble_t cell_pose(const Cell& c);
Vec3 g_cam_ecef;
double g_ground_mid = 13600;  // spike::ground_light_mid of the view as it is now
constexpr uint8_t kBothStates = spike::kGlowNear | spike::kGlowFar;
bool follows(const FarFile& f) { return f.states == kBothStates || f.thin || f.spare; }  // how it is shown hangs on where the camera is
spike::FarView far_view(const Cell& c);
// The piece's box in its own frame (its origin is the middle of its lamps, not of the box): west, east, north, south.
void find_box(const Cell& c, float* b) {
    const double n = 1 << c.level, w = std::floor(c.lon * n) / n, s = std::floor(c.lat * n) / n, kx = 111320.0 * std::cos(c.lat * geo::kDeg);
    b[0] = (float)((w - c.lon) * kx); b[1] = (float)((w + 1 / n - c.lon) * kx);
    b[2] = (float)((c.lat - s - 1 / n) * 110574.0); b[3] = (float)((c.lat - s) * 110574.0);
}
void cell_box(const Cell& c, float* b) { std::copy(c.box, c.box + 4, b); }
// The two strengths of a side-street lamp at the piece's corners, for the camera v (piece frame).
struct Corner { double d; float down; };
Corner corner(const spike::FarView& v, const float* box, int i) {
    const double dx = v.x - box[i & 1], dz = v.z - box[2 + (i >> 1)], d = std::sqrt(dx * dx + v.y * v.y + dz * dz);
    return {d, (float)std::max(0.0, v.y / d)};
}
// How many of the piece's lamps show their far strength, at each corner: as many as it takes for the light it should have
// there now (spike::glow_share between spike::glow_near and glow_far). Its file may be a little old, because an outside
// view changes height faster than files are written; that is made up for here as far as its two strengths allow. In
// quarters, with a little slack, so a camera that only trembles changes nothing. Seen flat it should have less than its lamps have
// at least: then a part of them is off (spike::kOffSteps). True if one changed.
constexpr float kThinLeast = spike::kFlatLeast;
constexpr float kThinAtOnce = 1.65f;   // one step a frame, in one corner of a piece and the one across, or a fast camera makes whole blocks flicker; but all of it from this far off on
// Times too many or too few before that changes (half a step: 1.23 at most). Outside views change late: the
// city should stay as it is while such a camera swings.
constexpr float kThinSlack = 1.5f, kThinSlackLean = 1.2f;
constexpr float kThinBetter = 1.06f;   // and so many times nearer the next one has to be
constexpr int kPartLeast = 3;          // with `spare`, in eighths: with fewer the steps get too large
constexpr float kPartSlack = 1.12f;  // (half a step: 1.1)
float eighths_on(int n) { return spike::part_on(16 - 2 * n); }
extern float g_wide;
bool fixed_lights();
bool g_at_craft = true;  // see at_craft (take_eye)
// With `spare`: the part of the light it has that it should still show.
float flat_left(const spike::FarView& v, const float* b, const FarFile& f) {
    float sum = 0;
    for (int i = 0; i < 4; ++i) { const Corner k = corner(v, b, i); sum += spike::flat_share(k.d, k.down, g_wide) / f.flat[i]; }
    return sum / 4;
}
// all: every corner may change now. Else one in a frame has to wait for another: then this is due again at once (g_follow_more).
bool g_follow_more = false;
bool glow_shares(const Cell& c, FarShown& s, bool all = true) {
    const spike::FarView v = far_view(c);
    float b[4];
    cell_box(c, b);
    bool changed = false;
    s.off = 1;
    if (s.spare) {
        const float want = flat_left(v, b, s), can = std::clamp(want, eighths_on(kPartLeast), 1.0f), has = eighths_on((int)std::lround(8 * s.part));
        s.off = std::max({s.off, want / can, can / want});
        if (std::max(has / can, can / has) > kPartSlack || (can == 1 && has < 1)) {
            int best = 8;
            for (int n = kPartLeast; n < 8; ++n) if (std::fabs(std::log(eighths_on(n) / can)) < std::fabs(std::log(eighths_on(best) / can))) best = n;
            changed |= s.part != best / 8.0f;
            s.part = best / 8.0f;
        }
    }
    int first = -1;  // of the corners where lamps go off or on, the one furthest off
    float to[4], by_most = 0;
    bool wait[4] = {}, more = false;
    const bool away = fixed_lights() && !g_at_craft;
    if (s.states == kBothStates || s.thin) for (int i = 0; i < 4; ++i) {
        const Corner k = corner(v, b, i);
        const bool both = s.states == kBothStates;
        const float near_t = both ? s.near_t[i] : 1, far_t = both ? s.far_t[i] : 1;
        const float p = spike::glow_share(k.d, g_ground_mid), range = far_t - near_t, flat = s.thin ? spike::flat_share(k.d, k.down, g_wide) : 1;
        const float light = std::max(flat * (both ? spike::glow_near(k.d, k.down) * (1 - p) + spike::glow_far(k.d, k.down, g_ground_mid) * p : 1), s.thin ? kThinLeast * near_t : 0);
        const bool off = flat < 1 && light < near_t;
        const float share = off ? light / near_t - 1 : range > 0.15f ? std::clamp((light - near_t) / range, 0.0f, 1.0f) : both ? p : 0;
        const float has = off ? light : near_t + share * range, want = 4 * share;
        s.off = std::max(s.off, std::max(has / light, light / has));
        const float now = 4 * s.share[i];
        float q = std::fabs(want - now) > 0.65f || std::fabs(want) <= 0.02f || want >= 3.98f ? std::round(want) : now;
        if (off) {
            const float part = 1 + share;
            auto by = [&](float turns) { const float p = spike::part_on((int)std::lround(turns)); return std::max(p / part, part / p); };
            q = std::min(now, 0.0f);
            if (const float is = by(-4 * q); is > (away ? kThinSlack : kThinSlackLean)) {
                float best = is / kThinBetter;
                spike::off_steps(s.fine, [&](int t) { if (by((float)t) < best) { best = by((float)t); q = -t / 4.0f; } });
            }
        }
        if (q == now) continue;
        if (!all && s.thin && (off || now < 0 || std::fabs(q - now) > 1)) {
            const float part = off ? 1 + share : 1, shown = spike::part_on((int)std::lround(-4 * std::min(now, 0.0f))), is = std::max(part / shown, shown / part);
            if (is < kThinAtOnce) {
                // The next step on the way there: a quarter of the lamps to their other strength, or some of them off or on.
                if (now > 0 || (now == 0 && q > 0)) {
                    const float next = q < now ? std::max({q, now - 1, 0.0f}) : std::min(q, now + 1);
                    more |= next != q;
                    s.share[i] = next / 4;
                    changed = true;
                    continue;
                }
                const float end = std::min(q, 0.0f);
                float next = end;
                spike::off_steps(s.fine, [&](int t) { if (const float x = -t / 4.0f; (x - now) * (x - end) < 0 && std::fabs(x - now) < std::fabs(next - now)) next = x; });
                more |= next != q;
                to[i] = next;
                wait[i] = true;
                if (is > by_most) { first = i; by_most = is; }
                continue;
            }
        }
        s.share[i] = q / 4;
        changed = true;
    }
    if (first >= 0) {
        if (s.eased != g_frame) for (const int i : {first, 3 - first}) if (wait[i]) { s.share[i] = to[i] / 4; wait[i] = false; changed = true; }
        s.eased = g_frame;
        for (const bool w : wait) more |= w;
    }
    s.lit = more ? Vec3{} : g_cam_ecef;
    g_follow_more |= more;
    s.lit_mid = g_ground_mid;
    return changed;
}
constexpr float kGlowOff = 1.2f;  // FarShown::off from which a file is written again at once
// One instance, always at its real place; only how many of its lamps show their far strength hangs on the camera.
void put_instance(XPLMInstanceRef inst, const XPLMDrawInfoDouble_t& pose, const FarShown& s, float dusk) {
    const float fx[kFxN] = {dusk, g_fx[1], g_fx[2], s.share[0], s.share[1], s.share[2], s.share[3], 1 - s.part};
    xp_pos(inst, &pose, fx);
}
FarShown& far_shown(Cell& c) { return c.cur == kLeanBand ? c.lean->shown : c.far_now; }  // of what is shown, one of the two far bands
void place(Cell& c, float dusk, bool look = true) {
    if (!c.pose_ok) { c.pose = cell_pose(c); c.pose_ok = true; }
    FarShown near_lights;  // nothing to follow
    FarShown& s = is_far(c.cur) ? far_shown(c) : near_lights;
    if (!follows(s)) s.off = 1; else if (look) glow_shares(c, s, s.fresh);
    s.fresh = false;
    if (s.off > kGlowOff) wake(c);
    put_instance(c.inst, c.pose, s, dusk);
    c.dusk_sent = dusk;
}
XPLMInstanceRef make_instance(XPLMObjectRef obj) {
    const char* drefs[] = {kDuskDataref, kNightDataref, kFlickerDataref, kGlowDataref[0], kGlowDataref[1], kGlowDataref[2], kGlowDataref[3], kOffDataref, nullptr};
    static_assert(sizeof drefs / sizeof *drefs == kFxN + 1, "one dataref per value");
    XPLMInstanceRef i = xp_create(obj, drefs);
    if (i) XPLMInstanceSetAutoShift(i);
    return i;
}

// Dissolve: when lights take the place of others (a piece's far lamps chosen again, a big piece handing over to its small
// ones or back), the new ones come in and the old ones go in the same kFadeSteps steps, a quarter of the lamps at a time.
// A lamp has the same group in every file, so at any moment it is shown exactly once: lamps in both stay lit, only the
// difference comes or goes, and never a whole piece at once. All instances of one dissolve change in the same frame.
struct Ghost {
    XPLMInstanceRef inst; XPLMDrawInfoDouble_t pose;
    XPLMObjectRef own;  // object to unload with it
    int cell; uint32_t gen, held;
    FarShown far_now; float dusk;  // as in Cell
    void place() { put_instance(inst, pose, far_now, dusk); }
};
struct Dissolve {
    std::vector<Ghost> out;
    std::vector<std::pair<int, uint32_t>> in;  // cell, gen
    double t0 = 0, length = kFadeS;
    int step = 0;
};
std::vector<Dissolve> g_dissolves;
constexpr size_t kMaxDissolves = 400;
bool can_dissolve(const Cell& c) {
    return g_on && !g_sync_load && !g_day_off && !g_xp_busy && g_fx[0] >= 1 && !c.hidden && !c.dying && g_dissolves.size() < kMaxDissolves &&
           (c.fade_step > kFadeSteps || c.dissolving);
}
double g_jump_t = -1e18;  // when the camera last jumped (tick_camera)
double g_leap_t = -1e18;  // when the aircraft last did, and took the camera along
constexpr double kLeapS = 4.0;  // so long everything is still coming in after that
// One that shows far too much or too little light for how flat the camera sees it by now does not take its time to leave. And right
// after the camera jumped there is nothing to fade from: at once.
void hurry(Dissolve& d, const Cell& c, const FarShown& s) {
    bool wrong = s.off > kGlowOff;
    if (!s.spare && !s.thin) {
        float b[4];
        cell_box(c, b);
        wrong = flat_left(far_view(c), b, s) < 1 / 1.4f;
    }
    if (wrong) d.length = std::min(d.length, g_walk_t - g_jump_t < 2e6 ? 0 : kFadeFastS);
    if (g_walk_t - g_leap_t < kLeapS * 1e6) d.length = std::min(d.length, c.cur == kLeanBand && c.lean && c.lean->wrong > 1.1f ? kFadeFastS : 0.5 * kFadeS);
}
// The shown instance starts leaving. own: the object goes with it (else it stays with the piece).
void ghost_out(Dissolve& d, int ci, XPLMObjectRef own) {
    Cell& c = g_cells[ci];
    if (!c.pose_ok) { c.pose = cell_pose(c); c.pose_ok = true; }
    Ghost g{nullptr, c.pose, own, ci, c.gen, c.held_n, is_far(c.cur) ? far_shown(c) : FarShown{}, spike::kLeaving};
    g.inst = inst_take(ci);
    if (!g.inst) { if (own) xp_unload(own); return; }
    g_held += g.held;
    ++c.ghosts;
    g.place();
    if (is_far(c.cur)) hurry(d, c, g.far_now);
    d.out.push_back(g);
}
void dissolve_in(Dissolve& d, int ci) {
    Cell& c = g_cells[ci];
    c.fade_step = 0;
    c.dissolving = true;
    d.in.push_back({ci, c.gen});
}
// Every instance of the dissolve to step s; the last step ends it. Returns the X-Plane calls made.
int dissolve_step(Dissolve& d, int s) {
    int calls = 0;
    d.step = s;
    const bool end = s >= kFadeSteps;
    for (auto [ci, gen] : d.in) {
        Cell& c = g_cells[ci];
        if (c.gen != gen || !c.inst || !c.dissolving) continue;
        place(c, end ? g_fx[0] : g_fx[0] * s / kFadeSteps);
        c.fade_step = (uint8_t)s;
        if (end) { c.fade_step = 255; c.dissolving = false; c.ver_all = g_ver_all; c.ver_flick = g_ver_flick; }
        ++calls;
    }
    for (Ghost& g : d.out) {
        ++calls;
        if (!end) {
            g.dusk = spike::kLeaving + (float)s / kFadeSteps;
            g.place();
            continue;
        }
        xp_destroy(g.inst);
        g_held -= g.held;
        if (g.own) { xp_unload(g.own); ++g_unloads; }
        Cell& c = g_cells[g.cell];
        if (c.gen == g.gen && c.ghosts) --c.ghosts;
    }
    if (end) d.out.clear();
    return calls;
}
void end_dissolves() {
    for (Dissolve& d : g_dissolves) dissolve_step(d, kFadeSteps);
    g_dissolves.clear();
}
// Before a piece changes again, or its objects go: what it is part of ends now.
void end_dissolves_of(int ci) {
    const Cell& c = g_cells[ci];
    if (!c.dissolving && !c.ghosts) return;
    for (size_t i = 0; i < g_dissolves.size();) {
        Dissolve& d = g_dissolves[i];
        bool of = false;
        for (auto [k, gen] : d.in) of |= k == ci && gen == c.gen;
        for (const Ghost& g : d.out) of |= g.cell == ci && g.gen == c.gen;
        if (!of) { ++i; continue; }
        dissolve_step(d, kFadeSteps);
        if (i + 1 < g_dissolves.size()) g_dissolves[i] = std::move(g_dissolves.back());
        g_dissolves.pop_back();
    }
}
void start_dissolve(Dissolve&& d) {
    if (d.in.empty() && d.out.empty()) return;
    d.t0 = qpc_us() + kReadyS * 1e6;
    if (d.out.empty()) { dissolve_step(d, kFadeSteps); return; }  // nothing was shown there after all
    g_dissolves.push_back(std::move(d));
}
void tick_dissolves() {
    if (g_dissolves.empty()) return;
    if (g_fx[0] < 1 || !g_on || g_day_off) { end_dissolves(); return; }
    const double now = qpc_us();
    int calls = 0;
    size_t kept = 0;  // those that end leave the list, the others keep their order
    for (size_t i = 0; i < g_dissolves.size(); ++i) {  // oldest first
        Dissolve& d = g_dissolves[i];
        if (calls < kDissolveSets && !g_xp_busy && now >= d.t0) {
            const int s = d.length > 0 ? std::min(d.step + 1, (int)((now - d.t0) / (d.length * 1e6 / kFadeSteps)) + 1) : kFadeSteps;
            if (s > d.step && s <= kFadeSteps) calls += dissolve_step(d, s);
            if (d.step >= kFadeSteps) continue;
        }
        if (kept != i) g_dissolves[kept] = std::move(d);
        ++kept;
    }
    g_dissolves.erase(g_dissolves.begin() + kept, g_dissolves.end());
}
// Light-file generation: bumped when the brightness changes, so every band is written again under a new name
// (X-Plane keeps loaded objects by path) and swapped in place while the old one stays on screen.
uint16_t g_wgen = 0;
void band_suffix(char* out, size_t n, int band, uint16_t wg) {
    if (wg) std::snprintf(out, n, "_%d_w%u.obj", band, (unsigned)wg);
    else std::snprintf(out, n, "_%d.obj", band);
}
struct LoadReq { double prio; int cell; int band; bool seen; };
std::vector<LoadReq> g_load_reqs;

// Big data let go of on a worker (freeing a tile's tens of thousands of light lists on X-Plane's main thread
// took up to ~2 s when many tiles went at once, e.g. after a jump).
std::vector<std::shared_ptr<const void>> g_trash;
std::vector<int> g_dying;    // cells of replaced or unloaded tiles, freed a slice per frame
void free_cell(int ci) {
    end_dissolves_of(ci);
    inst_drop(ci);
    Cell& c = g_cells[ci];
    for (auto& o : c.obj)
        if (o) { xp_unload(o); o = nullptr; ++g_unloads; }
    if (c.src) g_trash.push_back(std::move(c.src));
    spike::renew_piece(c);
    g_free_cells.push_back(ci);
}

int alloc_cell() {
    if (!g_free_cells.empty()) {
        int i = g_free_cells.back();
        g_free_cells.pop_back();
        spike::renew_piece(g_cells[i]);
        g_cells[i].alive = true;
        return i;
    }
    g_cells.emplace_back();
    g_spare.push_back(kNever);
    g_cells.back().alive = true;
    return (int)g_cells.size() - 1;
}
// What a frame needs to know of a piece; made when it is first asked for.
double band_jitter(double lat, double lon);
Cell& piece(Node& n) {
    if (n.cell >= 0) return g_cells[n.cell];
    n.cell = alloc_cell();
    Cell& c = g_cells[n.cell];
    c.level = n.level;
    c.size_m = n.size_m;
    c.lat = n.src->lat;
    c.lon = n.src->lon;
    c.h = n.src->h;
    c.radius = n.radius;
    c.top = n.top;
    c.src = n.src;
    c.at = geo::to_ecef(c.lat, c.lon, c.h);
    geo::enu_axes(c.lat, c.lon, c.e, c.n, c.u);
    find_box(c, c.box);
    c.jitter = band_jitter(c.lat, c.lon);
    char name[48];
    std::snprintf(name, sizeof name, "q%d_%d_%d", n.level, n.ix, n.iy);
    c.path = *n.dir + plat::kSep + name;
    c.stamp = g_walk_t;
    return c;
}

void take_loaded(XPLMObjectRef obj, LoadRef* r);
bool holding_back() { return !g_sync_load && (g_hold.on || qpc_us() < g_hold.quiet_until); }
bool swaps_shown(const LoadRef& r) {  // this object takes the place of one that is on screen: a new instance at once
    const Cell& c = g_cells[r.cell];
    return c.alive && c.gen == r.gen && r.wg == c.wg[r.band] && c.obj[r.band] && c.cur == r.band && c.inst;
}
// Loads that came in while X-Plane was busy and would have swapped an instance: taken in a later frame.
std::vector<std::pair<XPLMObjectRef, LoadRef*>> g_late_loads;
void loaded_cb(XPLMObjectRef obj, void* ref) {
    LoadRef* r = (LoadRef*)ref;
    --g_loads_pending;
    g_prof_objload_us += qpc_us() - r->t_req;
    ++g_prof_objloads;
    if (g_xp_busy && !g_sync_load && obj) { g_late_loads.push_back({obj, r}); return; }
    if (holding_back() && obj && swaps_shown(*r)) { g_late_loads.push_back({obj, r}); return; }
    take_loaded(obj, r);
}
void take_late_loads() {
    size_t keep = 0;
    for (size_t i = 0; i < g_late_loads.size(); ++i) {
        const auto l = g_late_loads[i];
        if (g_xp_busy || (holding_back() && swaps_shown(*l.second))) g_late_loads[keep++] = l;
        else take_loaded(l.first, l.second);
    }
    g_late_loads.resize(keep);
}
void take_loaded(XPLMObjectRef obj, LoadRef* r) {
    bool mine = r->cell >= 0 && r->cell < (int)g_cells.size() && g_cells[r->cell].alive && g_cells[r->cell].gen == r->gen;
    if (!obj) ++g_loads_failed;
    else if (!mine) xp_unload(obj);
    else {
        Cell& c = g_cells[r->cell];
        const int b = r->band;
        auto took = [&] {
            if (b == kFarBand) (FarFile&)c.far_now = r->far_file;
            if (b == kLeanBand) { c.lean->now = r->lean; (FarFile&)c.lean->shown = r->lean.glow; c.lean->ver = 0; }
        };
        if (r->wg != c.wg[b]) {  // finished after a brightness change: only a stand-in until the new file loads
            if (c.obj[b]) xp_unload(obj);
            else { c.obj[b] = obj; c.stale[b] = true; took(); }
        } else {
            if (c.ghosts || c.dissolving) end_dissolves_of(r->cell);
            XPLMObjectRef old = c.obj[b];
            if (c.obj[b]) {  // swap in place of the older file: the new instance first, so no frame goes without it
                if (c.cur == b && c.inst) {
                    XPLMInstanceRef ni = make_instance(obj);
                    if (ni) {
                        const bool dis = can_dissolve(c);
                        const float dusk = c.hidden || dis ? 0.0f : c.fade_step <= kFadeSteps ? g_fx[0] * c.fade_step / kFadeSteps : g_fx[0];
                        Dissolve d;
                        if (b == kFarBand && c.far_now.off > 1.2f) d.length = 0.5 * kFadeS;  // the camera changed height fast: no time to lose
                        if (dis) { ghost_out(d, r->cell, old); old = nullptr; }
                        else inst_drop(r->cell);
                        c.inst = ni;
                        took();  // the old one left with its own
                        inst_made(r->cell);
                        place(c, dusk);
                        if (dis) { dissolve_in(d, r->cell); start_dissolve(std::move(d)); }
                        else if (c.fade_step > kFadeSteps) { c.ver_all = g_ver_all; c.ver_flick = g_ver_flick; }
                    } else { inst_drop(r->cell); c.cur = -1; c.must_show = true; g_walk_all = 2; }
                }
                if (old) xp_unload(old);
            }
            c.obj[b] = obj;
            c.stale[b] = false;
            took();
        }
        ++g_loads_done;
    }
    if (mine) { g_cells[r->cell].loading[r->band] = false; g_spare[r->cell] = 0; wake(g_cells[r->cell]); }
    delete r;
}

XPLMDrawInfoDouble_t cell_pose(const Cell& c) {
    double x, y, z;
    XPLMWorldToLocal(c.lat, c.lon, c.h, &x, &y, &z);
    const Vec3 &e = c.e, &n = c.n, &u = c.u, &O = c.at;
    auto w2l = [](const Vec3& p) {
        double la, lo, hh, a, b, d;
        geo::from_ecef(p, la, lo, hh);
        XPLMWorldToLocal(la, lo, hh, &a, &b, &d);
        return Vec3{a, b, d};
    };
    const double s = 1000.0;
    Vec3 ax[3] = {e, u, n * -1.0};
    geo::Mat3 R;
    for (int k = 0; k < 3; ++k) {
        Vec3 d = (w2l(O + ax[k] * s) - w2l(O - ax[k] * s)) * (1.0 / (2 * s));
        R.m[k][0] = d.x; R.m[k][1] = d.y; R.m[k][2] = d.z;
    }
    orient::HPR hpr = orient::decompose(R);
    XPLMDrawInfoDouble_t di;
    di.structSize = sizeof di;
    di.x = x; di.y = y; di.z = z;
    di.heading = hpr.heading_deg;
    di.pitch = hpr.pitch_deg;
    di.roll = hpr.roll_deg;
    return di;
}

// X-Plane moves its local origin now and then; it publishes the origin's lat/lon. Cached local positions
// are recomputed only when that changes (a far reference point jitters and forced it every frame).
size_t g_origin_resets = 0;
void catch_up(Cell& c);
void check_origin() {
    double la = XPLMGetDataf(dr_lat_ref), lo = XPLMGetDataf(dr_lon_ref);
    if (std::isnan(g_ref_x) || la != g_ref_y || lo != g_ref_z) {
        g_ref_x = 0; g_ref_y = la; g_ref_z = lo;
        for (auto& c : g_cells) { catch_up(c); c.pos_ok = c.pose_ok = false; }
        g_walk_all = 1;
        end_dissolves();
        ++g_origin_resets;
    }
}

bool passing_by();
double g_craft_x = 0, g_craft_y = 0, g_craft_z = 0;  // the aircraft, or the middle of the round if the camera has left it (local)
Eye g_from;  // of this frame
void take_eye() { g_from = {g_cx, g_cy, g_cz, g_craft_x, g_craft_y, g_craft_z, fixed_lights(), passing_by()}; }
// Nearest distance from the camera to anything in the cell (centre distance minus its radius).
void cell_near(Cell& c, const Eye& e) {
    if (!c.pos_ok) { XPLMWorldToLocal(c.lat, c.lon, c.h, &c.lx, &c.ly, &c.lz); c.pos_ok = true; }
    double dx = c.lx - e.cx, dy = c.ly - e.cy, dz = c.lz - e.cz;
    c.near_m = std::max(0.0, std::sqrt(dx * dx + dy * dy + dz * dz) - c.radius);
    c.tree_m = c.edge_m = c.near_m;
    if (e.fixed) {  // the pieces are those of a camera at the aircraft; smaller only where the camera comes down close to them
        const double ax = c.lx - e.ax, ay = c.ly - e.ay, az = c.lz - e.az;
        c.edge_m = std::max(0.0, std::sqrt(ax * ax + ay * ay + az * az) - c.radius);
        c.tree_m = std::min(e.passing ? 1e12 : std::max(c.near_m, 5 * c.near_m - 15000), c.edge_m);
    }
}
// Walks went past the piece since they last looked at it: its times and distances as if they had not.
void catch_up_times(Cell& c) {
    const Walked& w = *c.tw;
    if (c.marks & kStamped) c.stamp = std::max(c.stamp, w.t);
    if (c.marks & kAsked) c.sky_t = w.t;
    if (c.marks & kNear) {
        c.split_t = w.t;
        if (w.eye.fixed) { cell_near(c, w.eye); c.split_cam = c.tree_m < c.edge_m; }
    }
    c.walk_t = w.t;
}
void catch_up(Cell& c) {
    if (!c.in || c.walk_t == c.tw->t) return;
    catch_up_times(c);
    cell_near(c, c.tw->eye);
}
double stamp_of(const Cell& c) { return c.in && (c.marks & kStamped) ? std::max(c.stamp, c.tw->t) : c.stamp; }
double sky_t_of(const Cell& c) { return c.in && (c.marks & kAsked) ? c.tw->t : c.sky_t; }

// Each piece moves its band edges by up to +-15 % (fixed per place), so a change of detail is a ragged zone
// rather than a straight line across a city that follows the camera (1.2 testing).
double band_jitter(double lat, double lon) {
    uint32_t hsh = (uint32_t)std::lround(lat * 4096.0) * 2654435761u ^ (uint32_t)std::lround(lon * 4096.0) * 2246822519u;
    hsh ^= hsh >> 15;
    hsh *= 2246822519u;
    hsh ^= hsh >> 13;
    return 1.0 + 0.15 * ((hsh & 0xFFFF) / 32767.5 - 1.0);
}
int want_band(const Cell& c) {
    int lo = 0, hi = kFarBand;
    for (int b = lo; b < hi; ++b) {
        double edge = kBands[b].far_m * c.jitter;
        if (c.want >= 0) edge *= (b < c.want) ? (1 - kHyst) : (1 + kHyst);
        if (c.near_m < edge) return b;
    }
    return hi;
}

// Where the camera may be next. An outside view swings around the aircraft by kilometres in a second; files written for the
// place it was at were written again at every swing, and the city never came to rest (2.0 testing: a tenth of its blocks
// changed every second). So with an outside view far files are written for the whole round instead: from straight above,
// from four sides and from the aircraft itself, as far out as the camera has been in the last minute, in three wide steps. They depend on the round
// alone, not on where the camera is in it: pieces of any size and age fit each other, and nothing changes while it swings.
// The smallest round is there already in flight, before anyone looks from outside. A camera that left the aircraft
// altogether: the places it has been. In the cockpit near the ground: only the camera, as it is.
constexpr double kBeenS = 60.0, kRoundFromM = 400.0, kRoundM = 12000.0;
constexpr double kLeaveM = 1000.0;  // only this far out it has left the aircraft: around 400 m the whole city changed with every turn of the wheel (user's flight, 2026-12-29)
constexpr double kRoamM = 18000.0;  // how far the camera may go to the side before the round goes with it
constexpr float kRoundCoarse = 1.35f;  // lamps a little further apart in it (still about a pixel), or it would take a third more of them
XPLMDataRef dr_agl = nullptr, dr_elev = nullptr;  // aircraft: height above the ground, above sea level
extern double g_rush_t;
Vec3 g_middle;              // of the round (earth frame): the aircraft, or a place near a camera that left it
bool g_middle_own = false;  // the second
// The camera is back at the aircraft. The lights for all around it are too bright from there: they hold the streets one sees from
// high above, and seen flat those pile up to a white band at the horizon (user's picture, 2026-12-23: 40 of 255 levels too bright).
// So the view gets its own files again, and the ones for outside stay ready.
constexpr double kOutsideS = 180.0;  // a look from the cockpit in between does not end it
struct Been {
    Vec3 at[spike::FarView::kMaxAlso];
    int n = 0;
    bool round = false;  // FarView::round
    float coarse = 1;    // times FarView::alpha
    bool outside = false;  // someone looks from outside: files for it are wanted soon
    Vec3 mid;
};
Vec3 g_fly;                // velocity of the aircraft, m/s, over the last second (tick_camera)
std::deque<Been> g_been(1);       // every set there was: files are written with one of them (Cell::been)
uint32_t g_been_first = 0;        // the number of g_been.front()
uint32_t g_view_ver = 1;          // goes up when the camera has moved or the places changed: pieces are looked at again
double g_high_alt = 0;            // the highest of them: how far out lights are drawn
struct Trail { Vec3 at; double alt, t, r; };  // r: distance to the aircraft
std::vector<Trail> g_trail;
void tick_been(double now, const Vec3& craft, double craft_alt) {
    const Vec3 c = g_cam_ecef, from = c - craft;
    const double away = std::sqrt(from.dot(from));
    static Vec3 ver_at;
    auto far_from = [](const Vec3& a, const Vec3& b, double m) { const Vec3 d = a - b; return d.dot(d) > m * m; };
    if (!g_trail.empty() && far_from(c, g_trail.back().at, 60000)) g_trail.clear();  // another place altogether
    if (g_trail.empty() || far_from(c, g_trail.back().at, 100)) g_trail.push_back({c, g_cam_alt, now, away});
    else { g_trail.back().t = now; g_trail.back().r = std::min(g_trail.back().r, away); }  // it rests: this place stays the newest
    if (now - g_trail.front().t > kBeenS * 1e6) g_trail.erase(g_trail.begin(), std::find_if(g_trail.begin(), g_trail.end(), [&](const Trail& t) { return now - t.t <= kBeenS * 1e6; }));
    // With a round, the lamps of a piece do not hang on where the camera is in it, only their strength far out does.
    if (!(g_been.back().round && g_been.back().outside) && far_from(c, ver_at, g_been.back().round ? std::max(300.0, 0.1 * g_cam_alt) : 300.0)) { ver_at = c; ++g_view_ver; }
    Vec3 e, n, u;
    geo::enu_axes(g_cam_lat, g_cam_lon, e, n, u);
    double top[6];
    int best[6];
    std::fill(top, top + 6, -1e18);
    for (int i = 0; i < (int)g_trail.size(); ++i) {
        const Vec3 d = g_trail[i].at - c;
        const double k[6] = {g_trail[i].alt, -g_trail[i].alt, d.dot(e), -d.dot(e), d.dot(n), -d.dot(n)};
        for (int j = 0; j < 6; ++j) if (k[j] > top[j]) { top[j] = k[j]; best[j] = i; }
    }
    g_high_alt = std::max(g_cam_alt, top[0]);
    double r = 0;
    for (const Trail& t : g_trail) r = std::max(r, t.r);
    Been b;
    double same = std::max(200.0, 0.12 * std::max(0.0, g_cam_alt));  // closer to the camera or another one: tells nothing new
    // The middle of the round is the aircraft. A camera that leaves it takes the round along, in long steps.
    Vec3& middle = g_middle;
    static bool outside = false;
    bool& own = g_middle_own;
    static double out_t = -1e18;
    auto beside = [&](const Vec3& p) { const Vec3 d = c - p; const double h = d.dot(u); return std::sqrt(std::max(0.0, d.dot(d) - h * h)); };
    const double from_craft = beside(craft);
    if (from_craft < (own ? 0.8 : 1.0) * kRoamM) { own = false; middle = craft; }
    // While it is fast nothing follows it, or the city would be made again every few seconds, for places it has left by then
    // (user's flight, 2026-12-23: 4,879 pieces at once instead of 1,602). Very far out it must, or there would be no lights.
    else if ((!own || beside(middle) > 0.6 * kRoamM) && (now - g_rush_t > 2.5e6 || beside(middle) > std::clamp(0.5 * g_vis_radius, kRoamM, 3 * kRoamM))) { own = true; middle = craft + (from - u * from.dot(u)); }
    const double agl = dr_agl ? XPLMGetDataf(dr_agl) : 0.0;
    static bool aloft = false;
    if (agl > 1200) aloft = true; else if (agl < 800) aloft = false;
    static double away_t = -1e18;
    if (away > (g_at_craft ? kLeaveM : kRoundFromM)) away_t = now;
    g_at_craft = now - away_t > 1.5e6;
    if (r > kRoundFromM) out_t = now;
    outside = now - out_t < kOutsideS * 1e6;
    if (outside || aloft) {
        r = kRoundM;
        same = 0.2 * r;  // the aircraft flies on: a new round now and then
        geo::enu_axes(g_cam_lat, g_cam_lon, e, n, u);
        b.round = true;
        b.coarse = kRoundCoarse;
        b.outside = outside;
        const double up = std::min(r, std::max(500.0, 14000.0 - craft_alt)), side = std::max(0.34 * r - agl, -0.34 * r);  // above the aircraft
        b.mid = middle + u * (0.5 * (up + side));
        b.at[b.n++] = middle + u * up;
        b.at[b.n++] = middle;  // and from close by: all the lamps right around it
        for (const Vec3& to : {e, e * -1.0, n, n * -1.0}) b.at[b.n++] = middle + to * (0.94 * r) + u * side;
    } else if (r > kRoundFromM)
        for (int j = 0; j < 6; ++j) {
            const Vec3& p = g_trail[best[j]].at;
            bool fresh = far_from(p, c, same);
            for (int i = 0; i < b.n; ++i) fresh &= far_from(p, b.at[i], same);
            if (fresh) b.at[b.n++] = p;
        }
    // A new set only if a place in it is new, or one is gone.
    const Been& old = g_been.back();
    if (b.round && old.round) {
        bool still = true;
        for (int i = 0; i < b.n; ++i) still &= !far_from(b.at[i], old.at[i], same);
        if (still) { g_been.back().outside = b.outside; return; }
    }
    auto covered = [&](const Been& in, const Been& by) {
        for (int i = 0; i < in.n; ++i) {
            bool found = !far_from(in.at[i], c, same);
            for (int k = 0; k < by.n; ++k) found |= !far_from(in.at[i], by.at[k], same);
            if (!found) return false;
        }
        return true;
    };
    if (!b.round && !old.round && covered(b, old) && covered(old, b)) return;
    g_been.push_back(b);
    ++g_view_ver;
    if (g_been.size() > 20000) { g_been.pop_front(); ++g_been_first; }
}
// The lights are fixed: seen from outside, nothing about a piece hangs on where the camera is (user: "make the lights fixed from
// ALL positions"; one flight wrote 33,000 files for 1,000 pieces, nearly all because the camera had moved).
bool fixed_lights() { return g_been.back().round && g_been.back().outside; }
float g_spot = 0.0006f;                // spike::SpotView::spot for the view as it is now
float g_wide = 1;                      // spike::wide_view, see tick_wide
double g_zoom_t = -1e18;               // when the zoom last changed
bool g_zoom_new = false;
// How close together lamps may look in a far file before they become one, for the view as it is now.
// Around an outside view the towns past 25 km get finer lights, or they are rows of single dots; past 120 km, where the haze takes
// most of the light, a little coarser ones again. By the distance from the middle, so that the camera changes nothing.
float far_spot_now(const Cell& c) {
    float px = g_qspec.swing;
    if (g_been.back().round) px = spike::fixed_spot(g_qspec, (c.at - g_been.back().mid).len());
    return g_spot * px / g_qspec.spot;
}
// The picture is zoomed in or out so much that the far file has clearly too few lamps, or far too many.
float zoomed(const Cell& c) {  // 0: no
    const float k = c.far_spot > 0 && g_walk_t - g_zoom_t > 1e6 ? far_spot_now(c) / c.far_spot : 1;
    return k < 1 / 1.6f || k > 2 ? k : 0;
}
// Nearest and farthest the camera may be from a piece.
void reach_of(const Cell& c, double& lo, double& hi) {
    lo = c.near_m; hi = c.near_m + 2 * c.radius;
    const Been& b = g_been.back();
    if (!b.round) return;
    const Vec3& O = c.at;
    const double d = (O - b.at[1]).len();  // from the middle
    lo = std::min(lo, std::max(0.0, d - kRoamM - c.radius));
    hi = std::max(hi, d + kRoamM + c.radius);
}
uint8_t far_states(const Cell& c) {
    double lo, hi;
    reach_of(c, lo, hi);
    uint8_t s = spike::glow_states(lo, hi, g_ground_mid);
    // Far out only the second strength, unless it changes much between a low camera and one high above the round.
    if (s == spike::kGlowFar && g_been.back().round && spike::glow_far(lo + kRoamM, (float)std::min(1.0, 14000 / (lo + kRoamM)), g_ground_mid) > 1.25) s = kBothStates;
    return s;
}
void add_been(const Cell& c, spike::FarView& v, const Been& b) {
    if (b.n == 0) return;
    const Vec3 &e = c.e, &n = c.n, &u = c.u, &O = c.at;
    for (int i = 0; i < b.n; ++i) { const Vec3 d = b.at[i] - O; v.also[i] = {(float)d.dot(e), (float)d.dot(u), (float)-d.dot(n)}; }
    v.n_also = b.n;
    v.alpha *= b.coarse;
    v.round = b.round;
    if (b.round) { const Vec3 d = b.mid - O; v.mid = {(float)d.dot(e), (float)d.dot(u), (float)-d.dot(n)}; }
}

// The camera in the piece's own frame, with the quality: what decides which of its far lamps are drawn.
spike::FarView far_view(const Cell& c) {
    const Vec3 d = g_cam_ecef - c.at;
    spike::FarView v;
    v.x = d.dot(c.e); v.y = d.dot(c.u); v.z = -d.dot(c.n);
    v.alpha = g_qspec.alpha;
    v.rows = g_qspec.rows;
    v.power = g_far_power.load();
    v.ground_mid = (float)g_ground_mid;
    v.wide = g_wide;
    return v;
}
spike::FarView full_view(const Cell& c) {  // with the places the camera has been, or may be in a moment
    spike::FarView v = far_view(c);
    add_been(c, v, g_been.back());
    return v;
}
// The same when everything has flown on by `by` (in the piece's frame). Places it has been to stay where they are.
spike::FarView flown_on(spike::FarView v, const spike::FarView::At& by) {
    v.x += by.x; v.y += by.y; v.z += by.z;
    if (v.round) {
        v.mid.x += by.x; v.mid.y += by.y; v.mid.z += by.z;
        for (int i = 0; i < v.n_also; ++i) { v.also[i].x += by.x; v.also[i].y += by.y; v.also[i].z += by.z; }
    }
    return v;
}
// How far a file may be for places ahead: the light of a city hangs on how many of its lamps are drawn, so the lamps wanted at
// both ends of the way must be nearly the same. Shortens `way` until they are.
void same_look(const spike::FarView& from, spike::FarView::At& way, float more, float less) {
    for (int i = 0; i < 6; ++i) {
        const spike::ViewChange ch = spike::view_change(from, flown_on(from, way));
        const float over = std::max(ch.more / more, ch.less / less);
        if (over <= 1.02f) return;
        const float k = std::max(0.1f, 0.97f / over);
        way = {way.x * k, way.y * k, way.z * k};
    }
}
spike::FarView::At in_frame(const Cell& c, const Vec3& v) {  // a direction, in the piece's own frame
    return {(float)v.dot(c.e), (float)v.dot(c.u), (float)-v.dot(c.n)};
}
// ---- lean files ----
// How the camera moves decides whether a lean file is worth writing: by itself or with the aircraft, and where to.
constexpr double kLeanBeside = 0.03, kLeanAheadS = 45.0, kLeanAheadMost = 0.3;  // the places a file is for: shares of the distance, seconds of flight
constexpr double kLeanSpareS = 4.0;    // the next file is asked for this long before the camera leaves them...
constexpr double kLeanStirS = 4.0;     // seconds ahead while the camera moves by itself: it soon goes another way
// A file stays on screen until the next one is there, this far from its places: by then lamps on one spot are at most about one
// more spot apart. Going back to every lamp instead showed another city, with four times the lights (user's flight, 2026-12-23).
constexpr double kHoldBeside = 0.15, kHoldHeight = 1.5;  // share of the distance; times higher or lower
constexpr float kHoldGlow = 1.6f, kTakeNew = 0.6f;  // kTakeNew: share of all this for one to change over to
// Only while the camera moves by itself, and until the files for where it stopped are there. In flight the next file comes in
// time, and a piece that keeps an old one gets too bright (up to 1.7 times, flight_d).
constexpr double kLeanUseS = 2.0;      // not worth it for a camera that is away sooner: the far files do for all of a swing
constexpr double kHoldAfterS = 6.0;
constexpr double kJumpM = 500, kJumpMs = 30000;  // so far in one frame, and faster than any swing of an outside view (m/s): the camera did not fly there
constexpr double kLeapM = 100, kLeapMs = 300;  // so many metres (and m/s) off where it was flying to: the aircraft was put somewhere else
constexpr double kDragMs = 1200;  // m/s: pulled along slowly (or time runs 16 x as fast)
constexpr float kLeanOff = 1.6f;       // in flight: this many times as far beside its places as a new one may be
constexpr double kRush = 150.0;        // m/s: faster than this a camera is gone again before finer pieces near it are of use
double g_rush_t = -1e18;
double g_stir_t = -1e18;               // when the camera last moved by itself
constexpr float kLeanLight = 1.15f;    // a change of the glow within them that needs both strengths
constexpr double kLeanPerS = 250;      // files asked for in a second: as many as X-Plane loaded in a user's flight (254)
Vec3 g_way, g_cam_up, g_cam_fwd;       // velocity of the camera, m/s; up and the way it looks (earth frame)
double g_stir = 0;                     // how fast it moved lately by itself, neither at rest nor carried by the aircraft
double g_view_half = 1;                // half the view, corner to corner, radians
uint32_t g_lean_ver = 1;               // goes up when the camera moved or zoomed: lean files are looked at again
double g_lean_budget = 0;              // lean files that may be asked for this frame
double g_cam_dt = 0;                   // seconds since the last frame
// An outside view close to the aircraft, turned with the mouse: where it goes next lies around the aircraft, not ahead of the camera.
// Files for the place it was at were of no use after every turn, and each piece changed twice: to its far file, and to a new one
// when the camera was at rest (user's landing, 2026-12-29: 60 to 100 pieces a second, 200,000 to 400,000 lights held and back). So
// while it is turned the files are for all the places around the aircraft where it has been in the last minute, or soon may be.
struct Ring { double r = 0, mid = 0, half = 0; };  // metres to the side, 0: none; its middle above the aircraft; up and down from there
Ring g_ring;
Vec3 g_craft_at;  // the aircraft (earth frame)
bool g_inside = true;  // the camera is in or at the aircraft
constexpr double kRingS = 60.0, kRingLeast = 25.0;
void tick_ring(double now, const Vec3& craft) {
    struct Been { double side = 0, up = 0, down = 0; };
    static Been last, before;
    static double turn_t = -1e18;
    g_craft_at = craft;
    const Vec3 d = g_cam_ecef - craft;
    const double away = d.len(), up = d.dot(g_cam_up);
    g_inside = away < kRingLeast;
    if (now - turn_t > kRingS / 2 * 1e6) { before = last; last = {}; turn_t = now; }
    if (!g_at_craft || g_inside || now - g_stir_t > kRingS * 1e6) { g_ring = {}; if (!g_at_craft) before = last = {}; return; }
    last.side = std::max(last.side, away); last.up = std::max(last.up, up); last.down = std::min(last.down, up);
    auto step = [](double m) { return 40 * std::pow(1.4, std::ceil(std::log(std::max(m, 40.0) / 40) / std::log(1.4) - 1e-6)); };  // seldom another one
    const double r = step(std::max(last.side, before.side)), agl = dr_agl ? (double)XPLMGetDataf(dr_agl) : 0.0;
    const double hi = step(std::max({last.up, before.up, 0.5 * r})), lo = std::max(std::min({last.down, before.down, -0.2 * r}), -std::max(0.0, agl - 2));
    g_ring = {r, 0.5 * (hi + lo), std::max(15.0, 0.55 * (hi - lo))};
}
Vec3 drift() { return g_ring.r > 0 ? g_fly : g_way; }  // where the places the camera may be go
// spike::SpotView::spot for the view as it is now.
float view_spot() {
    // A headset has finer pixels than its window says; a Mac with a Retina screen may report half of its real ones.
    const double fov = std::clamp(dr_fov ? (double)XPLMGetDataf(dr_fov) : 72.5, 2.0, 150.0) * geo::kDeg;
    const int w = dr_win_w ? XPLMGetDatai(dr_win_w) : 0, h = dr_win_h ? XPLMGetDatai(dr_win_h) : 0;
    static int asked_w = -1, asked_h = -1;
    static double real = 1;
    if (w != asked_w || h != asked_h) {  // at the start, and when the window changes
        asked_w = w; asked_h = h;
        const double was = real;
        real = plat::screen_scale();
        if (real != was) log("stream: the screen has %.2f real pixels for each one X-Plane may tell (window %dx%d)", real, w, h);
    }
    const float spot_px = g_qspec.spot;
    float spot = (float)(spot_px * 2 * std::tan(fov / 2) / (std::max(w, 1280) * real));
    if (dr_vr && XPLMGetDatai(dr_vr)) spot = std::min(spot, spot_px * 0.00045f);
    return spot;
}
// The far files hold their strengths for one width of the view. Another one makes all of them new, so a look through the zoom does
// not count: only a width that is clearly another one, and stays.
constexpr double kWideS = 15.0;
constexpr float kWideOther = 1.5f;
void refresh_light_files(bool far_only = false);
void tick_wide(double now) {
    static double same_t = 0;
    static bool known = false;
    const float wide = spike::wide_view(view_spot() / g_qspec.spot);
    if (!known) { known = true; g_wide = wide; }  // (before the first file)
    if (std::max(wide, g_wide) < kWideOther * std::min(wide, g_wide)) { same_t = now; return; }
    if (now - same_t < kWideS * 1e6) return;
    log("stream: the view is %.0f degrees wide: far lights x%.2f (x%.2f before)", dr_fov ? XPLMGetDataf(dr_fov) : 72.5f, wide, g_wide);
    g_wide = wide;
    same_t = now;
    refresh_light_files(true);
}
void tick_camera(double now, const Vec3& craft) {
    static Vec3 cam0, craft0, at;
    static double t0 = 0;
    const double dt = std::clamp((now - t0) / 1e6, 1e-3, 1.0);
    t0 = now;
    g_cam_dt = dt;
    const Vec3 v = (g_cam_ecef - cam0) * (1 / dt), f = (craft - craft0) * (1 / dt);
    const double went = (g_cam_ecef - cam0).len();
    if (std::isfinite(went)) g_went += went;
    if (went > std::max(kJumpM, kJumpMs * dt)) g_jump_t = now;
    // The slider of a replay moves both at once. By what its speed does not explain: the frame it happens in may take long.
    const bool leap = (craft - craft0 - g_fly * dt).len() > std::max(kLeapM, kLeapMs * dt);
    if (f.len() > kDragMs) g_leap_t = now;
    if (leap) g_jump_t = g_leap_t = now;
    cam0 = g_cam_ecef; craft0 = craft;
    const double k = 1 - std::exp(-dt / 1.0);
    if (v.len() < 2000 && !leap) g_way = g_way + (v - g_way) * k;
    if (f.len() < 2000 && !leap) g_fly = g_fly + (f - g_fly) * k;
    g_stir = std::max(std::min({v.len(), (v - f).len(), (v - g_fly).len(), 2000.0}), g_stir * std::exp(-dt / 0.6));
    if (g_stir > 20) g_stir_t = now;
    if (g_stir > kRush) g_rush_t = now;
    g_cam_up = g_cam_ecef * (1 / std::max(1.0, g_cam_ecef.len()));
    const double fov = std::clamp(dr_fov ? (double)XPLMGetDataf(dr_fov) : 72.5, 2.0, 150.0) * geo::kDeg;
    const int w = dr_win_w ? XPLMGetDatai(dr_win_w) : 0, h = dr_win_h ? XPLMGetDatai(dr_win_h) : 0;
    const float spot = view_spot();
    tick_wide(now);
    if (std::fabs(spot / g_spot - 1) > 0.01f) { g_zoom_t = now; ++g_lean_ver; g_zoom_new = true; }
    else if (g_zoom_new && now - g_zoom_t > 1.1e6) { g_zoom_new = false; ++g_view_ver; }  // (zoomed)
    g_spot = spot;
    g_view_half = std::atan(std::tan(fov / 2) * std::hypot(1.0, w > 0 && h > 0 ? (double)h / w : 1.0));
    XPLMCameraPosition_t cp{};
    XPLMReadCameraPosition(&cp);
    Vec3 e, n, u;
    geo::enu_axes(g_cam_lat, g_cam_lon, e, n, u);
    const double hd = cp.heading * geo::kDeg, pt = cp.pitch * geo::kDeg;
    g_cam_fwd = (e * std::sin(hd) + n * std::cos(hd)) * std::cos(pt) + u * std::sin(pt);
    const Vec3 m = g_cam_ecef - at;
    if (m.dot(m) > 25) { at = g_cam_ecef; ++g_lean_ver; }
}
// ---- as far as X-Plane draws ----
// X-Plane leaves out every object that lies as a whole more than 100 km straight ahead (in haze: twice the visibility and 1.5 km).
// Seen from high up, the far lights so ended in boxes that came and went as the camera turned (user's video, 2026-12-27). An
// object that begins closer is drawn, all of it. So the file of a piece out there has one light more, far too weak to see, on the
// way from the camera to the piece and well inside that limit. It does until the camera is too far from it; then the file is
// written again, as for any other view it was not made for.
constexpr double kXpFarM = 100000.0, kXpFarLeast = 20000.0;  // (in fog as thick as that nothing out there is seen)
constexpr double kReachFrom = 0.8;                        // shares of the limit: files get one from here on (the piece's far side),
constexpr double kReachAt = 0.5, kReachAtLean = 0.75;     // that far from the camera (lean files are soon written again anyway),
constexpr double kReachDue = 0.88, kReachMost = 0.96;     // written again when the camera is this far from it; of no use
double g_xp_far = kXpFarM;  // the limit now, metres; 0: does not matter
void tick_reach() {
    const double vis = dr_vis ? XPLMGetDataf(dr_vis) : 0;
    double far_m = vis > 0 ? std::min(kXpFarM, 2 * vis + 1500) : kXpFarM;
    if (far_m < kXpFarLeast) far_m = 0;
    static Vec3 at;
    const Vec3 d = g_cam_ecef - at;
    const bool other = std::fabs(far_m - g_xp_far) > 0.02 * kXpFarM || (far_m == 0) != (g_xp_far == 0);
    if (!other && d.dot(d) < 4000.0 * 4000.0) return;
    if (other) { g_xp_far = far_m; ++g_lean_ver; }
    at = g_cam_ecef;
    ++g_view_ver;
}
// Would X-Plane draw the piece with this file, from here? share: of the limit, kReachDue or kReachMost.
bool reaches(const Cell& c, const FarFile& f, double share) {
    if (c.near_m + 2 * c.radius < share * g_xp_far || g_xp_far <= 0) return true;
    const Vec3 d{g_cam_ecef.x - f.reach[0], g_cam_ecef.y - f.reach[1], g_cam_ecef.z - f.reach[2]};
    return f.has_reach && d.dot(d) < share * share * g_xp_far * g_xp_far;
}
void set_reach(const Cell& c, Job& j, FarFile& f, double share) {
    f.has_reach = j.has_reach = g_xp_far > 0 && c.near_m + 2 * c.radius > kReachFrom * g_xp_far;
    if (!f.has_reach) return;
    const Vec3 way = c.at - g_cam_ecef, p = g_cam_ecef + way * std::min(1.0, share * g_xp_far / std::max(1.0, way.len()));
    f.reach[0] = (float)p.x; f.reach[1] = (float)p.y; f.reach[2] = (float)p.z;
    const spike::FarView::At q = in_frame(c, p - c.at);
    j.reach[0] = q.x; j.reach[1] = q.y; j.reach[2] = q.z;
}
// ---- pieces behind hills ----
// A piece with ground between all of its lamps and the camera is not shown: its files stay loaded, only the instance goes.
// Looked at from where the camera is and from where it will be in a few seconds, both a little higher than they are, on a
// worker; so a piece is back before it comes into sight. When in doubt it is in sight.
constexpr double kSkyAheadS = 4.0, kSkyAheadMost = 1500.0;
constexpr double kSkyHideS = 3.0;  // it goes when it has been hidden for so long
spike::Skyline::Tiles g_hills;
bool g_hills_new = false;
uint32_t g_hills_ver = 1;       // goes up when ground was added
std::shared_ptr<const SkyWork> g_sky;
bool g_sky_busy = false;
int g_sky_new = 0;              // pieces not looked at before that may be looked at here this frame
std::vector<SkyWork::Piece> g_sky_pieces;  // pieces the walk asked about: each look goes through all of them (and has them meanwhile;
                                           // those asked about for the first time wait here for the next)
SkyWork::Piece sky_piece(int ci) {
    const Cell& c = g_cells[ci];
    const double n = 1 << c.level;
    return {ci, c.gen, std::floor(c.lat * n) / n, std::floor(c.lon * n) / n, 1 / n, c.top, 0};
}
void sky_result(Cell& c, uint8_t hid) {
    const uint8_t was = c.hill;
    if (!hid || (hid == 1 && c.hill != kBehind)) c.hill = c.hill == kBehind || (c.hill == kBack && c.cur < 0) ? kBack : kInSight;
    else if (c.hill != kBehind && c.hill != kMaybe) { c.hill = c.cur < 0 ? kBehind : kMaybe; c.hill_t = g_walk_t; }
    if (c.hill != was) wake(c);
}
bool behind_hill(int ci) {
    Cell& c = g_cells[ci];
    if (fixed_lights()) { c.hill = c.cur < 0 && c.hill == kBehind ? kBack : kInSight; return false; }
    c.sky_t = g_walk_t;
    c.marks |= kAsked;
    if (!c.sky) {
        if (!g_sky || g_sync_load || g_sky_new <= 0) return false;
        --g_sky_new;
        c.sky = true;
        SkyWork::Piece p = sky_piece(ci);
        p.hid = g_sky->hidden(p);
        sky_result(c, p.hid);
        g_sky_pieces.push_back(p);
    }
    if (c.hill == kBack && c.cur >= 0) c.hill = kInSight;
    if (c.hill == kMaybe && g_walk_t - c.hill_t > kSkyHideS * 1e6 && g_stir < 20) c.hill = kBehind;
    return c.hill == kBehind && !g_sync_load;
}
void take_sky(std::shared_ptr<SkyWork> w) {
    g_sky_busy = false;
    for (const uint32_t i : w->changed) {  // (going through all of them, thousands, was up to 3 ms)
        const SkyWork::Piece& p = w->pieces[i];
        Cell& c = g_cells[p.cell];
        if (c.alive && c.gen == p.gen) sky_result(c, p.hid);
    }
    w->pieces.insert(w->pieces.end(), g_sky_pieces.begin(), g_sky_pieces.end());
    g_sky_pieces = std::move(w->pieces);
    w->pieces.clear();
    g_trash.push_back(std::exchange(g_sky, std::move(w)));  // (megabytes: a worker frees them)
}
// Asks for a new look at the ground whenever the camera has moved.
void tick_sky(double now) {
    static Vec3 at;
    static double asked = 0, at_h = 0, cam_h = 0;
    static Vec3 cam0, v;
    // The camera's speed over the last tenths of a second: g_way is too slow for a swing.
    const Vec3 v1 = (g_cam_ecef - cam0) * (1 / g_cam_dt);
    cam0 = g_cam_ecef;
    v = v1.len() < 5000 ? v + (v1 - v) * (1 - std::exp(-g_cam_dt / 0.15)) : Vec3{};
    cam_h = g_cam_alt;
    if (g_sky_busy || g_hills.empty() || !g_on || g_day_off || g_sync_load) return;
    const Vec3 m = g_cam_ecef - at;
    const bool new_ground = g_hills_new && now - asked > 2e6;
    if (!new_ground && m.dot(m) < 40 * 40 && std::fabs(cam_h - at_h) < 5) return;
    if (now - asked < (g_stir < 20 ? 0.5e6 : 0.1e6)) return;
    asked = now;
    at = g_cam_ecef;
    at_h = cam_h;
    g_hills_new = false;
    auto w = std::make_shared<SkyWork>();
    w->tiles = g_hills;
    w->far_m = g_vis_radius + 20000;
    // An outside view can go up any moment.
    const double up = g_been.back().outside ? 40 : 15;
    w->eye[0] = {g_cam_lat, g_cam_lon, cam_h + up};
    Vec3 way = v * kSkyAheadS;
    if (const double l = way.len(); l > 30) {
        if (l > kSkyAheadMost) way = way * (kSkyAheadMost / l);
        SkyWork::Eye& e = w->eye[1];
        geo::from_ecef(g_cam_ecef + way, e.lat, e.lon, e.h);
        e.h += up;
        w->n = 2;
    }
    // Those nobody asks about any more go, an eighth of them looked at each time.
    static size_t cursor = 0;
    for (size_t k = g_sky_pieces.size() / 8 + 1; k > 0 && !g_sky_pieces.empty(); --k) {
        SkyWork::Piece& p = g_sky_pieces[cursor % g_sky_pieces.size()];
        Cell& c = g_cells[p.cell];
        const bool same = c.alive && c.gen == p.gen;
        if (same && now - sky_t_of(c) < 2e6) { ++cursor; continue; }
        if (same) { c.sky = false; c.hill = kInSight; wake(c); }
        p = g_sky_pieces.back();
        g_sky_pieces.pop_back();
    }
    w->pieces = std::move(g_sky_pieces);
    g_sky_pieces.clear();
    Job j;
    j.type = J_SKY;
    j.prio = -1;
    j.sky = std::move(w);
    g_sky_busy = true;
    push_job(std::move(j));
}
// ---- lamps behind the ground, one by one ----
// A piece in sight can still have most of its lamps behind the ground: seen from a runway in Los Angeles, four of five. While
// the camera is slow (parked, taxiing, hovering, an outside view at rest), lean files leave those out. When it leaves the
// place they were made for, the far file with every lamp is there at once.
constexpr double kCutMps = 15.0, kCutRestS = 3.0;  // slow, and for so long
std::shared_ptr<const CutWork> g_cut;
bool g_cut_busy = false;
double cut_off(const Vec3& at, double above, const Vec3& cam) {  // 1: at the edge of the places around `at`
    const Vec3 d = cam - at;
    const double up = d.dot(g_cam_up);
    return std::max(up / above, std::sqrt(std::max(0.0, d.dot(d) - up * up)) / spike::HillCut::kBeside);
}
double cut_off() { return std::max(cut_off(g_cut->at, g_cut->cut.above, g_cam_ecef), cut_off(g_cut->at, g_cut->cut.above, g_cam_ecef + g_way * kLeanSpareS)); }
void tick_cut(double now) {
    static double asked = 0, hills_t = 0, fast_t = 0;
    static uint32_t ver = 0, hills = 0;
    static Vec3 cam0;
    const double moved = (g_cam_ecef - cam0).len();
    cam0 = g_cam_ecef;
    if (moved > 2 * kCutMps * g_cam_dt || g_way.len() > kCutMps || g_stir > kCutMps) fast_t = now;  // (g_way alone is late after a jump)
    if (hills != g_hills_ver) { hills = g_hills_ver; hills_t = now; }
    if (g_cut_busy || g_hills.empty() || !g_on || g_day_off || g_sync_load || now - asked < 1e6) return;
    if (now - fast_t < kCutRestS * 1e6 || now - hills_t < 3e6) return;
    // From inside, the eye goes up only with the aircraft.
    const double above = g_been.back().outside ? 27 : 12;
    if (g_cut && g_cut->hills == hills && g_cut->cut.above == above && cut_off() < 0.8 && (g_cut->at - g_cam_ecef).dot(g_cam_up) < 2 * above) return;
    asked = now;
    auto w = std::make_shared<CutWork>();
    w->at = g_cam_ecef + g_way * (0.65 * spike::HillCut::kBeside / kCutMps);  // most of it ahead
    geo::from_ecef(w->at, w->lat, w->lon, w->h);
    w->cut.above = above;
    w->ver = ++ver;
    w->hills = hills;
    w->tiles = g_hills;
    w->far_m = g_vis_radius + 20000;
    for (int ci : g_live) { const Cell& c = g_cells[ci]; if (is_far(c.cur) && c.src) w->pieces.push_back({ci, c.gen, c.held_n, c.src, false}); }
    Job j;
    j.type = J_CUT;
    j.prio = -1;
    j.look = std::move(w);
    g_cut_busy = true;
    push_job(std::move(j));
}
void take_cut(std::shared_ptr<const CutWork> w) {
    g_cut_busy = false;
    for (const CutWork::Piece& p : w->pieces) {
        Cell& c = g_cells[p.cell];
        if (p.worth && c.alive && c.gen == p.gen && c.lean) { c.lean->cut_new = w->ver; wake(c); }
    }
    g_trash.push_back(std::exchange(g_cut, std::move(w)));
}
bool cut_usable() { return g_cut && cut_off() < 0.9; }
// Would a new lean file of this piece leave lamps out that the one it has does not?
bool cut_helps(const Cell& c) {
    return c.lean && g_cut && g_ring.r <= 0 && c.lean->cut_new == g_cut->ver && c.lean->file.cut_ver != g_cut->ver && !(c.lean->now.cut && c.lean->now.cut_hills == g_cut->hills) && cut_usable();
}
// Seen flat, far lamps get less light (spike::flat_share). Lean files are written with up to twice what that is now, and as many of
// their lamps off: so the same file does while the camera climbs to about twice the height or sinks a little. Past kThinMostM the
// ground is below the horizon, or the haze takes most, for a camera as low as that.
constexpr double kThinMostM = 90000.0;
constexpr int kSpareLeast = 5;  // eighths of its lamps
// Seen flatter than this they are written as far files are. A camera that shoots up from there would else have a city much too dark
// until every piece has changed its file, and X-Plane takes over a second for that.
constexpr float kSpareFrom = 0.3f;
constexpr double kThinNearM = 16000;  // further away the angle changes slowly, and chance (which lamps are left on) shows in pieces with few lamps
// The light of the piece's side-street lamps at one corner, as a multiple of the lamp alone, seen from v.
float light_at(const spike::FarView& v, const float* box, int i) {
    const Corner k = corner(v, box, i);
    const float p = spike::glow_share(k.d, g_ground_mid);
    return spike::glow_near(k.d, k.down) * (1 - p) + spike::glow_far(k.d, k.down, g_ground_mid) * p;
}
// How far the camera is off the places the file is for: 1 at their edge.
double lean_off(const LeanFile& f, const Vec3& cam) {
    const Vec3 way = f.to - f.from;
    Vec3 d = cam - f.from;
    const double l2 = way.dot(way);
    if (l2 > 1) d = d - way * std::clamp(d.dot(way) / l2, 0.0, 1.0);
    const double up = d.dot(g_cam_up), side2 = std::max(0.0, d.dot(d) - up * up);
    return std::sqrt(side2 / ((double)f.beside * f.beside) + up * up / ((double)f.above * f.above));
}
// How far the camera is on the way to where the file is of no use any more (1).
double lean_stretch(const Cell& c, const LeanFile& f) {
    const Vec3 way = f.to - f.from;
    Vec3 d = g_cam_ecef - f.from;
    const double l2 = way.dot(way);
    const double k = l2 > 1 ? std::clamp(d.dot(way) / l2, 0.0, 1.0) : 0.0;
    d = d - way * k;
    const double up = d.dot(g_cam_up), side = std::sqrt(std::max(0.0, d.dot(d) - up * up));
    const double h = (g_cam_ecef - c.at).dot(g_cam_up);  // above the piece; the file's place: h - up
    const double most = std::max({(kHoldHeight - 1) * std::max(0.0, std::min(h, h - up)), 60.0, 2.0 * f.above});
    return std::max(side / (kHoldBeside * (c.near_m + c.radius)), std::fabs(up) / most);
}
// Does the loaded lean file do for the camera as it is, and for the next seconds? (About 0.2 us.)
void lean_check(Cell& c) {
    if (!c.lean) return;
    Lean& l = *c.lean;
    if (l.ver == g_lean_ver && l.now.night == g_fx[1]) return;
    l.ver = g_lean_ver;
    struct Tell { Cell& c; bool was; ~Tell() { if (c.lean->ok != was) wake(c); } } tell{c, l.ok};  // (first_band asks)
    l.ok = l.late = false;
    if (!c.obj[kLeanBand] || l.now.night != g_fx[1] || (fixed_lights() && !g_at_craft && c.obj[kFarBand])) return;  // (seen from outside: the far files alone)
    const LeanFile& f = l.now;
    // A file in use is good for longer than one to change over to.
    const bool swings = g_walk_t - g_stir_t < kHoldAfterS * 1e6;
    // The aircraft was put somewhere else and took the camera along: what is shown stays too, or every piece changes twice, to
    // its far file and seconds later to the new one (user's video of a replay, 2026-12-29).
    const bool jumped = c.cur == kLeanBand && g_walk_t - g_leap_t < kHoldAfterS * 1e6;
    // Turned around the aircraft: the same, until the file for all places around it is there.
    const bool turned = c.cur == kLeanBand && swings && g_at_craft;
    const float share = c.cur == kLeanBand ? 1.0f : kTakeNew;
    const double off = lean_off(f, g_cam_ecef), cut = f.cut ? cut_off(f.cut_at, f.cut_above, g_cam_ecef) : 0;
    l.off = (float)std::max(off, cut);
    if (!jumped && !turned && (swings && !f.ring ? lean_stretch(c, f) > share : off > (c.cur == kLeanBand ? kLeanOff : 1.0f))) return;
    if (g_spot < f.spot / 1.3f || (cut > 1 && !jumped) || !reaches(c, f.glow, kReachMost)) return;
    float worst = 1;
    {
        const spike::FarView v = far_view(c);
        float b[4];
        cell_box(c, b);
        if (f.glow.states != kBothStates) for (int i = 0; i < 4; ++i) { const float now = light_at(v, b, i); worst = std::max({worst, now / f.lit[i], f.lit[i] / now}); }
        if (!f.glow.thin) {
            const float left = flat_left(v, b, f.glow), has = f.glow.spare ? std::clamp(left, eighths_on(kPartLeast), 1.0f) : 1.0f;
            worst = std::max({worst, left / has, has / left});
        }
        l.wrong = worst;
        if (worst > (swings || jumped ? 1 + (kHoldGlow - 1) * share : 1.25f)) return;
    }
    l.ok = true;
    const Vec3 way = f.to - f.from, soon = g_cam_ecef + drift() * kLeanSpareS;
    l.late = off > 1 || lean_off(f, soon) > 1 || (f.cut && cut_off(f.cut_at, f.cut_above, soon) > 1) || (f.ring && g_inside) || g_spot < f.spot / 1.1f || worst > 1.18f ||
             cut > 1 || !reaches(c, f.glow, kReachDue) || g_spot > 1.6f * f.spot || (g_way.len() < 5 && way.dot(way) > 4.0 * f.beside * f.beside);  // more lamps than it takes by now
}
bool in_view(const Cell& c, double spare) {
    const Vec3 d = c.at - g_cam_ecef;
    const double l = d.len();
    return l < 2 * c.radius || std::acos(std::clamp(d.dot(g_cam_fwd) / l, -1.0, 1.0)) < g_view_half + std::asin(std::min(1.0, c.radius / l)) + spare;
}
// Worth a lean file: on screen or nearly, and the camera stays around long enough for it to be loaded and used.
// Pieces outside the view get one when those in it have theirs: X-Plane goes through their lights too.
double g_lean_seen_t = 0;  // when one in view was last asked for
constexpr double kLeanRestS = 1.0;
bool lean_wanted(const Cell& c, bool unseen_too = false) {
    return !g_sync_load && !g_day_off && (!fixed_lights() || g_at_craft) && c.want == kFarBand && c.obj[kFarBand] &&
           (g_ring.r > 0 || g_stir * kLeanUseS < kTakeNew * kHoldBeside * (c.near_m + c.radius)) &&
           g_walk_t - g_zoom_t > 0.4e6 && ((unseen_too && g_walk_t - g_lean_seen_t > kLeanRestS * 1e6) || in_view(c, 0.3));
}
// An outside camera that swings: what it flies past stays as it is. The finest pieces are for one that stays or goes slowly.
bool passing_by() { return fixed_lights() && g_walk_t - g_rush_t < 2.5e6; }
void ensure(int ci, int b);
void lean_ask(int ci) {
    Cell& c = g_cells[ci];
    if (g_lean_budget < 1 || c.fstate[kLeanBand] == 1 || c.loading[kLeanBand] || c.dissolving || c.ghosts) return;
    if (c.fstate[kLeanBand] == 2 && (!c.obj[kLeanBand] || c.stale[kLeanBand])) return;  // written: visit() has it loaded
    --g_lean_budget;
    c.fstate[kLeanBand] = 0;
    wake(c);
    if (c.obj[kLeanBand]) c.stale[kLeanBand] = true;
    ensure(ci, kLeanBand);
}
// What the next lean file is for, and all its writer needs.
void lean_job(Cell& c, Job& j) {
    if (!c.lean) c.lean = std::make_unique<Lean>();
    LeanFile& f = c.lean->file;
    f = LeanFile{};
    const double d = c.near_m + c.radius;
    f.beside = (float)(kLeanBeside * d);
    f.places = j.view.n_also;
    const Vec3 &e = c.e, &n = c.n, &u = c.u, &O = c.at;
    f.above = (float)std::clamp(0.15 * (g_cam_ecef - O).dot(u), 15.0, std::max(15.0, 0.35 * f.beside));
    f.from = g_cam_ecef;
    f.ring = g_ring.r > 0;
    if (f.ring) {
        f.from = g_craft_at + g_cam_up * g_ring.mid;
        f.beside = std::max(f.beside, (float)(1.1 * g_ring.r));
        f.above = std::max(f.above, (float)g_ring.half);
        j.view = flown_on(j.view, in_frame(c, f.from - g_cam_ecef));
    }
    Vec3 way = f.ring ? g_fly * kLeanAheadS : g_way * (g_stir > 20 ? kLeanStirS : kLeanAheadS);
    if (const double l = way.len(); l > kLeanAheadMost * d) way = way * (kLeanAheadMost * d / l);
    // The lamps for the middle of the way: at both ends the light is half of what far files may be off anyway.
    spike::FarView::At on = in_frame(c, way);
    const double want = std::hypot(on.x, on.y, on.z);
    if (want > 1) {
        same_look(j.view, on, spike::kViewMore, 2 * spike::kViewMore);
        way = way * ((double)std::hypot(on.x, on.y, on.z) / want);
        j.view = flown_on(j.view, {on.x / 2, on.y / 2, on.z / 2});
    }
    f.to = f.from + way;
    f.spot = j.spots.spot = g_spot;
    f.night = g_fx[1];
    j.late = f.night > 0.5f;
    if (cut_usable() && !f.ring) { j.cut = g_cut; f.cut_at = g_cut->at; f.cut_above = (float)g_cut->cut.above; f.cut_ver = g_cut->ver; f.cut_hills = g_cut->hills; }
    for (const Vec3& p : {f.from, f.to, f.from + way * 0.5, f.from + e * f.beside, f.from - e * f.beside, f.from + n * f.beside, f.from - n * f.beside,
                          f.from + g_cam_up * f.above, f.from - g_cam_up * f.above}) {
        const Vec3 q = p - O;
        j.spots.eye[j.spots.n++] = {(float)q.dot(e), (float)q.dot(u), (float)-q.dot(n)};
    }
    // One strength, unless the glow changes within these places.
    f.glow.states = j.view.states;
    set_reach(c, j, f.glow, kReachAtLean);
    for (int i = 0; i < 4; ++i) spike::glow_range(j.view, j.box[i & 1], j.box[2 + (i >> 1)], &f.glow.near_t[i], &f.glow.far_t[i]);
    float most = 1;
    for (int i = 0; i < 4; ++i) {
        float lo = 1e9f, hi = 0;
        spike::FarView v = j.view;
        for (int k = 0; k < j.spots.n; ++k) {
            v.x = j.spots.eye[k].x; v.y = j.spots.eye[k].y; v.z = j.spots.eye[k].z;
            const float l = light_at(v, j.box, i);
            if (k == 0) f.lit[i] = l;
            lo = std::min(lo, l); hi = std::max(hi, l);
        }
        most = std::max(most, hi / lo);
    }
    // As flat as it is seen from the middle of the way, like the rest of it (or it lags behind all the way to a town), with some to
    // spare: a whole number of eighths of its lamps is on there.
    {
        spike::FarView v = j.view;
        float lo = 1, top = 1;  // top: from the highest place
        for (const int k : {0, 1, 3, 4, 5, 6, 7, 8, 2}) {  // (the middle last)
            v.x = j.spots.eye[k].x; v.y = j.spots.eye[k].y; v.z = j.spots.eye[k].z;
            for (int i = 0; i < 4; ++i) { const Corner p = corner(v, j.box, i); lo = std::min(lo, f.glow.flat[i] = spike::flat_share(p.d, p.down, g_wide)); }
            if (k == 7) top = (f.glow.flat[0] + f.glow.flat[1] + f.glow.flat[2] + f.glow.flat[3]) / 4;
        }
        const float mean = (f.glow.flat[0] + f.glow.flat[1] + f.glow.flat[2] + f.glow.flat[3]) / 4;
        if (lo < 1 && mean < kSpareFrom && c.near_m < kThinNearM) {
            j.thin = f.glow.thin = true;
            j.fine = f.glow.fine = 1;
            for (float& x : f.glow.flat) x = 1;
        } else if (lo < 1) {
            j.spare = f.glow.spare = true;
            int n = f.ring ? kPartLeast : kSpareLeast;  // (around the aircraft: all of them on from the highest place)
            while (n < 8 && eighths_on(n) < (f.ring ? mean / top : mean)) ++n;
            j.on = n;
            f.flat = j.view.flat = 1 / eighths_on(n);
            j.view.flat_at = j.spots.eye[2];
            for (float& x : f.glow.flat) x *= f.flat;
        }
    }
    j.keep_both = f.glow.states == kBothStates && most > kLeanLight;
    if (f.glow.states == kBothStates && !j.keep_both) {
        FarShown s;
        (FarFile&)s = f.glow;
        s.spare = s.thin = false;
        glow_shares(c, s);
        std::copy(s.share, s.share + 4, j.share);
        f.glow.states = 0;
    }
    if (j.thin && !j.keep_both) {
        FarShown s;
        (FarFile&)s = f.glow;
        glow_shares(c, s);
        std::copy(s.share, s.share + 4, j.now);
        j.even = true;
    }
}
// Shown far pieces in turn: does the lean file still do, and is it time for the next one?
void tick_leans() {
    static size_t cursor = 0;
    g_lean_budget = g_sync_load ? 0 : std::min(g_lean_budget + g_cam_dt * kLeanPerS, 24.0);
    if (g_sync_load) return;
    // All of them twice a second; while the camera moves by itself, or right after it jumped, all in every frame, and those furthest off go first.
    size_t most = g_live.size();
    if (g_stir < 20 && g_walk_t - g_jump_t > 1e6) most = std::min<size_t>(300, 1 + (size_t)((double)most * std::min(1.0, 2 * g_cam_dt)));
    static std::vector<std::pair<float, int>> due;
    due.clear();
    // From outside, away from the aircraft, no piece gets one (lean_wanted). Else a file that does goes on doing so until the
    // camera has moved, and only the ground between can tell of a better one (take_cut wakes those).
    const bool none = fixed_lights() && !g_at_craft;
    static uint32_t look = 1, ver = 0;
    static bool none0 = false;
    static float night = -1;
    if (none0 && !none)  // those it went past were looked at all the same
        for (size_t i = 0; i < g_live.size(); ++i) if (Cell& c = g_cells[g_live[i]]; g_live_lean[i] == look && c.lean) c.lean->ver = ver;
    if (none != none0 || night != g_fx[1] || (!none && ver != g_lean_ver)) ++look;
    none0 = none; night = g_fx[1]; ver = g_lean_ver;
    for (size_t n = std::min<size_t>(most, 2000); n > 0 && !g_live.empty(); --n) {
        const size_t at = cursor++ % g_live.size();
        if (g_live_lean[at] == look) continue;
        const int ci = g_live[at];
        Cell& c = g_cells[ci];
        if (!is_far(c.cur) || c.want != kFarBand) continue;
        catch_up(c);
        lean_check(c);
        if (none ? !c.lean || !c.lean->ok : c.lean && c.lean->ok && !c.lean->late && c.fstate[kLeanBand] != 0 && !(g_cut && c.lean->cut_new == g_cut->ver)) { g_live_lean[at] = look; continue; }
        if ((!c.lean || !c.lean->ok || c.lean->late || c.fstate[kLeanBand] == 0 || cut_helps(c)) && c.fstate[kLeanBand] != 1 && !c.loading[kLeanBand] &&
            (c.fstate[kLeanBand] != 2 || (c.obj[kLeanBand] && !c.stale[kLeanBand])) && lean_wanted(c, true)) {  // (written, not loaded yet: comes by itself)
            const bool seen = in_view(c, 0.3);
            if (seen) g_lean_seen_t = g_walk_t;
            // After a leap all of them are due: what looks most wrong first.
            const float off = g_walk_t - g_leap_t < kHoldAfterS * 1e6 && c.lean ? 60 * (c.lean->wrong - 1) * (float)std::min(1.0, 15000 / (c.near_m + c.radius)) + 0.1f * std::min(c.lean->off, 50.0f) : 0;
            due.push_back({(seen ? 100.0f : 0.0f) + (c.cur == kLeanBand && c.lean->ok ? std::min(off > 0 ? off : c.lean->off, 50.0f) : 50.0f), ci});
        }
    }
    const size_t ask = std::min(due.size(), (size_t)std::max(0.0, g_lean_budget));
    std::partial_sort(due.begin(), due.begin() + ask, due.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < ask; ++i) lean_ask(due[i].second);
}

// The view its far file was last written for.
constexpr double kFarAheadS = 60.0;
constexpr float kFarAheadMore = 0.25f, kFarAheadLess = 0.12f;  // of kViewMore: written with a little more than it takes, never much less, it lasts longer in flight
spike::FarView written_view(const Cell& c, const spike::FarView& now) {
    spike::FarView v = now;
    v.n_also = 0;
    v.round = false;
    v.alpha = g_qspec.alpha;
    v.states = c.far_file.states;
    add_been(c, v, c.been < g_been_first ? Been{} : g_been[c.been - g_been_first]);
    v = flown_on(v, c.flown);
    v.x = c.seen[0]; v.y = c.seen[1]; v.z = c.seen[2];  // (flown on already)
    return v;
}

// How far its far file is from what the view wants now. Around an outside view or in flight that hangs on the round alone, but
// for the light, and takes 200 logarithms: kept until there is another round or file.
spike::ViewChange change_since(Cell& c) {
    const uint32_t newest = g_been_first + (uint32_t)g_been.size() - 1, of = (uint32_t)g_quality << 16 | c.wg[kFarBand];
    const bool round = g_been.back().round && c.been >= g_been_first && g_been[c.been - g_been_first].round;
    if (round && c.change_been == newest && c.change_of == of) {
        spike::FarView now = far_view(c);
        spike::FarView then = now;
        then.states = c.far_file.states;
        then.x = c.seen[0]; then.y = c.seen[1]; then.z = c.seen[2];
        return {c.change_more, c.change_less, spike::light_change(then, now)};
    }
    const spike::FarView now = full_view(c);
    const spike::ViewChange ch = spike::view_change(written_view(c, now), now);
    if (round) { c.change_been = newest; c.change_of = of; c.change_more = ch.more; c.change_less = ch.less; }
    return ch;
}

// Make band b of cell ci available: write its file (worker), then load it (nearest first).
// First what shows nothing at all (1 of 25 lights near a camera that jumped was missing for 10 s, behind hundreds of files
// that only made something a little better), then what is waited for (it takes over from others: up_to_date), then what is
// on screen with an old file, then what may be needed later.
double urgency_seen(const Cell& c, int b) {  // times the distance; on screen, far and near ones alike, or the far ones never get their turn
    if (c.hole && g_frame - c.hole <= 8) return 0.002;
    if ((b == kFarBand && c.wait_last && g_frame - c.wait_last <= 8) || (c.soon && g_frame - c.soon <= 8)) return 0.01;
    if (b == kLeanBand) return g_walk_t - g_leap_t < kHoldAfterS * 1e6 && in_view(c, 0.1) ? 0.04 : 0.15;  // its far lights are there already; after a leap they may be far too bright
    if (b == kFarBand && c.cur == kLeanBand) return 1;  // the reserve
    // On screen with an old file, or with one of another band until this one is there (cars and houses come with it).
    return c.cur >= 0 && (b == c.want || c.cur == b) && (b == kFarBand || c.cur != b) ? 0.1 * std::min(1.0, 8000 / std::max(1.0, c.near_m)) : 1;
}
double urgency(const Cell& c, int b) {
    const double u = urgency_seen(c, b);
    return u < 0.9 && g_walk_t - g_leap_t < kLeapS * 1e6 && !in_view(c, 0.3) ? std::min(0.9, 20 * u) : u;  // after a leap everything is due: first what one sees
}
void ensure(int ci, int b) {
    // Skip both file writes and object requests while daylight hides the lamps.
    // Keep the loading-screen preload. A change in g_day_off forces a fresh walk at dusk.
    if (g_day_off && !g_sync_load) return;
    Cell& c = g_cells[ci];
    c.stamp = g_walk_t;
    g_open += c.fstate[b] != 2 || !c.obj[b] || c.stale[b] || c.loading[b];
    // A city that was just read wants 2,500 files: 8 ms in one frame, 50 on a busy PC. The walk asks again in the next one.
    if (c.fstate[b] == 0 && b != kLeanBand && !g_sync_load && --g_asks_left < 0) return;
    if (c.fstate[b] == 0) {
        c.fstate[b] = 1;
        Job j;
        j.type = J_WRITE;
        j.prio = c.near_m * urgency(c, b);
        j.cell = ci;
        j.gen = c.gen;
        j.band = b;
        j.src = c.src;
        if (b == kFarBand) {
            j.view = full_view(c);
            c.flown = {};
            if (g_fly.len() > 30) {
                c.flown = in_frame(c, g_fly * kFarAheadS);
                same_look(j.view, c.flown, kFarAheadMore, kFarAheadLess);
                j.view = flown_on(j.view, c.flown);
            }
            // Lamps that share a spot from everywhere the camera may be are one light here too.
            j.spots.spot = far_spot_now(c);
            c.far_spot = j.spots.spot;
            if (!j.view.round) j.spots.eye[j.spots.n++] = {(float)j.view.x, (float)j.view.y, (float)j.view.z};
            for (int i = 0; i < j.view.n_also; ++i) j.spots.eye[j.spots.n++] = j.view.also[i];
            FarFile& f = c.far_file;
            j.view.states = f.states = far_states(c);
            j.thin = f.thin = c.near_m < kThinMostM;
            j.fine = f.fine = f.thin && f.states == kBothStates ? 2 : 0;  // there one corner is a large part of what one sees as one place
            set_reach(c, j, f, kReachAt);
            cell_box(c, j.box);
            for (int i = 0; i < 4; ++i) spike::glow_range(j.view, j.box[i & 1], j.box[2 + (i >> 1)], &f.near_t[i], &f.far_t[i]);
            c.been = g_been_first + (uint32_t)g_been.size() - 1;
            c.seen[0] = (float)j.view.x; c.seen[1] = (float)j.view.y; c.seen[2] = (float)j.view.z;
        } else if (b == kLeanBand) {
            j.view = g_at_craft ? far_view(c) : full_view(c);  // in the cockpit only what is seen from there
            j.view.states = spike::glow_states(c.near_m, c.near_m + 2 * c.radius, g_ground_mid);
            cell_box(c, j.box);
            lean_job(c, j);
        }
        // Within ~4 km: the closest ring belongs to X-Plane's own lamps. X-Plane switches a whole object by the
        // distance to its centre, so a block only appears once even its nearest lamp is past X-Plane's range
        // (centre distance 750 m + the block's radius); otherwise its near side doubled X-Plane's lamps.
        j.lod_near = b <= 1 ? kXpLampLodM + (float)c.radius : 0.0f;
        j.night = lamps::night_policy(c.lat, c.lon);
        j.clat = c.lat;
        j.clon = c.lon;
        j.wgen = c.wg[b] = (uint16_t)(c.wg[b] + 1);  // every rewrite gets a new name (X-Plane keeps objects by path)
        char suffix[24];
        band_suffix(suffix, sizeof suffix, b, j.wgen);
        j.path = g_gen_dir + c.path + suffix;
        if ((c.obj[b] || (b == kLeanBand && j.wgen > 1)) && !c.loading[b]) {  // X-Plane has the older file in memory: a long flight must not fill the disk
            band_suffix(suffix, sizeof suffix, b, (uint16_t)(j.wgen - 1));
            j.old_path = g_gen_dir + c.path + suffix;
        }
        push_job(std::move(j));
    } else if (c.fstate[b] == 1 && c.hole == g_frame - 1 && !c.obj[b]) {  // already asked for, before it was this urgent
        if (g_raises.size() < 64) g_raises.push_back({ci, b, c.near_m * urgency(c, b)});
    } else if (c.fstate[b] == 2 && (!c.obj[b] || c.stale[b]) && !c.loading[b]) {
        g_load_reqs.push_back({c.near_m * urgency(c, b), ci, b, urgency(c, b) < 1});
    }
    // Ready before it is shown, but at most ~150 per frame: each costs 7 coordinate conversions, and a big
    // detail switch asked for thousands at once (walk spikes up to ~13 ms). apply() does any still missing.
    if (c.fstate[b] == 2 && !c.pose_ok && (g_sync_load || g_pose_budget-- > 0)) { c.pose = cell_pose(c); c.pose_ok = true; }
}

// Loaded band to show: the wanted one, else the nearest coarser, else the nearest finer.
// Of the two far ones the lean one, whenever it does for the camera.
int far_or_lean(const Cell& c) { return c.obj[kLeanBand] && c.lean->ok ? kLeanBand : kFarBand; }
int show_band(const Cell& c) {
    if (c.want < 0) return -1;
    for (int b = c.want; b < kFarBand; ++b) if (c.obj[b]) return b;
    if (c.obj[kFarBand]) return far_or_lean(c);
    for (int b = std::min(c.want, kFarBand) - 1; b >= 0; --b) if (c.obj[b]) return b;
    return c.cur == kLeanBand && c.obj[kLeanBand] ? kLeanBand : -1;
}

// What a cell may show. Something already shown keeps any loaded band until the right one is in (no holes);
// a cell that shows nothing yet waits for a band of about the right detail, so an area never appears first as
// a coarse grid of big dots (1.2 testing) but fades in at its own detail.
int first_band(const Cell& c) {
    if (c.cur >= 0) return show_band(c);
    if (c.want < 0) return -1;
    if (c.obj[c.want]) return c.want == kFarBand ? far_or_lean(c) : c.want;
    if (c.want < kFarBand && c.obj[c.want + 1]) return c.want + 1;
    if (c.want > 0 && c.obj[c.want - 1]) return c.want - 1;
    return -1;
}

// The view moved on: the far lamps of the piece are chosen and written again. The old file stays on screen until the new
// one is loaded, then it dissolves into it (take_loaded); most lamps are the same in both, the others a little
// brighter or dimmer.
// now_due: a lamp strength it needs soon is missing, whatever else changed.
constexpr float kReserveMore = 1.0f, kTravelMore = 0.65f;
void far_check(int ci, bool now_due = false) {
    Cell& c = g_cells[ci];
    if (c.want != kFarBand || c.fstate[kFarBand] != 2 || !c.obj[kFarBand] || c.stale[kFarBand] || c.loading[kFarBand] || (c.inst && c.fade_step != 255) || c.ghosts) return;
    if (!reaches(c, c.far_file, kReachDue)) {
        if (c.cur == kFarBand && lean_wanted(c)) { lean_ask(ci); return; }
        ++g_why[5];
    } else if (!now_due) {
        const float zoom = fixed_lights() ? zoomed(c) : 0;
        if (zoom > 1 && g_less_budget <= 0) return;
        if (zoom > 1) --g_less_budget;
        if (zoom) ++g_why[zoom > 1 ? 2 : 0];
        else if (g_been.back().round && c.been == g_been_first + g_been.size() - 1 && (fixed_lights() || c.far_file.states != spike::kGlowFar)) return;  // written for just this
        const spike::ViewChange ch = zoom ? spike::ViewChange{} : change_since(c);
        // In reserve in the cockpit: nobody sees it, and the camera cannot get far before it is written again.
        // Seen from outside, a camera that travels had 1,700 pieces made again every 40 km: there they may be a little coarser first.
        const float most = c.cur == kLeanBand && !g_been.back().outside ? kReserveMore : fixed_lights() ? kTravelMore : spike::kViewMore;
        if (zoom) {
        } else if (ch.more < most && ch.light < spike::kViewLight) {
            if (ch.less < spike::kViewLess || g_less_budget <= 0 || g_stir < 20) return;  // (else a lean file is shown, or nobody sees it)
            --g_less_budget;
            ++g_why[2];
        } else {
            if (c.cur == kFarBand && lean_wanted(c)) { lean_ask(ci); return; }  // that file shows it right too; the reserve comes after
            ++g_why[ch.more >= most ? 0 : 1];
        }
    } else {
        if (fixed_lights() && c.been == g_been_first + g_been.size() - 1) return;  // it has all there is
        if (c.cur == kFarBand && lean_wanted(c)) { lean_ask(ci); return; }
        ++g_why[3];
    }
    --(now_due ? g_glow_budget : g_far_budget);
    c.fstate[kFarBand] = 0;
    c.stale[kFarBand] = true;
    wake(c);
}

// Whether a piece about to take over from others has far lights written for about this view: it may have waited unseen
// for a while. If not, they are written again first, and what is shown stays; at most kWaitFrames, for a camera that
// never rests.
constexpr uint32_t kWaitFrames = 45;
bool up_to_date(int ci) {
    Cell& c = g_cells[ci];
    if (g_sync_load || c.want != kFarBand || !c.obj[kFarBand] || behind_hill(ci)) return true;
    if (lean_wanted(c)) {  // it takes over with its lean file, or the change would be made twice
        lean_check(c);
        if (c.lean && c.lean->ok) return true;
        lean_ask(ci);
    } else if (!c.stale[kFarBand]) {
        const spike::ViewChange ch = change_since(c);
        if (ch.more < (fixed_lights() ? kTravelMore : spike::kViewMore) && ch.light < spike::kViewLight && reaches(c, c.far_file, kReachMost)) return true;
        if (g_glow_budget > 0) far_check(ci, true);
    }
    if (g_frame - c.wait_last > 8) c.wait_from = g_frame;  // (far tiles are walked every 4th frame)
    c.wait_last = g_frame;
    return g_frame - c.wait_from > kWaitFrames;
}

// A big piece much closer than it is ever shown from: its small pieces are, so it needs no file of its own.
bool too_close(const Node& n, const Cell& c) { return !n.kids().empty() && c.tree_m < 0.7 * kSplitK * c.size_m; }
// Past the drawn distance? With a distance set by hand its edge runs through the city, and it moves with the camera: what is on
// screen stays until it is well past it, or a swing of an outside view switches streets off and on.
constexpr double kEdgeHold = 1.2;
double drawn_to(bool shown) { return shown && g_range_km > 0 && g_guard.limit_km <= 0 ? g_vis_radius * kEdgeHold : g_vis_radius; }
bool too_far(const Node& n, const Cell& c) { return c.edge_m > drawn_to(c.cur >= 0 || n.sub); }
// ---- walks go past what cannot change ----
// Nearly all of the plugin's time went into looking at thousands of pieces, a few times a second each, although next to none of
// them had anything to do: what a piece does hangs on a few distances, and on what happens to it. So a walk leaves behind how far
// the camera may go before one of those distances is reached, for each piece and all below it (Node::due), and the next ones go
// past until then. What happens to a piece in between wakes it (wake), a change that concerns all of them is in g_mode. The walks
// decide exactly what they would if they looked at every piece every time (g_never_rest: they do; the tests compare the two).
double g_odo = 1;           // metres the camera went, or the aircraft if that was more, and the drawn distance changed
uint32_t g_mode = 1;        // goes up when something changed that all pieces hang on
uint32_t g_walk_no = 0;     // of the walk of one tile
bool g_walk_full = true;    // this one looks at everything
bool g_never_rest = false;
const Walked* g_walked = nullptr;  // the walk before, of the same tile
int g_walk_turn = 0;        // whose turn it is of the pieces in reserve
int reserve_turn(int ci) { return (0 - ci) & 15; }  // ((ci + turn) & 15) == 0
size_t g_looked = 0, g_walks = 0;  // pieces looked at, tiles walked since the last status line
bool rests(const Node& n) { return !g_walk_full && n.due > g_odo && g_walk_t * 1e-6 < n.due_s && !(n.turns >> g_walk_turn & 1); }
struct Rest {
    double m = 1e30, until_s = 1e30;  // the camera may go so far; until then
    uint16_t turns = 0;
    void wait() { m = 0; }            // something is still to come: look again next time
    void at(double x, double limit) { m = std::min(m, std::fabs(x - limit)); }
    // Until tree_m reaches this. (cell_near: it is the smaller of edge_m and what near_m gives.)
    void tree(const Cell& c, double limit) {
        if (!g_from.fixed) { at(c.near_m, limit); return; }
        const double e = std::fabs(c.edge_m - limit), n = g_from.passing ? 1e30 : std::fabs(c.near_m - (limit <= 3750 ? limit : (limit + 15000) / 5));
        const bool by_edge = c.edge_m < limit, by_near = c.tree_m < limit && !(by_edge && c.tree_m == c.edge_m);
        m = std::min(m, by_edge ? e : by_near ? n : std::min(e, n));
    }
    void also(const Node& k) { m = std::min(m, k.due - g_odo); until_s = std::min(until_s, (double)k.due_s); turns |= k.turns; }
    void keep(Node& n) const {
        n.turns = turns;
        n.due = 0;
        n.due_s = (float)std::min(until_s, 1e30);
        if (m < 0.1 || until_s * 1e6 <= g_walk_t) return;
        auto below = [](double v) { float f = (float)v; return f > v ? std::nextafter(f, 0.0f) : f; };  // (never later than it should)
        n.due = below(std::min(g_odo + m - 0.05, 1e30));
        n.due_s = below(std::min(until_s, 1e30));
    }
};
bool settled(const Cell& c, int b) { return c.fstate[b] == 2 && c.obj[b] && !c.stale[b] && !c.loading[b] && c.pose_ok; }  // ensure() has nothing to do
// What visit() would do next time.
void rest_visit(const Node& n, const Cell& c, Rest& r) {
    if (n.n_kids) r.tree(c, 0.7 * kSplitK * c.size_m);
    r.at(c.edge_m, drawn_to(c.cur >= 0 || n.sub));
    for (int b = 0; b < kFarBand; ++b) {
        const double edge = kBands[b].far_m * c.jitter;
        r.at(c.near_m, c.want >= 0 ? edge * (b < c.want ? 1 - kHyst : 1 + kHyst) : edge);
    }
    const bool past = too_far(n, c);
    if (past != (c.want < 0)) return r.wait();
    if (too_close(n, c)) return;
    if (past) { if (c.prep != want_band(c) || !settled(c, c.prep)) r.wait(); return; }
    if (g_from.passing) {
        if (want_band(c) < kFarBand && c.want != kFarBand && !(c.cur >= 0 && c.cur < kFarBand && c.obj[c.cur])) return r.wait();
        if ((!n.sub || c.obj[c.want]) && !settled(c, c.want)) r.wait();
        return;
    }
    if (c.want != want_band(c) || !settled(c, c.want)) return r.wait();
    if (c.fstate[kLeanBand] == 2 && (!c.obj[kLeanBand] || c.stale[kLeanBand])) return r.wait();
    if (c.want > 0) {
        const double next = kBands[c.want - 1].far_m * 1.35;
        r.at(c.near_m, next);
        if (c.near_m < next && !settled(c, c.want - 1)) return r.wait();
    }
    if (c.want != kFarBand) return;  // (far_check has nothing to do)
    const uint8_t states = c.far_now.states;
    const double most = c.near_m + 2 * c.radius;
    const bool newest = g_from.fixed && c.been == g_been_first + g_been.size() - 1;
    auto in_reach = [&] {  // how long reaches(c, c.far_file, kReachDue) stays true
        const double limit = kReachDue * g_xp_far;
        if (!reaches(c, c.far_file, kReachDue)) return false;
        if (g_xp_far <= 0) return true;
        if (most < limit) { r.at(most, limit); return true; }
        const Vec3 d{g_cam_ecef.x - c.far_file.reach[0], g_cam_ecef.y - c.far_file.reach[1], g_cam_ecef.z - c.far_file.reach[2]};
        r.at(d.len(), limit);
        return true;
    };
    if ((c.cur == kFarBand && c.far_now.off > kGlowOff) || spike::glow_outdated(states, c.near_m, most, g_ground_mid)) {
        if (!newest || !in_reach()) r.wait();  // (else it has all there is)
        return;
    }
    if (states && !(states & spike::kGlowNear)) r.at(c.near_m, 1.4 * g_ground_mid);
    if (states && !(states & spike::kGlowFar)) r.at(most, 0.65 * g_ground_mid);
    if (g_from.fixed && !is_far(c.cur) && (!newest || zoomed(c) || !in_reach())) r.turns |= (uint16_t)(1 << reserve_turn(n.cell));
}
bool wants_sub(const Node& n, const Cell& c);
int first_band(const Cell& c);
// What walk() and apply() would do next time, for the piece alone.
constexpr double kJoinS = 8.0, kJoinOutS = 60.0;  // split because an outside camera was close: it may well come back
constexpr double kJoinFar = 2.5;  // but not from this many times as far: small pieces for a close view are dim up there (dark block over Paris)
double join_us(const Cell& c) { return (g_from.fixed && c.split_cam ? kJoinOutS : kJoinS) * 1e6; }
void rest_walk(const Node& n, const Cell& c, Rest& r) {
    if (n.n_kids) {
        const double split = kSplitK * c.size_m;
        r.at(c.edge_m + 1.5 * c.size_m, g_vis_radius);
        r.at(c.size_m / 0.04, g_vis_radius);
        r.tree(c, split * (n.sub ? 1 + kHyst : 1 - kHyst));
        bool want = wants_sub(n, c);
        if (!want && n.sub) {
            r.tree(c, split * kJoinFar);
            if (c.tree_m < split * kJoinFar && g_walk_t - c.split_t < join_us(c)) { want = true; r.until_s = std::min(r.until_s, (c.split_t + join_us(c)) * 1e-6); }
        }
        if (!n.sub) r.tree(c, split * 1.3);
        if (want != n.sub || n.kids_live != n.sub) return r.wait();
    }
    if (n.sub) { if (c.cur >= 0 || c.tgt >= 0) r.wait(); return; }
    if (g_from.fixed) { if (c.hill != kInSight) return r.wait(); }
    else {
        if (!c.sky && g_sky) return r.wait();
        if (c.hill == kMaybe) {
            const double t = c.hill_t + kSkyHideS * 1e6;
            if (g_walk_t > t) return r.wait();  // (it goes when the camera rests)
            r.until_s = std::min(r.until_s, t * 1e-6);
        }
        if (c.hill == kBack && c.cur >= 0) return r.wait();
        if (c.hill == kBehind) { if (c.cur >= 0) r.wait(); return; }
    }
    const int b = first_band(c);
    if ((c.want >= 0 && b < 0) || c.tgt != b || c.cur != (g_on && !g_day_off ? b : -1)) r.wait();
}
// The walk does not look at this piece and those below it any more.
void leave(Node& n) {
    if (n.cell < 0) return;
    Cell& c = g_cells[n.cell];
    if (c.in && c.walk_t != g_walk_t) catch_up(c);
    c.in = false;
    n.due = 0;
    if (n.kids_in) for (Node& k : n.kids()) leave(k);
    n.kids_in = false;
}
void leave_kids(Node& n) {  // unless this walk looked at them
    if (!n.kids_in || n.kids().begin()->seen == g_walk_no) return;
    for (Node& k : n.kids()) leave(k);
    n.kids_in = false;
}
void look(Node& n, int up);
void visit(Node& n, int up) {
    ++g_looked;
    n.seen = g_walk_no;
    Cell& c = piece(n);
    if (!c.node) { c.node = &n; c.up = up; c.tw = g_walked; }
    if (c.walk_t != g_walk_t) {
        if (c.in) catch_up_times(c);
        c.marks = 0;
        c.walk_t = g_walk_t;
    }
    c.in = true;
    look(n, n.cell);
}
void look(Node& n, int ci) {
    Cell& c = g_cells[ci];
    const int wanted = c.want, prepared = c.prep;
    auto want = [&](int band, int prep) {
        c.want = band;
        c.prep = prep;
        if (band != wanted || prep != prepared) g_spare[ci] = 0;
    };
    cell_near(c, g_from);
    if (too_close(n, c)) {
        want(too_far(n, c) ? -1 : want_band(c), c.prep);
        return;
    }
    if (too_far(n, c)) {  // beyond the visible radius: prepare the band it will enter with, draw nothing yet
        c.want = -1;  // (want_band goes by it)
        want(-1, want_band(c));
        ensure(ci, c.prep);
        c.marks |= kStamped;
        return;
    }
    want(want_band(c), c.prep);
    if (g_from.passing) {
        if (c.want < kFarBand) want(c.cur >= 0 && c.cur < kFarBand && c.obj[c.cur] ? c.cur : kFarBand, c.prep);
        if (!n.sub || c.obj[c.want]) { ensure(ci, c.want); c.marks |= kStamped; }  // (kept, for when its pieces are joined again)
        return;
    }
    // At once if the glow is wrong: it hangs on the camera's height, which can change fast. Else what is shown is looked at
    // by tick_views, and the rest every 16th walk of its tile (far tiles are walked every 4th frame, so frame/4 keeps every
    // cell in turn).
    if (g_glow_budget > 0 && ((c.cur == kFarBand && c.far_now.off > kGlowOff) || spike::glow_outdated(c.far_now.states, c.near_m, c.near_m + 2 * c.radius, g_ground_mid))) far_check(ci, true);
    else if (g_far_budget > 0 && !is_far(c.cur) && g_from.fixed && reserve_turn(ci) == g_walk_turn) far_check(ci);  // (in the cockpit: when it takes over, up_to_date)
    ensure(ci, c.want);
    c.marks |= kStamped;
    if (c.fstate[kLeanBand] == 2 && (!c.obj[kLeanBand] || c.stale[kLeanBand])) ensure(ci, kLeanBand);
    if (c.want > 0 && c.near_m < kBands[c.want - 1].far_m * 1.35) ensure(ci, c.want - 1);  // 1.35: edges move +-15 %
}

// Per frame: walk every ready tile's level tree and decide what each cell should show. A parent hands over
// to its children (or back) only when everything it hands over to is loaded, and the whole switch is
// applied in the same frame, so nothing goes dark and nothing shows twice.
// Only subtrees that were split can hold anything shown: everything else is skipped, so a frame touches
// the pieces in use, not the whole tree (a full walk of ~250,000 pieces cost 13-15 ms per frame).
void deactivate(Node& n) {
    if (n.cell < 0) return;  // never looked at
    g_cells[n.cell].tgt = -1;
    if (!n.sub) return;
    n.sub = false;
    for (Node& k : n.kids()) deactivate(k);
}

// Creating and taking down instances is X-Plane's slow part (a big detail switch made thousands in one frame,
// and frames of 0.1-3 s when X-Plane was busy loading scenery). Each frame may make kSwitchesPerFrame changes;
// the rest wait a frame and keep showing what they show, so nothing goes dark or doubles meanwhile.
constexpr double kStaggerM = 25000.0;  // tiles further than this are walked every 4th frame
constexpr double kWalkM = 15.0;          // so are nearer ones with nothing to do, until the camera has moved this far
constexpr double kWalkBudgetUs = 1500.0;   // the walk itself
// May this piece change now? What the camera sees goes first, and what shows nothing yet: while some of it had to wait in the
// last frame, the rest waits. (After a jump of the camera, hundreds of pieces behind it used up what X-Plane can take.)
bool take_switch(const Cell& c, int n = 1) {
    if (g_sync_load) return true;
    const bool first = (g_switch_budget <= 0 || g_seen_first) && (c.cur < 0 || in_view(c, 0.3));
    if (g_switch_budget > 0 && (!g_seen_first || first)) { g_switch_budget -= n; return true; }
    ++g_switch_denied;
    g_seen_denied += first;
    return false;
}
int gate_band(Cell& c, int sb, bool force) {
    if (!spike::costs_change(sb, c.cur, g_day_off || !g_on) || force || g_sync_load || c.must_show) return sb;
    if (g_switch_budget <= 0 && g_hold.left > 0 && holding_back() && (c.cur < 0 || (c.cur == kLeanBand && sb == kFarBand))) { --g_hold.left; return sb; }  // somebody would miss it
    if (take_switch(c)) return sb;
    return c.cur >= 0 && c.obj[c.cur] ? c.cur : -1;
}
// Whether a node wants its children shown instead of itself (with hysteresis on the side it is on).
bool wants_sub(const Node& n, const Cell& c) {
    const double split = kSplitK * c.size_m;
    // A big piece reaching past the drawn distance would show all of its lights, up to its whole size beyond it
    // (1.1.1: lights ~100 km past a 50 km setting at altitude). It splits, so the pieces past the edge show nothing.
    const bool edge = !too_far(n, c) && c.edge_m + 1.5 * c.size_m > g_vis_radius && c.size_m > 0.04 * g_vis_radius;
    return edge || (n.sub ? c.tree_m < split * (1 + kHyst) : c.tree_m < split * (1 - kHyst));
}

// Can this piece take over from the one it is a quarter of? One that is too close for a file of its own passes that on to its
// own quarters: without that a camera that came down fast left the big piece with its few lights on screen for good.
bool loaded(Node& n) {
    Cell& c = g_cells[n.cell];
    if (too_far(n, c) || behind_hill(n.cell)) return true;  // shows nothing anyway
    if (too_close(n, c)) {
        bool all = true;
        for (Node& k : n.kids()) { visit(k, n.cell); all = loaded(k) && all; leave_kids(k); }
        n.kids_in = true;
        return all;
    }
    if (first_band(c) >= 0) return true;
    c.soon = g_frame;
    return false;
}
bool in_date(const Node& n) {
    if (!too_close(n, g_cells[n.cell])) return up_to_date(n.cell);
    bool all = true;
    for (const Node& k : n.kids()) all = k.cell >= 0 && in_date(k) && all;
    return all;
}

// force: the parent just handed over to this node this frame, so it must show what it can now.
void walk(Node& n, bool force = false) {
    Cell& c = g_cells[n.cell];
    auto show = [&](bool now) {
        if (behind_hill(n.cell)) {  // its files stay ready; a few a frame go
            c.tgt = c.cur >= 0 && (g_switch_budget <= 0 || g_seen_first) ? c.cur : -1;
            if (c.cur >= 0 && c.tgt < 0) --g_switch_budget;
            return;
        }
        int b = first_band(c);
        // From the lamps of close by straight to its lean file: by way of the far one it changed twice.
        if (b == kFarBand && c.cur >= 0 && c.cur < kFarBand && c.obj[c.cur] && lean_wanted(c) && !up_to_date(n.cell)) b = c.cur;
        c.tgt = now ? b : gate_band(c, b, false);
        if (c.want >= 0 && first_band(c) < 0) { c.hole = g_frame; ++g_holes; }
    };
    if (n.kids().empty()) { show(force); return; }
    const double split = kSplitK * c.size_m;
    bool want_sub = wants_sub(n, c);
    // Joined again only after a while: an outside view that swings would have pieces split and joined all the time, and
    // every new instance costs X-Plane about 0.12 ms.
    if (want_sub) { c.split_t = g_walk_t; c.split_cam = c.tree_m < c.edge_m; c.marks |= kNear; }
    else if (n.sub && !g_sync_load && c.tree_m < split * kJoinFar && g_walk_t - c.split_t < join_us(c)) want_sub = true;
    const bool all = force || want_sub != n.sub, kids = c.tree_m < split * 1.3 || n.sub || want_sub;
    if (kids)
        for (Node& k : n.kids()) if (all || !rests(k)) visit(k, n.cell);  // prefetch the next level
    bool switched = false;
    if (want_sub && !n.sub && c.cur < 0 && !n.kids_live) {
        // Too coarse for its distance and showing nothing: hand straight over to the pieces (nothing to hand over,
        // so no forced switches).
        n.sub = true;
    } else if (want_sub != n.sub) {
        bool ready = true;
        if (want_sub) {
            for (Node& k : n.kids()) ready = loaded(k) && ready;  // (all are asked, not only the first)
            if (ready) for (Node& k : n.kids()) ready = in_date(k) && ready;
        } else if (first_band(c) >= 0) ready = up_to_date(n.cell);
        else { ready = false; c.soon = g_frame; }
        if (ready && take_switch(c, want_sub ? n.kids().size() : 1)) {
            n.sub = want_sub;
            switched = true;
            ++g_why[4];
        }
    }
    if (n.sub) {
        n.kids_live = n.kids_in = true;
        c.tgt = -1;
        for (Node& k : n.kids()) if (k.seen == g_walk_no) walk(k, force || switched);
        return;
    }
    show(switched || force);
    if (n.kids_live) for (Node& k : n.kids()) deactivate(k);
    if (!kids) { leave_kids(n); return; }
    n.kids_in = true;
    for (Node& k : n.kids()) {
        if (k.seen != g_walk_no) continue;
        leave_kids(k);
        Rest r;
        rest_visit(k, g_cells[k.cell], r);
        r.keep(k);
    }
}

// A replacement tile can take over once everything it would show is loaded (or is past the drawn distance).
bool cut_ready(const Node& n) {
    const Cell& c = g_cells[n.cell];
    if (n.sub) {
        for (const Node& k : n.kids())
            if (!cut_ready(k)) return false;
        return true;
    }
    if (too_far(n, c)) return true;
    if (first_band(c) < 0) return false;
    return n.kids().empty() || !wants_sub(n, c);
}

// Fade-in: lights that appear where nothing was shown (a new tile or block, not a switch between levels of
// detail) come on in kFadeSteps quarters over kFadeS instead of all at once. Per-instance dusk values only:
// no extra objects, at most kFadeSets instance updates per frame.
std::vector<int> g_fading;

// hidden: instances are made invisible (a replacement tile getting ready); the sweep shows them.
// dis: the dissolve this node is part of (its parent, or one above, is handing over).
// going: another one took over from the pieces above it; the walk did not look at it.
void apply(Node& n, bool covered = false, bool hidden = false, Dissolve* dis = nullptr, bool going = false) {
    Cell& c = g_cells[n.cell];
    int tgt = g_on ? c.tgt : -1;
    if (g_day_off && tgt >= 0) {  // daylight: no instances at all (every light would be hidden anyway)
        if (c.cur < 0 || g_sync_load) tgt = -1;
        else if (g_switch_budget > 0) { --g_switch_budget; tgt = -1; }
        else tgt = c.cur;  // taken down over a few frames, not all in one
    }
    const bool was = c.cur >= 0, kids_were = n.kids_live;
    Dissolve own;
    const bool unseen = tgt < 0 && c.hill == kBehind && !n.sub && !kids_were;  // goes because the ground hides it
    const bool mine = !dis && (tgt != c.cur || n.sub != n.kids_live) && (was || kids_were) && !hidden && !unseen && can_dissolve(c);
    if (mine) dis = &own;
    if (tgt != c.cur) {
        end_dissolves_of(n.cell);
        if (dis && c.inst && !c.hidden) ghost_out(*dis, n.cell, nullptr);
        else inst_drop(n.cell);
        c.cur = tgt;
        if (c.cur >= 0) {
            c.inst = make_instance(c.obj[c.cur]);
            inst_made(n.cell);
            c.must_show = false;
            const bool fade = !hidden && !was && !covered && !kids_were && !g_sync_load && g_fx[0] > 0 && c.hill != kBack;
            const bool part = dis && !fade && !hidden;
            c.fade_step = fade ? 0 : 255;
            c.hidden = hidden;
            if (part) dissolve_in(*dis, n.cell);
            if (fade) { c.fade_t0 = qpc_us(); g_fading.push_back(n.cell); }
            place(c, fade || hidden || part ? 0.0f : g_fx[0]);
            c.ver_all = g_ver_all;
            c.ver_flick = g_ver_flick;
        }
        ++g_swaps;
    }
    if (n.sub || n.kids_live) {  // one more pass after a merge, to take the children's instances away
        const bool go = going || !n.sub;
        for (Node& k : n.kids()) {
            if (!go && k.seen != g_walk_no) continue;  // (nothing there can change)
            apply(k, covered || was, hidden, dis, go);
            if (go) k.due = 0;
        }
        n.kids_live = n.sub;
    }
    if (mine) start_dissolve(std::move(own));
    if (going || g_sync_load) return;
    Rest r;
    rest_visit(n, c, r);
    rest_walk(n, c, r);
    if (n.kids_in) for (const Node& k : n.kids()) r.also(k);
    r.keep(n);
}

// Shown pieces, in turn, after the camera moved: do they still have the lamps this view wants? (About 2 us each.)
void tick_views() {
    static size_t cursor = 0;
    for (size_t n = 0; n < std::min<size_t>(g_live.size(), 2000) && g_views_left > 0 && g_far_budget > 0; ++n) {
        const size_t at = cursor++ % g_live.size();
        if (g_live_checked[at] == g_view_ver || g_live_checked[at] == kNotFar) continue;
        const int ci = g_live[at];
        Cell& c = g_cells[ci];
        if (c.checked == g_view_ver || !is_far(c.cur) || c.fstate[kFarBand] != 2 || c.loading[kFarBand] || c.fade_step != 255 || c.ghosts) continue;  // busy: looked at when it is done
        if (c.cur == kLeanBand && !g_been.back().outside && ((g_view_ver + (uint32_t)ci) & 3)) { g_live_checked[at] = c.checked = g_view_ver; continue; }  // only the reserve: a quarter of them each time
        --g_views_left;
        catch_up(c);
        const int less = g_less_budget;
        far_check(ci);
        if (less > 0 || g_less_budget > 0 || (g_stir < 20 && !(fixed_lights() && zoomed(c) > 1))) g_live_checked[at] = c.checked = g_view_ver;
    }
}

bool try_swap(Tile& t);
void run_reveal();
// Before the walks of a frame: how far the camera went, and whether something changed that all pieces hang on.
void begin_walks() {
    if (g_sync_load) g_cam_ecef = geo::to_ecef(g_cam_lat, g_cam_lon, g_cam_alt);  // (loop_cb did it)
    static Eye e0;
    static double vis0 = 0;
    take_eye();
    auto len = [](double x, double y, double z) { return std::sqrt(x * x + y * y + z * z); };
    double m = len(g_from.cx - e0.cx, g_from.cy - e0.cy, g_from.cz - e0.cz);
    if (g_from.fixed) m = std::max(m, len(g_from.ax - e0.ax, g_from.ay - e0.ay, g_from.az - e0.az));
    m += kEdgeHold * std::fabs(g_vis_radius - vis0);
    g_odo = std::isfinite(m) ? g_odo + m : g_odo;
    e0 = g_from;
    vis0 = g_vis_radius;
    struct Mode {
        bool fixed, passing, on, day_off, guarded, sky, sync, zoom_done;
        int range, wgen;
        uint32_t view;
        float spot;
        double ground_mid;
        bool operator==(const Mode& o) const {
            return fixed == o.fixed && passing == o.passing && on == o.on && day_off == o.day_off && guarded == o.guarded && sky == o.sky && sync == o.sync && zoom_done == o.zoom_done &&
                   range == o.range && wgen == o.wgen && view == o.view && spot == o.spot && ground_mid == o.ground_mid;
        }
    };
    static Mode was{};
    const bool f = g_from.fixed;  // (the pieces in reserve, rest_visit)
    const Mode now{f, g_from.passing, g_on, g_day_off, g_guard.limit_km > 0, g_sky != nullptr, g_sync_load, f && g_walk_t - g_zoom_t > 1e6, g_range_km, g_wgen, f ? g_view_ver : 0, f ? g_spot : 0, g_ground_mid};
    if (!(now == was) || !std::isfinite(m)) ++g_mode;
    was = now;
    g_walk_turn = (int)((g_frame >> 2) & 15);
}
void begin_walk(Tree& t, bool full) {
    ++g_walk_no;
    ++g_walks;
    g_walked = &t.last;
    g_walk_full = full || g_never_rest || g_sync_load || t.last.mode != g_mode;
}
void end_walk(Tree& t) { t.last = {g_from, g_walk_t, g_mode}; }
// Processor time of this thread: much less than the clock says means it was waiting (for memory, a disk or another thread).
double thread_cpu_us() {
#ifdef _WIN32
    FILETIME a, b, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &a, &b, &k, &u)) return 0;
    return ((double)k.dwLowDateTime + (double)u.dwLowDateTime + 4294967296.0 * ((double)k.dwHighDateTime + (double)u.dwHighDateTime)) / 10;
#else
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
#endif
}
void select_lamps() {
    double t_sel0 = g_walk_t = qpc_us();
    begin_walks();
    g_load_reqs.clear();
    g_pose_budget = 150;
    g_switch_budget = g_sync_load ? (1 << 30) : xp_switch_allowance();
    g_switch_denied = 0;
    g_seen_first = g_seen_denied;
    g_seen_denied = 0;
    take_late_loads();
    run_reveal();
    g_far_budget = g_sync_load ? 0 : g_been.back().outside ? 24 : 6;  // in the cockpit slowly, so nobody sees it
    // Fewer lamps than a piece has: only while nothing else is waiting.
    g_less_budget = g_sync_load || g_loads_pending > 2 || g_seen_waiting > 0 ? 0 : 1;
    // All shown pieces within a second; while the camera moves by itself, at once.
    g_views_left = g_sync_load ? 0 : g_stir < 20 ? std::min(100, 1 + (int)((double)g_live.size() * g_cam_dt)) : 100;
    g_sky_new = 100;
    g_asks_left = 200;
    g_glow_budget = g_sync_load ? 0 : 10;
    const double t_late = qpc_us(), cpu0 = thread_cpu_us();
    tick_views();
    tick_leans();
    const double t_far = qpc_us();
    double tile_most = 0;
    int tile_lat = 0, tile_lon = 0;
    int swaps_left = g_sync_load ? (1 << 30) : 1;  // tile replacements taking over: one per frame
    int ti = 0;
    for (auto& [k, t] : g_tiles) {
        if (!g_sync_load && qpc_us() - t_sel0 > kWalkBudgetUs + g_xp_limit_us) g_switch_budget = 0;  // over time: all keep what they show
        struct Clock {  // the slowest tile of the frame, for the log
            double t0, &most; int &lat, &lon; const Tile& t;
            ~Clock() { const double us = qpc_us() - t0; if (us > most) { most = us; lat = t.lat; lon = t.lon; } }
        } clock{qpc_us(), tile_most, tile_lat, tile_lon, t};
        if (t.repl && swaps_left > 0 && try_swap(t)) --swaps_left;
        if (t.state != T_READY || !t.tree || t.revealing) continue;
        // Far tiles change slowly: each is walked every 4th frame (in turn). So are near ones with nothing left to do, until
        // the camera has moved: the walk is nearly all of the plugin's time in a frame.
        ++ti;
        const Vec3 moved = g_cam_ecef - t.walked_from;
        if (g_tune.stagger && !g_sync_load && !t.fresh && g_walk_all <= 0 && ((g_frame + ti) & 3) != 0 &&
            (t.near_m > kStaggerM || (t.idle && moved.dot(moved) < kWalkM * kWalkM))) continue;
        const size_t open = g_open + g_switch_denied + g_swaps;
        Node& root = t.tree->nodes[0];
        begin_walk(*t.tree, t.fresh || g_walk_all > 0);
        if (!rests(root)) {
            visit(root, -1);
            walk(root, t.fresh);  // just swapped in: shows everything it has now, whatever the budget
            apply(root, t.fresh);
        }
        end_walk(*t.tree);
        t.idle = open == g_open + g_switch_denied + g_swaps;
        t.walked_from = g_cam_ecef;
        t.fresh = false;
    }
    if (g_walk_all > 0) --g_walk_all;
    double t_walk = qpc_us();
    step_time(S_WALK, t_walk - t_sel0);
    if (t_walk - t_sel0 > 50e3) {
        std::string calls;
        for (int k = 0; k < 4; ++k) {
            char b[96];
            std::snprintf(b, sizeof b, "%s %s %u (max %.1f ms, %u slow)", k ? "," : "", kXpNames[k], g_xpf[k].n, g_xpf[k].max / 1000, g_xpf[k].slow);
            calls += b;
        }
        log("stream: slow frame: walk %.0f ms, of which X-Plane object calls %.0f ms:%s; finished files %.0f ms, far files %.0f ms, slowest tile %+03d%+04d %.0f ms; %.0f ms of processor time",
            (t_walk - t_sel0) / 1000, g_xp_frame_us / 1000, calls.c_str(), (t_late - t_sel0) / 1000, (t_far - t_late) / 1000, tile_lat, tile_lon, tile_most / 1000,
            (thread_cpu_us() - cpu0) / 1000);
    }
    std::sort(g_load_reqs.begin(), g_load_reqs.end(), [](const LoadReq& a, const LoadReq& b) { return a.prio < b.prio; });
    g_seen_waiting = 0;
    for (const LoadReq& r : g_load_reqs) {
        if (g_loads_pending >= kMaxInFlightSeen) { g_seen_waiting = 1; break; }
        if (!r.seen && g_loads_pending >= kMaxInFlight) continue;
        if (g_sync_load && qpc_us() > g_sync_deadline) break;  // preload: never past its time limit, even mid-pass
        Cell& c = g_cells[r.cell];
        if ((c.obj[r.band] && !c.stale[r.band]) || c.loading[r.band]) continue;
        c.loading[r.band] = true;
        ++g_loads_pending;
        char suffix[24];
        band_suffix(suffix, sizeof suffix, r.band, c.wg[r.band]);
        std::string p = g_rel_gen + c.path + suffix;
        for (auto& ch : p)
            if (ch == '\\') ch = '/';
        if (g_sync_load) loaded_cb(XPLMLoadObject(p.c_str()), new LoadRef{r.cell, c.gen, r.band, c.wg[r.band], qpc_us(), c.far_file, r.band == kLeanBand ? c.lean->file : LeanFile{}});
        else XPLMLoadObjectAsync(p.c_str(), loaded_cb, new LoadRef{r.cell, c.gen, r.band, c.wg[r.band], qpc_us(), c.far_file, r.band == kLeanBand ? c.lean->file : LeanFile{}});
    }
    double t_load = qpc_us();
    step_time(S_LOAD, t_load - t_walk);
    // Unload objects nobody needs any more (512 cells per frame, round robin).
    for (int n = 0; n < 512 && !g_cells.empty() && (!g_xp_busy || g_sync_load); ++n) {
        int ci = (int)(g_unload_cursor++ % g_cells.size());
        if (g_walk_t < g_spare[ci]) continue;
        Cell& c = g_cells[ci];
        if (!c.alive || c.ghosts) continue;
        bool more = false;
        for (int b = 0; b < kNumBands; ++b) more |= c.obj[b] && b != c.cur;
        if (!more) { g_spare[ci] = kNever; continue; }
        catch_up(c);
        const bool reach = g_walk_t - c.stamp < kKeepS * 1e6;
        bool keep = reach;  // all of them, and only time or another want can change that
        for (int b = 0; b < kNumBands; ++b) if (c.obj[b] && b != c.cur) keep &= b != kLeanBand && spike::keep_band(b, c.want, c.prep, true, c.level == 0);
        if (keep) { g_spare[ci] = c.stamp + kKeepS * 1e6; continue; }
        for (int b = 0; b < kNumBands; ++b) {
            if (!c.obj[b] || b == c.cur) continue;
            if (b == kLeanBand) {  // of no use once the camera is somewhere else
                lean_check(c);
                if (c.loading[b] || (c.lean->ok && reach && c.want == kFarBand)) continue;
                xp_unload(c.obj[b]); c.obj[b] = nullptr; ++g_unloads;
                wake(c);
                c.fstate[b] = 0;
                c.stale[b] = false;
                continue;
            }
            if (reach && std::min(c.near_m, c.edge_m) < kKeepNearM) continue;  // near the camera, or the aircraft it comes back to
            if (!spike::keep_band(b, c.want, c.prep, reach, c.level == 0)) { xp_unload(c.obj[b]); c.obj[b] = nullptr; ++g_unloads; wake(c); }
        }
    }
    step_time(S_UNLOAD, qpc_us() - t_load);
}

void destroy_all_instances() {
    end_dissolves();
    while (!g_live.empty()) {
        const int ci = g_live.back();
        inst_drop(ci);
        g_cells[ci].cur = -1;
    }
}

// A tile going away (unloaded, or replaced by a new read): its shown lights go at once; its cells are freed a
// slice per frame (reap_cells) and its tree on a worker.
// keep_shown: cells still showing are listed there instead, and keep their instance until the sweep takes
// it down (a tile handing over); every other cell is freed a slice per frame.
void retire_tree(Tile& t, std::vector<int>* keep_shown = nullptr) {
    if (!t.tree) return;
    for (const Node& n : t.tree->nodes) {
        if (n.cell < 0) continue;
        Cell& c = g_cells[n.cell];
        catch_up(c);
        c.in = false;
        c.tw = nullptr;
        c.node = nullptr;
        c.tgt = -1;
        c.dying = true;
        if (keep_shown && c.inst) { keep_shown->push_back(n.cell); continue; }
        inst_drop(n.cell);
        c.cur = -1;
        g_dying.push_back(n.cell);
    }
    g_src_bytes -= t.tree->lamp_bytes;
    g_trash.push_back(std::move(t.tree));
    g_purge_writes = true;
}
void purge_writes() {
    g_purge_writes = false;
    g_jobs.erase(std::remove_if(g_jobs.begin(), g_jobs.end(),
                                [](const Job& j) {
                                    return j.type == J_WRITE && j.cell >= 0 && j.cell < (int)g_cells.size() && g_cells[j.cell].dying &&
                                           g_cells[j.cell].gen == j.gen;
                                }),
                 g_jobs.end());
}
void reap_cells() {
    const double t0 = qpc_us();
    if (g_purge_writes && !flush_jobs()) return;  // the next frame
    int n = 0;
    while (!g_dying.empty()) {
        if ((++n & 31) == 0 && !g_sync_load && qpc_us() - t0 > 700.0) break;
        if (g_xp_busy && !g_sync_load) break;
        int ci = g_dying.back();
        g_dying.pop_back();
        if (g_cells[ci].alive && g_cells[ci].dying) free_cell(ci);
    }
    if (!g_trash.empty() && (g_trash.size() > 4096 || g_dying.empty())) {
        Job j;
        j.type = J_FREE;
        j.prio = 1e13;
        j.trash = std::make_shared<std::vector<std::shared_ptr<const void>>>(std::move(g_trash));
        g_trash.clear();
        push_job(std::move(j));
    }
}

// ---- tiles: which ones, and their build pipeline ------------------------------------------------
double g_ahead_lat = 0, g_ahead_lon = 0;  // where the aircraft will be in kAheadS (read-ahead centre)
bool g_ahead_ok = false;
double g_preload_cap_m = 0;  // > 0 while preloading: only tiles this close
double g_from_lat = 0, g_from_lon = 0;  // from here: the camera, or with an outside view the aircraft
double tile_near(int lat, int lon) { return tile_near_from(g_from_lat, g_from_lon, lat, lon); }
// Distance used to pick and keep tiles: from the camera, or from the read-ahead point (counted a bit further).
double tile_need(int lat, int lon) {
    double d = tile_near(lat, lon);
    if (g_ahead_ok) d = std::min(d, tile_near_from(g_ahead_lat, g_ahead_lon, lat, lon) + 10000.0);
    return d;
}


// "Off near these airports": ICAO codes from the settings, placed with apt.dat's airport reference points.
bool g_zones_resolved = false;
void resolve_zones() {
    g_zones.clear();
    g_zones_resolved = g_airports_ready;
    if (!g_zones_resolved) return;
    std::string missing;
    for (const auto& o : spike::parse_off_near(g_set.off_near)) {
        auto it = g_airports.centers.find(o.icao);
        if (it == g_airports.centers.end()) { missing += " " + o.icao; continue; }
        g_zones.push_back({it->second.lat, it->second.lon, o.km * 1000.0});
    }
    if (!g_set.off_near.empty())
        log("stream: off near airports \"%s\": %zu areas without LumenGrid lights%s%s", g_set.off_near.c_str(), g_zones.size(),
            missing.empty() ? "" : "; not found in any apt.dat:", missing.c_str());
}

// Far tiles are built with the coarse levels only (pieces of ~7 km and up): seen from 80 km and more, finer pieces
// are never shown, and they were most of the RAM (2.5 GB at cruise over Europe) and of the build and write work.
// When the camera (or the read-ahead point) comes within kDeepenM, the tile is read again with every level and
// swapped in when ready; the coarse one shows meanwhile.
constexpr int kFarDepth = 4;
constexpr double kDeepM = 80000.0, kDeepenM = 60000.0;
double near3(double horiz_m) { return std::hypot(horiz_m, std::max(0.0, g_cam_alt)); }
int depth_for(double horiz_m) { return near3(horiz_m) < kDeepM ? kTreeDepth : kFarDepth; }
uint32_t g_dir_seq = 0;
Tile make_tile(int la, int lon, double d, int depth) {
    Tile t;
    t.lat = la;
    t.lon = lon;
    t.gen = ++g_tile_gen;
    t.near_m = d;
    t.depth = depth;
    char dir[48];
    std::snprintf(dir, sizeof dir, "t%+03d%+04d_%u", la, lon, ++g_dir_seq);  // own folder: a late delete never hits a newer read
    t.dir = dir;
    t.work = std::make_shared<TileWork>();
    t.work->lat = la;
    t.work->lon = lon;
    t.work->probe = d < kProbeM && depth == kTreeDepth;
    t.work->opt = g_opt;
    t.work->max_depth = depth;
    for (const auto& z : g_zones)
        if (tile_near_from(z.lat, z.lon, la, lon) < z.r_m) t.work->zones.push_back(z);
    t.state = T_READING;
    Job j;
    j.type = J_READ;
    j.prio = d;
    j.lat = la;
    j.lon = lon;
    j.gen = t.gen;
    j.work = t.work;
    push_job(std::move(j));
    return t;
}
void retire_tile(Tile& t, std::vector<int>* keep_shown = nullptr);

void update_tiles() {
    if (!g_zones_resolved && g_airports_ready) resolve_zones();
    static double high = 0;  // with an outside view the distance only grows
    high = fixed_lights() ? std::max(high, g_high_alt) : g_high_alt;
    g_from_lat = g_cam_lat; g_from_lon = g_cam_lon;
    if (fixed_lights()) { double alt; geo::from_ecef(g_middle, g_from_lat, g_from_lon, alt); }
    // Horizon distance from the camera height, plus 30 km so lamps just below the horizon still show; or the
    // user's distance. Tiles are read a fixed margin further (and ahead along the track), so the far blocks are
    // ready before they come into view, without reading hundreds of km of scenery nobody sees.
    Radii rr = radii_for(std::max(g_cam_alt, high), eff_range_km());  // (not in and out with every swing of an outside view)
    const double keep_m = rr.load + 60000.0;  // tiles are unloaded only well past the full loading distance
    if (g_preload_cap_m > 0) { rr.vis = std::min(rr.vis, g_preload_cap_m); rr.load = std::min(rr.load, g_preload_cap_m); }
    if (std::fabs(rr.vis - g_vis_radius) > 5000.0 || std::fabs(rr.load - g_radius) > 5000.0)
        log("stream: drawing lights to %.0f km, loading scenery to %.0f km (camera %.0f m%s)", rr.vis / 1000, rr.load / 1000, g_cam_alt,
            g_guard.limit_km > 0 ? ", shortened by the FPS guard" : g_range_km > 0 ? ", distance set in settings" : "");
    g_vis_radius = rr.vis;
    g_radius = rr.load;
    // Poles: tiles stop at 89 N / -90 S; near them every longitude is close, so the whole ring is scanned.
    double coslat = std::max(0.02, std::cos(std::min(89.0, std::fabs(g_from_lat)) * geo::kDeg));
    double reach = g_radius + (g_ahead_ok ? kAheadMaxM : 0.0);
    double dlat = reach / 110574.0, dlon = std::min(180.0, reach / (111320.0 * coslat));
    for (int la = (int)std::floor(g_from_lat - dlat); la <= (int)std::floor(g_from_lat + dlat); ++la)
        for (int lo = (int)std::floor(g_from_lon - dlon); lo <= (int)std::floor(g_from_lon + dlon); ++lo) {
            if (la < -90 || la > 89) continue;
            int lon = ((lo + 180) % 360 + 360) % 360 - 180;
            double d = tile_need(la, lon);
            if (d > g_radius) continue;
            auto key = std::make_pair(la, lon);
            if (g_tiles.count(key)) continue;
            g_tiles.emplace(key, make_tile(la, lon, d, depth_for(d)));
        }
    // Coarse tiles coming near: read again with every level (shown when ready).
    for (auto& [k, t] : g_tiles) {
        if (t.state != T_READY || t.depth >= kTreeDepth || t.repl) continue;
        double d = tile_need(t.lat, t.lon);
        if (near3(d) >= kDeepenM) continue;
        t.repl = std::make_shared<Tile>(make_tile(t.lat, t.lon, d, kTreeDepth));
        t.repl_t0 = qpc_us();
    }
    // Unload tiles well past the radius.
    for (auto it = g_tiles.begin(); it != g_tiles.end();) {
        Tile& t = it->second;
        t.near_m = tile_near(t.lat, t.lon);
        if (tile_need(t.lat, t.lon) < keep_m) { ++it; continue; }
        retire_tile(t);
        log("stream: tile %+03d%+04d unloaded (%.0f km away)", t.lat, t.lon, t.near_m / 1000);
        g_hills.erase(it->first);
        it = g_tiles.erase(it);
    }
}

// A worker has built the tile: it is of use from now on.
void tile_built(Tile& t) {
    TileWork& w = *t.work;
    t.tree = std::move(w.tree);
    if (t.tree->nodes.empty()) { t.tree.reset(); t.state = T_EMPTY; g_trash.push_back(std::move(t.work)); return; }
    g_src_bytes += t.tree->lamp_bytes;
    t.state = T_READY;
    if (w.hills) { g_hills[{t.lat, t.lon}] = w.hills; g_hills_new = true; ++g_hills_ver; }
    g_checks.insert(g_checks.end(), w.checks.begin(), w.checks.end());
    ++g_tiles_built;
    log("stream: tile %+03d%+04d ready: %zu lamps, %zu road km, %s %.0f ms + build %.0f ms, %zu cells (%s), ground %s (%zu DSF terrain points), lamp mix: %s%s", t.lat, t.lon,
        t.lamps, (size_t)w.st.road_km, w.from_cache ? "from cache" : "read", w.read_ms, w.build_ms, t.tree->nodes.size(), t.depth < kTreeDepth ? "far: coarse levels" : "all levels", w.from_cache ? "from cache" : w.exact ? "exact, from the mesh" : w.keys.empty() ? "from DSF mesh" : "probed", w.elev.samples,
        lamps::region_mix(t.lat + 0.5, t.lon + 0.5).name, w.from_cache || w.elev.ok() || !w.keys.empty() ? "" : " - NO ground height source: lamps at sea level");
    g_trash.push_back(std::move(t.work));
}

void retire_tile(Tile& t, std::vector<int>* keep_shown) {
    if (t.repl) { retire_tile(*t.repl); t.repl.reset(); }
    retire_tree(t, keep_shown);
    if (t.state == T_READY) {
        Job j;
        j.type = J_DELETE_DIR;
        j.prio = 1e12;
        j.path = g_gen_dir + t.dir;
        push_job(std::move(j));
    }
    if (t.work) g_trash.push_back(std::move(t.work));
    t.state = T_EMPTY;
}

// Options changed: every tile is read again in the background, and keeps showing its old lights until its new
// ones are loaded, then swaps (1.1.1: everything went dark and came back over minutes, area by area).
void reload_all_tiles() {
    int n = 0;
    for (auto it = g_tiles.begin(); it != g_tiles.end();) {
        Tile& t = it->second;
        if (t.state == T_READY || t.state == T_EMPTY) {
            if (t.repl) { retire_tile(*t.repl); t.repl.reset(); }
            double d = tile_need(t.lat, t.lon);
            t.repl = std::make_shared<Tile>(make_tile(t.lat, t.lon, d, t.depth));
            t.repl_t0 = qpc_us();
            ++n;
            ++it;
        } else {  // still being read: start over
            retire_tile(t);
            it = g_tiles.erase(it);
        }
    }
    g_last_tile_update = 0;
    log("stream: light options changed - placing lamps again in %d areas; each keeps its old lights until the new ones are ready", n);
}

// A replacement takes over once all it would show is loaded (or after 60 s), in the same frame the old
// tile's lights go: no gap, no double lights.
// Everything the tile would show has its instance (made hidden while handing over).
bool all_made(const Node& n) {
    if (g_day_off || !g_on) return true;  // daylight or lamps OFF: nothing is set up, so there is nothing to wait for
    const Cell& c = g_cells[n.cell];
    if (n.sub) {
        for (const Node& k : n.kids())
            if (!all_made(k)) return false;
        return true;
    }
    if (too_far(n, c)) return true;
    return c.inst && (n.kids().empty() || !wants_sub(n, c));
}
void collect_shown(const Node& n, std::vector<Reveal::Item>& out) {
    const Cell& c = g_cells[n.cell];
    if (c.inst) out.push_back({c.lon, n.cell, c.gen});
    if (n.sub || n.kids_live)
        for (const Node& k : n.kids()) collect_shown(k, out);
}

// The handover sweep: west to east across the tile, the new tile's instances are shown and the old one's
// taken down, as many per frame as X-Plane allows (at most a thin strip is doubled or missing meanwhile).
void run_reveal() {
    Reveal& v = g_reveal;
    if (v.items.empty()) return;
    while (v.i < v.items.size()) {
        if (g_xp_busy && !g_sync_load) return;
        const Reveal::Item it = v.items[v.i++];
        Cell& c = g_cells[it.cell];
        if (c.gen != it.gen || !c.alive) continue;
        if (c.dying) {  // the old tile's
            inst_drop(it.cell);
            c.cur = -1;
            g_dying.push_back(it.cell);
        } else if (c.inst && c.hidden) {
            c.hidden = false;
            place(c, g_fx[0]);
            c.ver_all = g_ver_all;
            c.ver_flick = g_ver_flick;
        }
    }
    auto t = g_tiles.find(v.tile);
    if (t != g_tiles.end()) t->second.revealing = false;
    v = Reveal{};
}

// A replacement tile takes over in three steps, so no frame makes a whole tile's worth of X-Plane calls (the
// 1.2 freezes): it loads what it would show (deciding only); then its instances are made hidden, a few per
// frame under the switch budget, while the old tile still shows; then the sweep shows it.
bool try_swap(Tile& t) {
    if (holding_back()) return false;
    Tile& r = *t.repl;
    bool go = r.state == T_EMPTY;
    if (r.state == T_READY && r.tree) {
        begin_walk(*r.tree, true);
        visit(r.tree->nodes[0], -1);
        const int budget = g_switch_budget, denied = g_switch_denied;
        if (!r.handing) g_switch_budget = 1 << 30;  // deciding only: no X-Plane calls, so no budget used
        walk(r.tree->nodes[0]);
        if (!r.handing) { g_switch_budget = budget; g_switch_denied = denied; }
        const double age = qpc_us() - t.repl_t0;
        if (!r.handing && (cut_ready(r.tree->nodes[0]) || age > 60e6)) r.handing = true;
        else if (r.handing) apply(r.tree->nodes[0], true, true);
        end_walk(*r.tree);
        go = r.handing && (all_made(r.tree->nodes[0]) || age > 120e6);
    }
    if (!go || !g_reveal.items.empty() || (g_xp_busy && !g_sync_load)) return false;
    Reveal v;
    v.tile = {t.lat, t.lon};
    if (r.state == T_READY && r.tree) collect_shown(r.tree->nodes[0], v.items);
    std::vector<int> old;
    std::shared_ptr<Tile> keep = std::move(t.repl);
    retire_tile(t, &old);
    for (int ci : old) v.items.push_back({g_cells[ci].lon, ci, g_cells[ci].gen});
    t = std::move(*keep);
    t.handing = false;
    std::stable_sort(v.items.begin(), v.items.end(), [](const Reveal::Item& a, const Reveal::Item& b) { return a.lon < b.lon; });
    t.revealing = !v.items.empty();
    g_reveal = std::move(v);
    run_reveal();
    return true;
}

// Brightness changed: the lamps stay where they are, only their light files are written again. Each band
// keeps showing the old file until the new one is loaded, then swaps, so nothing goes dark.
void refresh_light_files(bool far_only) {
    ++g_wgen;
    std::fill(g_live_lean.begin(), g_live_lean.end(), 0);
    for (Cell& c : g_cells) {
        if (!c.alive) continue;
        for (int b = far_only ? kFarBand : 0; b < kNumBands; ++b) {
            if (c.fstate[b] != 0) c.fstate[b] = 0;
            if (c.obj[b]) c.stale[b] = true;
        }
    }
    log("stream: light files written again (generation %u): %s changed", (unsigned)g_wgen, far_only ? "width of the view" : "brightness, colour, quality or late-night state");
}

void process_done() {
    std::vector<Job> done;
    {
        std::unique_lock<std::mutex> lk(g_mx, std::defer_lock);
        if (g_sync_load) lk.lock();
        else if (!lk.try_lock()) return;  // the next frame takes them
        done.swap(g_done);
    }
    for (Job& j : done) {
        if (j.type == J_WRITE) {
            if (j.cell < 0 || j.cell >= (int)g_cells.size()) continue;
            Cell& c = g_cells[j.cell];
            if (!c.alive || c.gen != j.gen || c.wg[j.band] != j.wgen) continue;  // freed, or written before a brightness change
            c.fstate[j.band] = j.ok ? 2 : 3;
            wake(c);
            c.lights[j.band] = j.count;
            if (j.band == kFarBand) c.both = j.both;
            if (j.band == kLeanBand) { c.lean->file.both = j.both; c.lean->file.cut = j.less; }
            c.flick[j.band] = j.flick > 0;
            ++g_writes_done;
            continue;
        }
        if (j.type == J_DELETE_DIR) continue;
        if (j.type == J_SKY) { take_sky(std::move(j.sky)); continue; }
        if (j.type == J_CUT) { take_cut(std::move(j.look)); continue; }
        auto it = g_tiles.find({j.lat, j.lon});
        if (it == g_tiles.end()) continue;  // tile unloaded meanwhile
        Tile* tp = &it->second;
        if (tp->gen != j.gen) {
            if (tp->repl && tp->repl->gen == j.gen) tp = tp->repl.get();
            else continue;  // replaced or unloaded meanwhile
        }
        Tile& t = *tp;
        if (j.type == J_READ) {
            TileWork& w = *t.work;
            t.lamps = w.lamps.size();
            if (w.lamps.empty()) {
                t.state = T_EMPTY;
                g_trash.push_back(std::move(t.work));
                continue;
            }
            t.state = w.keys.empty() ? T_BUILDING : T_PROBE;
            if (t.state == T_BUILDING) {
                Job b;
                b.type = J_BUILD;
                b.prio = t.near_m;
                b.lat = t.lat;
                b.lon = t.lon;
                b.gen = t.gen;
                b.work = t.work;
                b.path = t.dir;
                push_job(std::move(b));
            }
        } else if (j.type == J_BUILD) {
            tile_built(t);
        }
    }
    if (!done.empty()) {  // finished jobs can hold the last reference to big data: let a worker drop them
        Job f;
        f.type = J_FREE;
        f.prio = 1e13;
        f.trash = std::make_shared<std::vector<Job>>(std::move(done));
        push_job(std::move(f));
    }
}

// Are the lamps at the right height? Compares up to 200 of them within 8 km with X-Plane's own ground, one a frame, and
// writes one line to Log.txt. Costs about 3 us a frame until it is done.
void check_ground() {
    static size_t next = 0, n = 0, over2 = 0;
    static double sum = 0, most = 0;
    if (g_sync_load || g_checks.empty() || !g_probe) return;
    for (int look = 0; look < 40; ++look) {
        if (next >= g_checks.size() || n >= 200) break;
        const TileWork::Check c = g_checks[next++];
        if (ground_dist(g_cam_lat, g_cam_lon, c.lat, c.lon) > 8000) continue;
        double x, y, z, la, lo, alt;
        XPLMWorldToLocal(c.lat, c.lon, c.ground, &x, &y, &z);
        XPLMProbeInfo_t info;
        info.structSize = sizeof info;
        if (XPLMProbeTerrainXYZ(g_probe, (float)x, (float)y, (float)z, &info) != xplm_ProbeHitTerrain) return;
        XPLMLocalToWorld(info.locationX, info.locationY, info.locationZ, &la, &lo, &alt);
        const double off = std::fabs(alt - c.ground);
        ++n; sum += off; most = std::max(most, off); over2 += off > 2;
        return;
    }
    if (n >= 20) log("stream: lamp heights against X-Plane's ground: %zu lamps near the camera, off by %.2f m on average, %.1f m at most, %zu by more than 2 m", n, sum / n, most, over2);
    g_checks.clear();
    next = n = over2 = 0; sum = most = 0;
}

// Terrain probes for near tiles, 2 ms per frame in total. Only those whose mesh could not be read (job_read).
double g_probe_pause_until = 0;
void probe_tiles() {
    double t0 = qpc_us();
    if (!g_sync_load && t0 < g_probe_pause_until) return;
    XPLMProbeInfo_t info;
    info.structSize = sizeof info;
    bool slow = false;
    for (auto& [k, tile] : g_tiles) for (Tile* tp : {&tile, tile.repl.get()}) {
        if (slow) break;
        if (!tp || tp->state != T_PROBE) continue;
        Tile& t = *tp;
        TileWork& w = *t.work;
        while (w.probed < w.keys.size()) {
            auto [i, jj] = w.keys[w.probed];
            double x, y, z;
            XPLMWorldToLocal(w.lat0 + i * w.dlat, w.lon0 + jj * w.dlon, 0, &x, &y, &z);
            const double p0 = qpc_us();
            const bool hit = XPLMProbeTerrainXYZ(g_probe, (float)x, (float)y, (float)z, &info) == xplm_ProbeHitTerrain;
            // X-Plane busy paging its terrain: a probe then takes 20 ms to 0.5 s. Wait 2 s instead of stalling.
            if (!g_sync_load && qpc_us() - p0 > 20000.0) { slow = true; g_probe_pause_until = qpc_us() + 2e6; }
            if (hit) {
                double la, lo, alt;
                XPLMLocalToWorld(info.locationX, info.locationY, info.locationZ, &la, &lo, &alt);
                w.lat_h[w.probed] = (float)alt;
            } else ++w.probe_miss;
            ++w.probed;
            // X-Plane's probe is usually ~3 us but can take a millisecond or more (terrain still paging in):
            // check the clock every 8 probes, and leave sooner while the sim is flying than while it is loading.
            if (slow || ((w.probed & 7) == 0 && qpc_us() - t0 > (g_sync_load ? 50000.0 : 1000.0))) break;
        }
        if (w.probed >= w.keys.size()) {
            t.state = T_BUILDING;
            Job b;
            b.type = J_BUILD;
            b.prio = t.near_m;
            b.lat = t.lat;
            b.lon = t.lon;
            b.gen = t.gen;
            b.work = t.work;
            b.path = t.dir;
            push_job(std::move(b));
        }
        if (qpc_us() - t0 > (g_sync_load ? 50000.0 : 1000.0)) break;
    }
    g_probe_ms += (qpc_us() - t0) / 1000.0;
}

// ---- measurement --------------------------------------------------------------------------------
struct Sample { float main_cpu_ms, frame_ms, gpu_ms, plugin_us; };
std::vector<Sample> g_win;
double g_last_frame_qpc = 0;
double g_last_cpu_us = -1;

float pctl(std::vector<float> v, double q) {
    if (v.empty()) return 0;
    size_t k = std::min(v.size() - 1, (size_t)(q * (v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}
std::string summarize(const char* label, const std::vector<Sample>& s) {
    std::vector<float> cpu, fr, gpu, pl;
    for (auto& x : s) { cpu.push_back(x.main_cpu_ms); fr.push_back(x.frame_ms); gpu.push_back(x.gpu_ms); pl.push_back(x.plugin_us); }
    auto avg = [](const std::vector<float>& v) { double a = 0; for (float f : v) a += f; return v.empty() ? 0.0 : a / v.size(); };
    char buf[400];
    std::snprintf(buf, sizeof buf, "%s,%zu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f", label, s.size(), avg(cpu), pctl(cpu, 0.5), pctl(cpu, 0.95), avg(fr),
                  pctl(fr, 0.95), avg(gpu), avg(pl), pl.empty() ? 0.0f : *std::max_element(pl.begin(), pl.end()));
    return buf;
}

size_t held_lights(size_t per_level[kNumLevels] = nullptr, size_t inst_level[kNumLevels] = nullptr) {
    if (!per_level && !inst_level) return g_held;
    for (int ci : g_live) {
        const Cell& c = g_cells[ci];
        if (per_level) per_level[c.level] += c.held_n;
        if (inst_level) ++inst_level[c.level];
    }
    return g_held;
}

struct Bench { bool running = false; int step = 0; double t0 = 0; std::vector<Sample> acc; std::vector<float> p50[2], p95[2], held[2], plug[2]; };
Bench g_bench;
const bool kBenchOn[] = {false, true, false, true, false, true};
constexpr int kBenchSteps = 6;
std::vector<std::string> g_csv;

void set_on(bool on) {
    g_on = on;
    if (!on) destroy_all_instances();
    XPLMCheckMenuItem(g_menu, g_mi_on, on ? xplm_Menu_Checked : xplm_Menu_Unchecked);
    XPLMCheckMenuItem(g_menu, g_mi_off, on ? xplm_Menu_Unchecked : xplm_Menu_Checked);
}

void dump_csv() {
    std::string path = g_dir + "stream_bench.csv";
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fputs("mode,frames,main_cpu_ms_avg,main_cpu_ms_p50,main_cpu_ms_p95,frame_ms_avg,frame_ms_p95,gpu_ms_avg,plugin_us_avg,plugin_us_max,lights_held\n", f);
    for (auto& r : g_csv) { std::fputs(r.c_str(), f); std::fputc('\n', f); }
    std::fclose(f);
}

void bench_frame(const Sample& s, double now) {
    double t = (now - g_bench.t0) / 1e6;
    bool on = kBenchOn[g_bench.step];
    if (t > 4.0 && s.frame_ms > 0) g_bench.acc.push_back(s);
    if (t <= 12.0) return;
    size_t held = held_lights();
    std::string row = summarize(on ? "ON" : "OFF", g_bench.acc) + "," + std::to_string(held);
    g_csv.push_back(row);
    log("stream: BENCH round %d %s", g_bench.step / 2 + 1, row.c_str());
    std::vector<float> cpu, pl;
    for (auto& x : g_bench.acc) { cpu.push_back(x.main_cpu_ms); pl.push_back(x.plugin_us); }
    g_bench.p50[on].push_back(pctl(cpu, 0.5));
    g_bench.p95[on].push_back(pctl(cpu, 0.95));
    g_bench.plug[on].push_back(pctl(pl, 0.5));
    g_bench.held[on].push_back((float)held);
    g_bench.acc.clear();
    if (++g_bench.step < kBenchSteps) {
        set_on(kBenchOn[g_bench.step]);
        g_bench.t0 = qpc_us();
        return;
    }
    g_bench.running = false;
    set_on(true);
    char buf[300];
    std::snprintf(buf, sizeof buf, "SUMMARY,ON,delta_p50=%+.2f ms,delta_p95=%+.2f ms,lights_held=%.0f,plugin_us_p50_on=%.1f,plugin_us_p50_off=%.1f",
                  pctl(g_bench.p50[1], 0.5) - pctl(g_bench.p50[0], 0.5), pctl(g_bench.p95[1], 0.5) - pctl(g_bench.p95[0], 0.5), pctl(g_bench.held[1], 0.5),
                  pctl(g_bench.plug[1], 0.5), pctl(g_bench.plug[0], 0.5));
    g_csv.push_back(buf);
    log("stream: %s", buf);
    dump_csv();
}

// ---- benchmark suite (menu): fixed scenes, hands off, for before/after comparisons -------------------------
// Each scene: the aircraft is placed and paused, the camera is held at a fixed spot and angle, the time is set
// (local), then LumenGrid waits until every light is loaded and measures 3 rounds of OFF then ON, 10 s each.
// Results go to Log.txt ("SUITE" lines) and LumenGrid/suite_results.csv; one X-Plane screenshot ON and one OFF.
struct Scene { const char* name; double lat, lon, alt, hdg, pitch, local_h, speed; bool load_only = false; };
const Scene kScenes[] = {
    {"LA_2000m_night", 33.960, -118.510, 2000, 90, -6, 23.0, 90},       // 15 km west of Inglewood, looking east
    {"KLGA_approach_night", 40.700, -73.935, 600, 31, -4, 23.0, 80},    // RWY 04 final over Brooklyn, Manhattan left
    {"EDDF_approach_night", 50.082, 8.766, 900, 249, -3, 23.0, 80},     // 25L/25R final, 15 km out
    {"FL350_Germany_night", 51.300, 9.500, 10668, 200, -4, 23.0, 230},  // over Kassel, looking towards Frankfurt
    {"Manhattan_10000ft_night", 40.600, -74.030, 3048, 20, -12, 23.0, 120},  // over the Narrows, Manhattan ahead
    {"Frankfurt_5000ft_night", 50.020, 8.560, 1524, 35, -10, 23.0, 100},    // south-west of the city, looking north-east
    {"Paris_3000ft_night", 48.820, 2.290, 914, 40, -12, 23.0, 90},          // south-west of the old town, looking at it
    {"LA_hills_horizon_night", 34.120, -118.300, 420, 165, 0, 23.0, 60},    // low over Griffith Park, the city's horizon
    {"EDDF_approach_day", 50.082, 8.766, 900, 249, -3, 13.0, 80},       // the same view at 13:00 (lights hidden)
    // Back to LA with every tile let go first: its tiles now come from the lamp cache (the suite's earlier
    // visits read the scenery and wrote it). Load time only.
    {"LA_2000m_night_cached", 33.960, -118.510, 2000, 90, -6, 23.0, 90, true},
};
constexpr int kNumScenes = (int)(sizeof kScenes / sizeof kScenes[0]);
// Each scene is measured with every variant: "new" (all 1.2 efficiency switches on), "before" (all off: the
// 1.1.2 behaviour).
struct Variant { const char* name; Tune t; };
const Variant kVariants[] = {
    {"new", {true, true, false}},
    {"before", {false, false, false}},
};
constexpr int kNumVariants = (int)(sizeof kVariants / sizeof kVariants[0]);
constexpr int kRounds = 4;  // per variant: OFF, ON, OFF, ON
enum { SU_PLACE, SU_ARRIVE, SU_LOAD, SU_ROUND, SU_SHOT };
struct Suite {
    bool running = false, cam = false;
    int scene = 0, phase = SU_PLACE, round = 0, next_after_shot = 0, variant = 0;
    double t0 = 0, t_place = 0, t_arrive = 0, t_meas = 0, t_check = 0, t_stable = 0;
    size_t held_last = 0;
    std::vector<Sample> acc;
    double steps0[kSteps] = {}, steps_on[kSteps] = {};
    int steps_rounds = 0;
    std::vector<float> p50[2], p95[2], worst[2], gpu[2], plug[2];
    size_t held = 0, view = 0, view_vis = 0;
    int64_t prof0[5] = {};
    int profn0[5] = {};
    double obj_us0 = 0;
    size_t obj_n0 = 0;
    double load_s = 0, xp_s = 0;
    bool loaded = true;
    std::string load_txt;
};
Suite g_suite;
std::vector<std::string> g_suite_csv;
double g_scenery_msg_t = 0;  // when X-Plane last said it finished loading scenery (preload starts there)
double g_await_idle_t = 0;   // > 0: log once when everything is loaded after this scenery load
XPLMCommandRef g_cmd_pause = nullptr, g_cmd_unpause = nullptr, g_cmd_shot = nullptr, g_cmd_chase = nullptr;

// Nothing left to read, build, write, load, switch or fade.
bool stream_idle() {
    // In daylight or with lamps OFF nothing is shown on purpose: switches held back then are not "still loading".
    if (g_loads_pending > 0 || !g_load_reqs.empty() || !g_fading.empty() || !g_dissolves.empty() || !g_dying.empty() || !g_late_loads.empty() || !g_reveal.items.empty() ||
        (g_switch_denied > 0 && !g_day_off && g_on))
        return false;
    for (auto& [k, t] : g_tiles)
        if (t.repl || (t.state != T_READY && t.state != T_EMPTY)) return false;
    if (!flush_jobs()) return false;
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto& j : g_jobs)
        if (j.type != J_FREE && j.type != J_DELETE_DIR) return false;
    return true;
}

// Lights in instances inside the camera's view (a sphere test per piece), and of those, within the visibility.
void count_view(size_t& in_view, size_t& in_vis) {
    in_view = in_vis = 0;
    XPLMCameraPosition_t cp;
    XPLMReadCameraPosition(&cp);
    const double hfov = (dr_fov ? XPLMGetDataf(dr_fov) : 60.0) * geo::kDeg / std::max(0.1f, cp.zoom);
    const int W = dr_win_w ? XPLMGetDatai(dr_win_w) : 0, H = dr_win_h ? XPLMGetDatai(dr_win_h) : 0;
    const double th = std::tan(hfov / 2), tv = th * (W > 0 ? (double)H / W : 0.5625);
    const double hd = cp.heading * geo::kDeg, pt = cp.pitch * geo::kDeg;
    const Vec3 f{std::sin(hd) * std::cos(pt), std::sin(pt), -std::cos(hd) * std::cos(pt)};
    const Vec3 r{std::cos(hd), 0, std::sin(hd)};
    const Vec3 u{-std::sin(hd) * std::sin(pt), std::cos(pt), std::cos(hd) * std::sin(pt)};
    const double vis = dr_vis ? XPLMGetDataf(dr_vis) : 1e9;
    for (int ci : g_live) {
        Cell& c = g_cells[ci];
        if (c.cur < 0) continue;
        if (!c.pos_ok) { XPLMWorldToLocal(c.lat, c.lon, c.h, &c.lx, &c.ly, &c.lz); c.pos_ok = true; }
        const Vec3 d{c.lx - cp.x, c.ly - cp.y, c.lz - cp.z};
        const double zc = d.dot(f), m = c.radius * 1.5;
        if (zc < -c.radius || std::fabs(d.dot(r)) > zc * th + m || std::fabs(d.dot(u)) > zc * tv + m) continue;
        in_view += c.held_n;
        if (d.len() - c.radius < vis) in_vis += c.held_n;
    }
}

int suite_cam(XPLMCameraPosition_t* p, int losing, void*) {
    if (losing || !p) { g_suite.cam = false; return 0; }
    const Scene& sc = kScenes[std::min(g_suite.scene, kNumScenes - 1)];
    const double h = sc.hdg * geo::kDeg;  // camera 150 m ahead of the aircraft, so the aircraft is never in view
    const double la = sc.lat + 150.0 * std::cos(h) / 110574.0, lo = sc.lon + 150.0 * std::sin(h) / (111320.0 * std::cos(sc.lat * geo::kDeg));
    double x, y, z;
    XPLMWorldToLocal(la, lo, sc.alt + 5.0, &x, &y, &z);
    p->x = (float)x; p->y = (float)y; p->z = (float)z;
    p->pitch = (float)sc.pitch; p->heading = (float)sc.hdg; p->roll = 0; p->zoom = 1;
    return 1;
}

void apply_tune(const Tune& t) {
    const bool rewrite = t.static_night != g_tune.static_night;
    g_tune = t;
    g_write_night = t.static_night ? (int)g_fx[1] : -1;
    if (rewrite) refresh_light_files();
}

void suite_finish(const char* why) {
    if (g_suite.cam) XPLMDontControlCamera();
    g_suite.cam = false;
    g_suite.running = false;
    apply_tune(Tune{});
    set_on(true);
    std::string path = g_dir + "suite_results.csv";
    if (FILE* f = std::fopen(path.c_str(), "a")) {
        for (auto& r : g_suite_csv) { std::fputs(r.c_str(), f); std::fputc('\n', f); }
        std::fclose(f);
    }
    g_suite_csv.clear();
    g_cache_read_off = false;
    log("stream: SUITE finished (%s); results added to %s. The sim stays paused.", why, path.c_str());
}

void suite_start() {
    g_bench.running = false;
    // The first visits read the scenery (the cache is not read, only written); the last one reads the cache.
    // 1.1.1/1.2 emptied the cache here: that threw away the user's cache, and tiles loaded before the suite
    // stayed in RAM, so the "cached" visit measured nothing.
    g_cache_read_off = true;
    g_cache_hits = g_cache_misses = 0;
    log("stream: SUITE: tiles read from the scenery until the cached scene (the lamp cache is kept)");
    g_suite = Suite{};
    g_suite.running = true;
    apply_tune(kVariants[0].t);
    if (g_cmd_chase) XPLMCommandOnce(g_cmd_chase);  // an outside view first (XPLMCamera.h)
    XPLMControlCamera(xplm_ControlCameraForever, suite_cam, nullptr);
    g_suite.cam = true;
    char when[32];
    std::time_t tt = std::time(nullptr);
    std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", std::localtime(&tt));
    std::string set = settings_to_text(g_set, "suite", true);
    for (auto& ch : set)
        if (ch == '\n') ch = ';';
    log("stream: SUITE started %s, LumenGrid %s, %d scenes x %d variants, hands off. View %.0f deg, %dx%d. Settings: %s", when, kVersion, kNumScenes, kNumVariants,
        dr_fov ? XPLMGetDataf(dr_fov) : 0.0f, dr_win_w ? XPLMGetDatai(dr_win_w) : 0, dr_win_h ? XPLMGetDatai(dr_win_h) : 0, set.c_str());
    char hdr[160];
    std::snprintf(hdr, sizeof hdr, "# %s LumenGrid %s", when, kVersion);
    g_suite_csv.push_back(hdr);
    g_suite_csv.push_back("scene,variant,cpu_off_p50,cpu_on_p50,delta_p50,delta_p95,worst_on,gpu_off,gpu_on,plugin_us_on,lights_held,lights_in_view,lights_in_view_vis,"
                          "visibility_m,ram_private_mb,ram_resident_mb,lamp_data_mb,cells,lights_load_s,xplane_load_s,fully_loaded,load_profile,plugin_steps_us");
}

void suite_variant_done() {
    Suite& u = g_suite;
    const Scene& sc = kScenes[u.scene];
    auto med = [](const std::vector<float>& v) { return v.empty() ? 0.0f : pctl(v, 0.5); };
    double res = 0, prv = 0;
    plat::process_mem_mb(res, prv);
    const size_t src_bytes = g_src_bytes, cells = g_cells.size() - g_free_cells.size();
    std::string steps;
    for (int k = 0; k < kSteps; ++k) {
        char t[48];
        std::snprintf(t, sizeof t, "%s%s=%.0f", k ? " " : "", kStepNames[k], u.steps_on[k]);
        steps += t;
    }
    char row[1200];
    std::snprintf(row, sizeof row, "%s,%s,%.2f,%.2f,%+.2f,%+.2f,%.2f,%.2f,%.2f,%.0f,%zu,%zu,%zu,%.0f,%.0f,%.0f,%.0f,%zu,%.1f,%.1f,%s,%s,%s", sc.name,
                  kVariants[u.variant].name,
                  med(u.p50[0]), med(u.p50[1]), med(u.p50[1]) - med(u.p50[0]), med(u.p95[1]) - med(u.p95[0]), med(u.worst[1]), med(u.gpu[0]), med(u.gpu[1]),
                  med(u.plug[1]), u.held, u.view, u.view_vis, dr_vis ? XPLMGetDataf(dr_vis) : 0.0f, prv, res, src_bytes / 1048576.0, cells, u.load_s,
                  u.xp_s, u.loaded ? "yes" : "no", u.load_txt.c_str(), steps.c_str());
    g_suite_csv.push_back(row);
    log("stream: SUITE,%s", row);
    for (int m = 0; m < 2; ++m) { u.p50[m].clear(); u.p95[m].clear(); u.worst[m].clear(); u.gpu[m].clear(); u.plug[m].clear(); }
    std::fill(std::begin(u.steps_on), std::end(u.steps_on), 0.0);
    u.steps_rounds = 0;
    if (++u.variant < kNumVariants) {  // next variant: its light files, then wait until all is loaded again
        apply_tune(kVariants[u.variant].t);
        log("stream: SUITE %s: variant %s", sc.name, kVariants[u.variant].name);
        u.load_txt = "-";
        const double now = qpc_us();
        u.t_arrive = u.t_stable = u.t_check = now;
        u.xp_s = 0;
        u.phase = SU_LOAD;
        return;
    }
    u.variant = 0;
    apply_tune(kVariants[0].t);
    if (++u.scene >= kNumScenes) { suite_finish("all scenes done"); return; }
    u.phase = SU_PLACE;
}

void suite_shot(int next) {
    if (g_cmd_shot) XPLMCommandOnce(g_cmd_shot);
    log("stream: SUITE screenshot: %s, variant %s, lamps %s", kScenes[g_suite.scene].name, kVariants[g_suite.variant].name, g_on ? "ON" : "OFF");
    g_suite.phase = SU_SHOT;
    g_suite.next_after_shot = next;
    g_suite.t0 = qpc_us();
}

void suite_next_round() {
    Suite& u = g_suite;
    if (++u.round >= kRounds) { suite_variant_done(); return; }
    set_on(u.round % 2 == 1);
    u.phase = SU_ROUND;
    u.t0 = qpc_us();
    u.t_meas = 0;
    u.t_stable = 0;
}

void suite_end_round() {
    Suite& u = g_suite;
    const bool on = u.round % 2 == 1;
    std::vector<float> cpu, pl;
    double gpu = 0;
    for (auto& x : u.acc) { cpu.push_back(x.main_cpu_ms); pl.push_back(x.plugin_us); gpu += x.gpu_ms; }
    u.p50[on].push_back(pctl(cpu, 0.5));
    u.p95[on].push_back(pctl(cpu, 0.95));
    u.worst[on].push_back(cpu.empty() ? 0.0f : *std::max_element(cpu.begin(), cpu.end()));
    u.gpu[on].push_back(u.acc.empty() ? 0.0f : (float)(gpu / u.acc.size()));
    u.plug[on].push_back(pctl(pl, 0.5));
    if (on) {
        const double n = (double)std::max<size_t>(1, u.acc.size());
        for (int k = 0; k < kSteps; ++k) u.steps_on[k] += (g_step_acc[k] - u.steps0[k]) / n;
        ++u.steps_rounds;
        if (u.round == kRounds - 1) {
            for (double& v : u.steps_on) v /= u.steps_rounds;
            u.held = held_lights();
            count_view(u.view, u.view_vis);
        }
    }
    log("stream: SUITE round %d %s %s: %s", u.round / 2 + 1, kScenes[u.scene].name, kVariants[u.variant].name, summarize(on ? "ON" : "OFF", u.acc).c_str());
    u.acc.clear();
    if ((u.round == 0 && u.variant == 0) || u.round == kRounds - 1) suite_shot(u.round);
    else suite_next_round();
}

void suite_frame(const Sample& s, double now) {
    if (!g_suite.running) return;
    Suite& u = g_suite;
    const Scene& sc = kScenes[u.scene];
    if (u.phase != SU_PLACE && dr_paused && !XPLMGetDatai(dr_paused) && g_cmd_pause) XPLMCommandOnce(g_cmd_pause);
    switch (u.phase) {
        case SU_PLACE:
            if (sc.load_only) {  // every tile let go, so this visit loads from the lamp cache, not from RAM
                while (!g_reveal.items.empty()) { g_xp_busy = false; run_reveal(); }
                for (auto& [k, t] : g_tiles) retire_tile(t);
                g_tiles.clear();
                g_hills.clear();
                g_last_tile_update = 0;
                g_cache_read_off = false;
                g_cache_hits = g_cache_misses = 0;
                log("stream: SUITE: all tiles let go; the next visit reads the lamp cache");
            }
            set_on(true);
            u.round = 0;
            u.t_place = now;
            u.phase = SU_ARRIVE;
            log("stream: SUITE scene %d/%d %s: placing the aircraft at %.3f %.3f, %.0f m", u.scene + 1, kNumScenes, sc.name, sc.lat, sc.lon, sc.alt);
            if (g_cmd_unpause) XPLMCommandOnce(g_cmd_unpause);
            XPLMPlaceUserAtLocation(sc.lat, sc.lon, (float)sc.alt, (float)sc.hdg, (float)sc.speed);
            break;
        case SU_ARRIVE: {
            double la, lo, al;
            XPLMLocalToWorld(XPLMGetDatad(dr_px), XPLMGetDatad(dr_py), XPLMGetDatad(dr_pz), &la, &lo, &al);
            if (ground_dist(la, lo, sc.lat, sc.lon) < 3000.0 && std::fabs(al - sc.alt) < 600.0) {
                // Local time at the scene (X-Plane's local time follows the longitude).
                if (dr_zulu_w && dr_local_time) {
                    double off = XPLMGetDataf(dr_local_time) - XPLMGetDataf(dr_zulu_w);
                    XPLMSetDataf(dr_zulu_w, (float)std::fmod(sc.local_h * 3600.0 - off + 3 * 86400.0, 86400.0));
                }
                const double t_scn = g_scenery_msg_t > u.t_place ? g_scenery_msg_t : now;
                u.xp_s = (t_scn - u.t_place) / 1e6;
                u.t_arrive = t_scn;
                for (int k = 0; k < 5; ++k) { u.prof0[k] = g_prof_us[k]; u.profn0[k] = g_prof_n[k]; }
                u.obj_us0 = g_prof_objload_us;
                u.obj_n0 = g_prof_objloads;
                u.phase = SU_LOAD;
                u.t_check = u.t_stable = now;
                u.held_last = held_lights();
            } else if (now - u.t_place > 900e6) {
                log("stream: SUITE %s: the aircraft did not arrive; scene skipped", sc.name);
                if (++u.scene >= kNumScenes) suite_finish("last scene skipped");
                else u.phase = SU_PLACE;
            }
            break;
        }
        case SU_LOAD: {
            if (g_scenery_msg_t > u.t_arrive) {  // X-Plane's scenery load came after the aircraft moved: count from there
                u.xp_s = (g_scenery_msg_t - u.t_place) / 1e6;
                u.t_arrive = u.t_stable = g_scenery_msg_t;
            }
            if (now - u.t_check < 500e3) break;
            u.t_check = now;
            const size_t h = held_lights();
            bool fx_left = false;  // dusk/night values still being handed to instances (after the time jump)
            for (int ci : g_live)
                if (g_cells[ci].ver_all != g_ver_all) { fx_left = true; break; }
            if (h != u.held_last || fx_left || !stream_idle()) { u.held_last = h; u.t_stable = now; }
            const bool done = now - u.t_stable > 2e6 && now - u.t_arrive > 5e6;
            const bool timeout = now - u.t_arrive > (u.variant ? 300e6 : 900e6);
            if (!done && !timeout) break;
            u.loaded = done;
            u.load_s = (u.t_stable - u.t_arrive) / 1e6;
            char t[300];
            std::snprintf(t, sizeof t, "read %.1fs/%d build %.1fs/%d write %.1fs/%d objects %zu avg %.0fms",
                          (g_prof_us[J_READ] - u.prof0[J_READ]) / 1e6, g_prof_n[J_READ] - u.profn0[J_READ], (g_prof_us[J_BUILD] - u.prof0[J_BUILD]) / 1e6,
                          g_prof_n[J_BUILD] - u.profn0[J_BUILD], (g_prof_us[J_WRITE] - u.prof0[J_WRITE]) / 1e6, g_prof_n[J_WRITE] - u.profn0[J_WRITE],
                          g_prof_objloads - u.obj_n0, g_prof_objloads > u.obj_n0 ? (g_prof_objload_us - u.obj_us0) / 1000.0 / (g_prof_objloads - u.obj_n0) : 0.0);
            u.load_txt = t;
            if (u.variant > 0) u.load_txt = "-";  // a variant switch: light files written again, not a scenery load
            log("stream: SUITE %s %s: %s in %.1f s after %s (%.1f s): %s", sc.name, kVariants[u.variant].name, done ? "all lights loaded" : "NOT fully loaded",
                u.load_s, u.variant ? "the switch" : "X-Plane's scenery load", u.xp_s, t);
            if (sc.load_only) {
                char row[600];
                std::snprintf(row, sizeof row, "%s,load only,,,,,,,,,%zu,,,,,,,,%.1f,%.1f,%s,%s (lamp cache: %d tiles from it, %d read),", sc.name, held_lights(), u.load_s,
                              u.xp_s, done ? "yes" : "no", t, g_cache_hits.load(), g_cache_misses.load());
                g_suite_csv.push_back(row);
                log("stream: SUITE,%s", row);
                if (++u.scene >= kNumScenes) suite_finish("all scenes done");
                else u.phase = SU_PLACE;
                break;
            }
            u.round = -1;
            suite_next_round();
            break;
        }
        case SU_ROUND: {
            const bool on = u.round % 2 == 1;
            if (u.t_meas == 0) {  // settle: OFF 3 s; ON until every light is back and steady (at most 15 s)
                bool ready = now - u.t0 > 3e6;
                if (on && ready && now - u.t_check > 500e3) {
                    u.t_check = now;
                    const size_t h = held_lights();
                    if (h != u.held_last || (g_switch_denied > 0 && !g_day_off) || !g_fading.empty()) { u.held_last = h; u.t_stable = now; }
                    ready = (u.t_stable > 0 && now - u.t_stable > 1.5e6) || now - u.t0 > 15e6;
                    if (u.t_stable == 0) u.t_stable = now;
                } else if (on) ready = false;
                if (!ready) break;
                u.t_meas = now;
                u.acc.clear();
                std::copy(std::begin(g_step_acc), std::end(g_step_acc), u.steps0);
                break;
            }
            if (s.frame_ms > 0) u.acc.push_back(s);
            if (now - u.t_meas >= 10e6) suite_end_round();
            break;
        }
        case SU_SHOT:
            if (now - u.t0 < 2e6) break;
            suite_next_round();
            break;
    }
}

// Sends the current effect values to instances (only those holding a flickering lamp when `flicker_only`).
// A change of dusk/night (all instances) or flicker (instances holding a failing lamp) is only recorded here;
// pace_fx() hands it to the instances a few at a time. Telling ~1,000 instances in one frame cost 7-14 ms
// every 2 s (the flicker step), a hitch users noticed in 1.1.0.
size_t g_fx_cursor = 0;
void push_fx(bool flicker_only) {
    ++(flicker_only ? g_ver_flick : g_ver_all);
    g_fx_clean = 0;
}

void tick_fades() {
    if (g_fading.empty()) return;
    const double now = qpc_us(), step_us = kFadeS * 1e6 / kFadeSteps;
    int sets = 0;
    for (size_t i = 0; i < g_fading.size();) {
        Cell& c = g_cells[g_fading[i]];
        if (!c.alive || !c.inst || c.cur < 0 || c.fade_step > kFadeSteps) { g_fading[i] = g_fading.back(); g_fading.pop_back(); continue; }
        int step = std::min(kFadeSteps, (int)((now - c.fade_t0) / step_us) + 1);
        if (step > c.fade_step && sets < kFadeSets && !g_xp_busy) {
            c.fade_step = (uint8_t)step;
            place(c, g_fx[0] * step / kFadeSteps);
            ++sets;
            if (step == kFadeSteps) { c.fade_step = 255; c.ver_all = g_ver_all; c.ver_flick = g_ver_flick; g_fading[i] = g_fading.back(); g_fading.pop_back(); continue; }
        }
        ++i;
    }
}

// Walks the instanced cells only, and only after a value changed (1.2: it scanned 8,192 of all cells every
// frame, ~0.15 ms, whether anything had changed or not).
void pace_fx() {
    const size_t N = g_live.size();
    if (N == 0 || g_fx_clean >= N) return;
    const int max_sets = g_sync_load ? 1 << 30 : 40;  // ~40 instance updates per frame: about 0.2-0.4 ms
    const size_t max_checks = g_sync_load ? N : 2048;
    int sets = 0;
    for (size_t n = 0; n < max_checks && sets < max_sets && g_fx_clean < N && (!g_xp_busy || g_sync_load); ++n) {
        Cell& c = g_cells[g_live[g_fx_cursor++ % N]];
        ++g_fx_clean;
        if (c.cur < 0 || c.fade_step != 255 || c.hidden) continue;  // fading in: tick_fades sets it; hidden: the sweep does
        if (c.ver_all == g_ver_all && (c.ver_flick == g_ver_flick || !c.flick[c.cur])) continue;
        place(c, g_fx[0]);
        c.ver_all = g_ver_all;
        c.ver_flick = g_ver_flick;
        ++sets;
    }
}

// What hangs on where the camera is: lamps near the end of X-Plane's ground light change their strength (glow_shares). Every
// piece that needs it, in the same frame, those fading in or out too. About 1 us each. Nothing is ever moved.
double glow_reach(double near_m) { return 0.002 * std::max(1000.0, near_m); }  // the camera moved by 1/500 of the distance: nothing to see before that
bool glow_due(const FarShown& s, double near_m) {
    if (!follows(s)) return false;
    const Vec3 m = g_cam_ecef - s.lit;
    const double off = glow_reach(near_m);
    return m.dot(m) > off * off || std::fabs(s.lit_mid - g_ground_mid) > 0.002 * g_ground_mid;
}
void tick_follow() {
    if (g_live.empty() || g_sync_load) return;
    static Vec3 last;
    static double last_mid = 0;
    const Vec3 m = g_cam_ecef - last;
    if (m.dot(m) < 1.0 && last_mid == g_ground_mid && !g_follow_more) return;
    g_follow_more = false;
    const bool all = last_mid != g_ground_mid;  // zoomed
    last = g_cam_ecef;
    last_mid = g_ground_mid;
    for (size_t i = 0; i < g_live.size(); ++i) {
        if (!all && g_went < g_glow_from[i]) continue;
        GlowDue& due = g_glow_due[i];
        const Vec3 gone = g_cam_ecef - due.at;
        if (!all && gone.dot(gone) <= due.off * due.off) { g_glow_from[i] = g_went + (due.off - gone.len()) - 0.01; continue; }
        Cell& c = g_cells[g_live[i]];
        due = GlowDue{};
        if (!c.inst || c.hidden) continue;
        if (!is_far(c.cur)) { due.off = 1e12; continue; }  // nothing to follow
        FarShown& s = far_shown(c);
        if (!follows(s)) { due.off = 1e12; continue; }
        catch_up(c);
        if (glow_due(s, c.near_m) && glow_shares(c, s, false)) place(c, c.dusk_sent, false);
        if (s.off > kGlowOff) wake(c);
        due = {s.lit, glow_reach(c.near_m)};
    }
    for (Dissolve& d : g_dissolves)
        for (Ghost& g : d.out) {
            Cell& c = g_cells[g.cell];
            if (c.gen != g.gen) continue;
            catch_up(c);
            if (glow_due(g.far_now, c.near_m) && glow_shares(c, g.far_now, false)) g.place();
            if (follows(g.far_now)) hurry(d, c, g.far_now);
        }
}

// Share of lamps on from the sun's elevation (or X-Plane's own street-light switch, if it is further along,
// e.g. under heavy overcast), in steps of one group. Instances get the new value only when a step changes.
bool g_fade_low = false;  // user option: thin our lights out near the ground so runway lights stand out
constexpr double kFadeTopM = 457.0, kFadeKeep = 0.3;  // full below 1,500 ft AGL fades to 30 % at the ground

void update_dusk() {
    double pitch = XPLMGetDataf(dr_sun);
    double f = std::clamp((kDuskStartDeg - pitch) / (kDuskStartDeg - kDuskFullDeg), 0.0, 1.0);
    if (dr_xp_lights) f = std::max(f, (double)XPLMGetDataf(dr_xp_lights));
    if (g_fade_low && dr_agl) f *= std::clamp(kFadeKeep + (1.0 - kFadeKeep) * XPLMGetDataf(dr_agl) / kFadeTopM, kFadeKeep, 1.0);
    float q = (float)(std::floor(f * spike::kDuskGroups + 1e-6) / spike::kDuskGroups);
    // Daylight: instances taken down (every light hidden anyway); back up 2 degrees before the first lamps come on.
    const bool was = g_day_off;
    if (!g_tune.day_off || q > 0) g_day_off = false;
    else if (pitch > kDuskStartDeg + 2.5) g_day_off = true;
    else if (pitch < kDuskStartDeg + 2.0) g_day_off = false;
    if (g_day_off != was) log("stream: %s (sun at %.1f deg)", g_day_off ? "daylight: lights taken down until dusk" : "dusk is near: lights set up again", pitch);
    if (q == g_dusk) return;
    log("stream: dusk: sun at %.1f deg, %.0f%% of lamps on", pitch, q * 100.0);
    g_dusk = q;
    push_fx(false);
}

// Late night and failing-lamp cycles. Values change in steps, and instances are only told on a change:
// night twice a day (all instances), flicker every 2 s (only instances whose object holds a flickering lamp).
bool g_late_night = true;  // settings: part-night switch-off and dimming
void update_night_and_flicker() {
    double h = XPLMGetDataf(dr_local_time) / 3600.0;
    float night = (g_late_night && h >= kNightStartH && h < kNightEndH) ? 1.0f : 0.0f;
    if (night != g_fx[1]) {
        log("stream: %s (local %.2f h)", night > 0 ? "late night: part-night lamps off, LED lamps dimmed where that is the practice" : "late night over", h);
        g_fx[1] = night;
        push_fx(false);
        if (g_tune.static_night) { g_write_night = (int)night; refresh_light_files(); }
    }
    double t = XPLMGetDataf(dr_run_time) / kFlickerCycleS;
    float v = (float)(std::floor((t - std::floor(t)) * 20.0) / 20.0);
    if (v != g_fx[2]) {
        g_fx[2] = v;
        push_fx(true);
    }
}

// ---- high-altitude dimming and the FPS guard (settings) ----------------------------------------------
std::vector<float> g_guard_ms;  // frame times since the last check
double g_comfort_t = 0, g_guard_fps = 0;
void update_comfort(float frame_ms, double now) {
    if (g_set.fps_target > 0 && frame_ms > 0 && g_guard_ms.size() < 4096) g_guard_ms.push_back(frame_ms);
    if (now - g_comfort_t < 1e6) return;
    const double dt = g_comfort_t > 0 ? (now - g_comfort_t) / 1e6 : 0;
    g_comfort_t = now;
    // High-altitude dimming: 4 levels; a change rewrites the light files in the background (nothing goes dark).
    if (!g_sync_load) {
        const double ground = dr_agl && dr_elev ? XPLMGetDatad(dr_elev) - XPLMGetDataf(dr_agl) : NAN;
        int lv = spike::alt_dim_level(spike::alt_dim_height(g_cam_alt, ground), g_alt_level);
        float f = spike::alt_dim_factor(lv, g_set.alt_dim);
        g_alt_level = lv;
        if (std::fabs(f - g_alt_factor) > 1e-3f) {
            log("stream: high-altitude dimming: camera at %.0f m, ground at %.0f m, brightness x%.2f", g_cam_alt, ground, f);
            g_alt_factor = f;
            g_cd_scale = g_set.bright * f;
            refresh_light_files();
        }
    }
    // FPS guard: the typical frame rate over the last second (median: one hitch does not count).
    static std::vector<float> ms;
    ms.clear();
    ms.swap(g_guard_ms);
    if (g_set.fps_target <= 0) {
        if (g_guard.update(0, 0, 0, 0)) { log("stream: FPS guard off: full distance again"); g_last_tile_update = 0; }
        return;
    }
    if (g_sync_load || g_bench.running || g_suite.running || dt <= 0 || dt > 3 || ms.size() < 5) return;  // loading, benchmark, or a stall
    std::nth_element(ms.begin(), ms.begin() + ms.size() / 2, ms.end());
    g_guard_fps = 1000.0 / std::max(0.1f, ms[ms.size() / 2]);
    if (g_guard.update(g_set.fps_target, g_guard_fps, dt, g_vis_radius / 1000.0)) {
        if (g_guard.limit_km > 0) log("stream: FPS guard: %.0f FPS (target %d): drawing lights to %.0f km", g_guard_fps, g_set.fps_target, g_guard.limit_km);
        else log("stream: FPS guard: %.0f FPS (target %d): no limit any more", g_guard_fps, g_set.fps_target);
        g_last_tile_update = 0;
    }
}

// ---- per frame ----------------------------------------------------------------------------------
}  // namespace
void preload();
namespace {
void settings_tick();
void info_tips_tick();
void update_tick();
// Right after a load the camera can still sit at X-Plane's old spot (lat 0, lon 0) for a few frames, which would throw away everything
// just preloaded. So a camera far from the aircraft counts only once it has been near it since the load, or after 10 s. From then on
// it may go where it likes: until 2.0 one over 50 km away was taken for one in the parked aircraft, and the lights beyond the city
// went out (user's pictures over Paris, 2026-12-26).
bool camera_trusted(double away, double now) {
    static double load_t = -1e18;
    static bool met = false;
    if (load_t != g_pre_t) { load_t = g_pre_t; met = false; }
    if (away < 50000) met = true;
    return away < 50000 || (away < 2000000 && (met || now - load_t > 10e6));
}
float loop_cb(float, float, int, void*) {
    double t_start = qpc_us();
    ++g_frame;
    log_flush();
    xp_frame_start();
    hold_tick(qpc_us(), g_cam_dt);
    double cpu = plat::main_cpu_us();
    Sample s{};
    if (g_last_frame_qpc > 0 && cpu >= 0 && g_last_cpu_us >= 0) {
        s.main_cpu_ms = (float)((cpu - g_last_cpu_us) / 1000.0);
        s.frame_ms = (float)((t_start - g_last_frame_qpc) / 1000.0);
        s.gpu_ms = XPLMGetDataf(dr_gpu) * 1000.0f;
    }
    g_last_cpu_us = cpu;
    g_last_frame_qpc = t_start;

    static bool announced = false;
    if (g_scenery_ready && !announced) {
        announced = true;
        log("stream: %zu scenery packs, %zu library entries. %s", g_packs.size(), g_lib.size(), g_pack_note.c_str());
    }
    if (g_scenery_ready) {
        if (g_preload_pending) preload();
        // X-Plane can load the scenery with the aircraft at the airport and then place it on an approach.
        // If it moved over 3 km within 30 s of the preload, preload once more where it is now.
        if (!g_pre_redone && t_start - g_pre_t < 30e6) {
            double la, lo, al;
            XPLMLocalToWorld(XPLMGetDatad(dr_px), XPLMGetDatad(dr_py), XPLMGetDatad(dr_pz), &la, &lo, &al);
            double dn = (la - g_pre_lat) * 111000.0, de = (lo - g_pre_lon) * 111000.0 * std::cos(la * geo::kDeg);
            if (dn * dn + de * de > 3000.0 * 3000.0) {
                g_pre_redone = true;
                log("stream: aircraft moved %.0f km after the preload; preloading again", std::sqrt(dn * dn + de * de) / 1000);
                preload();
            }
        }
        double vx = XPLMGetDataf(dr_vx), vy = XPLMGetDataf(dr_vy), vz = XPLMGetDataf(dr_vz);
        double px = XPLMGetDatad(dr_px), py = XPLMGetDatad(dr_py), pz = XPLMGetDatad(dr_pz);
        if (!camera_trusted(std::sqrt((vx - px) * (vx - px) + (vy - py) * (vy - py) + (vz - pz) * (vz - pz)), t_start)) { vx = px; vy = py; vz = pz; }
        g_cx = vx; g_cy = vy; g_cz = vz;
        XPLMLocalToWorld(vx, vy, vz, &g_cam_lat, &g_cam_lon, &g_cam_alt);
        g_cam_ecef = geo::to_ecef(g_cam_lat, g_cam_lon, g_cam_alt);
        g_ground_mid = spike::ground_light_mid(dr_fov ? XPLMGetDataf(dr_fov) : 72.5);
        g_last_lat = g_cam_lat; g_last_lon = g_cam_lon; g_have_last = true;
        // Read ahead: where the aircraft will be in 90 s (at most 40 km), when it is moving faster than 40 m/s.
        g_ahead_ok = false;
        if (dr_avx && dr_avy && dr_avz) {
            double ax = XPLMGetDataf(dr_avx), ay = XPLMGetDataf(dr_avy), az = XPLMGetDataf(dr_avz);
            double sp = std::sqrt(ax * ax + az * az);
            if (sp > 40.0 && sp < 2000.0) {
                double k = std::min(kAheadS, kAheadMaxM / sp), alt;
                XPLMLocalToWorld(px + ax * k, py + ay * k, pz + az * k, &g_ahead_lat, &g_ahead_lon, &alt);
                g_ahead_ok = std::isfinite(g_ahead_lat) && std::isfinite(g_ahead_lon);
            }
        }
        check_origin();
        double cla, clo, cal;
        XPLMLocalToWorld(px, py, pz, &cla, &clo, &cal);
        tick_been(t_start, geo::to_ecef(cla, clo, cal), cal);
        tick_reach();
        g_craft_x = px; g_craft_y = py; g_craft_z = pz;
        if (g_middle_own) {
            double mla, mlo, mal;
            geo::from_ecef(g_middle, mla, mlo, mal);
            XPLMWorldToLocal(mla, mlo, mal, &g_craft_x, &g_craft_y, &g_craft_z);
        }
        tick_camera(t_start, geo::to_ecef(cla, clo, cal));
        tick_ring(t_start, geo::to_ecef(cla, clo, cal));
        tick_sky(t_start);
        tick_cut(t_start);
        double a = qpc_us();
        if (t_start - g_last_tile_update > 1e6) {
            g_last_tile_update = t_start;
            update_tiles();
        }
        double b = qpc_us(); step_time(S_TILES, b - a);
        process_done();
        a = qpc_us(); step_time(S_DONE, a - b);
        update_dusk();
        update_night_and_flicker();
        pace_fx();
        tick_fades();
        tick_dissolves();
        tick_follow();
        b = qpc_us(); step_time(S_FX, b - a);
        a = b;
        probe_tiles();
        check_ground();
        b = qpc_us(); step_time(S_PROBE, b - a);
        select_lamps();
        a = qpc_us();
        reap_cells();
        flush_jobs();
        b = qpc_us(); step_time(S_REAP, b - a);
        update_comfort(s.frame_ms, t_start);
        step_time(S_COMFORT, qpc_us() - b);
    }
    double tu = qpc_us();
    settings_tick();
    info_tips_tick();
    update_tick();
    step_time(S_UI, qpc_us() - tu);
    // Load time after a flight start or a move: once, when everything is in.
    static double idle_check = 0;
    if (g_await_idle_t > 0 && t_start - idle_check > 1e6) {
        idle_check = t_start;
        if (g_scenery_ready && stream_idle()) {
            double res = 0, prv = 0;
            plat::process_mem_mb(res, prv);
            log("stream: all lights loaded %.1f s after X-Plane finished loading the scenery (%zu lights held, X-Plane process %.0f MB, "
                "lamp cache: %d tiles from it, %d read, %d saved)",
                (qpc_us() - g_await_idle_t) / 1e6, held_lights(), prv, g_cache_hits.load(), g_cache_misses.load(), g_cache_saves.load());
            g_await_idle_t = 0;
        }
    }

    s.plugin_us = (float)(qpc_us() - t_start);
    suite_frame(s, t_start);  // after plugin_us is known (1.2 suite: that column read 0)
    if (g_bench.running) bench_frame(s, t_start);
    if (s.frame_ms > 0) g_win.push_back(s);
    // What the log says every 10 s. The pieces are counted a few in each frame: all at once took 3 ms, a hitch for nothing but the log.
    static double last_log = qpc_us();
    static struct Tally { bool on = false; size_t at = 0, lv[kNumLevels] = {}, il[kNumLevels] = {}, far_n = 0, lean_n = 0, asked = 0, behind = 0; } tally;
    if (!tally.on && qpc_us() - last_log > 10e6 && !g_win.empty()) {
        last_log = qpc_us();
        tally = {};
        tally.on = true;
    }
    if (tally.on)
        for (size_t n = 0; n < 256 && tally.at < g_cells.size(); ++n, ++tally.at) {
            Cell& c = g_cells[(int)tally.at];
            if (!c.alive) continue;
            tally.behind += !c.dying && c.hill == kBehind && stamp_of(c) > g_walk_t - 1e6;
            if (c.live_pos < 0) continue;
            tally.lv[c.level] += c.held_n;
            ++tally.il[c.level];
            if (!is_far(c.cur)) continue;
            catch_up(c);
            ++tally.far_n;
            if (c.cur == kLeanBand) ++tally.lean_n;
            else tally.asked += lean_wanted(c);
        }
    if (tally.on && tally.at >= g_cells.size()) {
        tally.on = false;
        const size_t (&lv)[kNumLevels] = tally.lv, (&il)[kNumLevels] = tally.il, held = held_lights();
        int ready = 0, empty = 0, busy = 0;
        for (auto& [k, t] : g_tiles) (t.state == T_READY ? ready : t.state == T_EMPTY ? empty : busy)++;
        static size_t queued = 0;
        if (std::unique_lock<std::mutex> lk(g_mx, std::try_to_lock); lk) queued = g_jobs.size();
        const size_t src_bytes = g_src_bytes;
        std::string bydepth;
        for (int d = 0; d < kNumLevels; ++d)
            if (il[d]) { char t[48]; std::snprintf(t, sizeof t, " %d:%zu/%zu", d, lv[d], il[d]); bydepth += t; }
        log("stream: %s | radius %.0f km at %.0f m | tiles %d ready, %d no lamps, %d building | lamp data in RAM %.0f MB | %zu lights held "
            "(depth:lights/instances%s) | jobs queued %zu, files written %zu, loads %zu, unloads %zu, swaps %zu | ground light ends at %.1f km (view %.0f deg), "
            "%zu lamps held in both strengths",
            summarize(g_on ? "ON" : "OFF", g_win).c_str(), g_radius / 1000, g_cam_alt, ready, empty, busy, src_bytes / 1048576.0, held, bydepth.c_str(), queued,
            g_writes_done, g_loads_done, g_unloads, g_swaps, g_ground_mid / 1000, dr_fov ? XPLMGetDataf(dr_fov) : 0.0f, g_both);
        const Been& been = g_been.back();
        const Vec3 to_mid = been.n ? been.at[0] - been.at[been.n - 1] : Vec3{0, 0, 0};
        log("stream: far files: %s %.1f km; written again so far: %zu lamps missing, %zu strength, %zu too many lamps, %zu glow, %zu out of X-Plane's reach; %zu hand-overs; pieces with nothing to show %.1f a frame",
            been.round ? been.outside ? "outside view, round about" : "in flight, round about" : been.n ? "free camera, places over" : "camera only", std::sqrt(to_mid.dot(to_mid)) / 1000, g_why[0], g_why[1],
            g_why[2], g_why[3], g_why[5], g_why[4], (double)g_holes / std::max<size_t>(1, g_win.size()));
        log("stream: lean files: %zu of %zu far pieces show one, %zu more on screen wait for theirs; camera moves by itself at %.0f m/s, a spot is %.2f mrad", tally.lean_n, tally.far_n, tally.asked, g_stir, g_spot * 1000);
        log("stream: %zu pieces are behind hills and not shown; looked for %d times, %.0f ms each on a worker", tally.behind, g_prof_n[J_SKY].load(), g_prof_us[J_SKY] / 1000.0 / std::max(1, g_prof_n[J_SKY].load()));
        g_holes = 0;
        double n = (double)g_win.size();
        std::string steps;
        for (int k = 0; k < kSteps; ++k) {
            char t[64];
            std::snprintf(t, sizeof t, "%s%s %.0f/%.0f", k ? ", " : "", kStepNames[k], g_step_sum[k] / n, g_step_max[k]);
            steps += t;
        }
        std::string calls;
        for (int k = 0; k < 4; ++k) {
            char t[96];
            std::snprintf(t, sizeof t, "%s%s %u/%.0f/%.0f", k ? ", " : "", kXpNames[k], g_xps[k].n, g_xps[k].n ? g_xps[k].us / g_xps[k].n : 0.0, g_xps[k].max);
            calls += t;
            if (g_xps[k].slow) { std::snprintf(t, sizeof t, " (%u over 2 ms)", g_xps[k].slow); calls += t; }
            g_xps[k] = XpStat{};
        }
        log("stream: plugin time per frame avg/max us: %s | origin resets %zu, cells %zu", steps.c_str(), g_origin_resets, g_cells.size() - g_free_cells.size());
        log("stream: X-Plane object calls n/avg/max us: %s", calls.c_str());
        log("stream: since the start: X-Plane loaded scenery for %.0f s, changes held back for %.0f s of it; %u calls froze it, %u of them while it loaded", g_hold.loading_s, g_hold.on_s, g_hold.stalls, g_hold.stalls_loading);
        for (int k = 0; k < kSteps; ++k) g_step_sum[k] = g_step_max[k] = 0;
        g_origin_resets = 0;
        g_win.clear();
    }
    return -1.0f;
}

// ---- settings: sliders, presets, import / export ------------------------------------------------
// Everything the user can tune. Lights are placed and written by background workers, so changes to what
// is placed (amounts, roads between towns) or to the brightness reload the lamps; distance and the ground
// fade act at once.
bool g_update_check = true;  // look on GitHub for a newer version at start (Settings window; not part of presets)
std::string g_skip_ver;      // "Skip this version" in the update notice

enum { M_ON = 1, M_OFF, M_BENCH, M_ABOUT, M_SETTINGS, M_UPDATE, M_RELOAD, M_REPORT, M_SUITE };
XPLMCommandRef g_cmd_toggle = nullptr, g_cmd_fade = nullptr, g_cmd_settings = nullptr, g_cmd_reload = nullptr;
XPLMCommandRef g_cmd_bright_up = nullptr, g_cmd_bright_down = nullptr, g_cmd_next_preset = nullptr, g_cmd_prev_preset = nullptr, g_cmd_report = nullptr;
XPLMCommandRef g_cmd_bench = nullptr, g_cmd_suite = nullptr;  // testing tools: commands only


std::string prefs_path() { return g_dir + "LumenGrid_prefs.txt"; }
std::string presets_dir() { return g_dir + "presets" + plat::kSep; }
bool read_file(const std::string& path, std::string& out) {
    FILE* f = plat::open_file(path, "rb");
    if (!f) return false;
    char buf[4096];
    size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    out.assign(buf, n);
    return true;
}
// Written to a temporary file first, then moved over the old one: a crash or full disk mid-write never leaves
// a half-written settings file.
bool write_file(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";
    FILE* f = plat::open_file(tmp, "wb");
    if (!f) { log("stream: cannot write %s", path.c_str()); return false; }
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = (std::fclose(f) == 0) && ok;
    if (ok) ok = plat::replace_file_u8(tmp, path);
    if (!ok) { plat::delete_file_u8(tmp); log("stream: cannot write %s", path.c_str()); }
    return ok;
}
void save_prefs() {
    write_file(prefs_path(), settings_to_text(g_set, "current", true) + "update_check " + (g_update_check ? "1" : "0") + "\nskip_version " +
                                 (g_skip_ver.empty() ? "-" : g_skip_ver) + "\n");
}
void load_prefs() {
    std::string t;
    if (read_file(prefs_path(), t) || read_file(prefs_path() + ".tmp", t)) {
        if (!settings_from_text(t, g_set)) log("stream: %s has no settings in it; using the defaults", prefs_path().c_str());
        else log("stream: settings from %s: brightness %.2f, distance %s, traffic %.2f, houses %.2f, extras %.2f", prefs_path().c_str(), g_set.bright,
                 g_set.range_km ? (std::to_string(g_set.range_km) + " km").c_str() : "horizon", g_set.opt.traffic, g_set.opt.houses, g_set.opt.extras);
        size_t p = t.find("update_check ");
        if (p != std::string::npos) g_update_check = t.compare(p + 13, 1, "0") != 0;
        p = t.find("skip_version ");
        if (p != std::string::npos) {
            size_t e = t.find_first_of("\r\n", p + 13);
            g_skip_ver = t.substr(p + 13, e == std::string::npos ? std::string::npos : e - p - 13);
            if (g_skip_ver == "-") g_skip_ver.clear();
        }
    }
    g_fade_low = g_set.fade;
    g_opt = g_set.opt;
    g_cd_scale = g_set.bright;
    g_color = g_set.color;
    g_far_power = 0.25f + g_set.merge_boost;
    g_late_night = g_set.late_night;
    g_range_km = g_set.range_km;
    set_quality(g_set.quality);
    log("stream: settings: quality %s, lamp colour %+.0f%%, high-altitude dimming %.0f%%, late-night switch-off %s, FPS guard %s, off near airports: %s",
        spike::quality_name(g_set.quality), g_set.color * 100, g_set.alt_dim * 100, g_set.late_night ? "on" : "off",
        g_set.fps_target ? (std::to_string(g_set.fps_target) + " FPS").c_str() : "off", g_set.off_near.empty() ? "none" : g_set.off_near.c_str());
}

void sync_settings_ui();
void apply_settings(const Settings& s) {
    const bool placed = !(s.opt == g_opt) || s.off_near != g_set.off_near;  // what is placed: read the roads again
    const bool rewrite = std::fabs(s.bright - g_set.bright) > 1e-3f || std::fabs(s.color - g_set.color) > 1e-3f ||
                         std::fabs(s.alt_dim - g_set.alt_dim) > 1e-3f || s.quality != g_set.quality ||
                         std::fabs(s.merge_boost - g_set.merge_boost) > 1e-3f;  // only how lights look: rewrite in place
    g_set = s;
    g_fade_low = s.fade;
    g_range_km = s.range_km;
    g_late_night = s.late_night;
    g_last_tile_update = 0;  // new distance takes effect on the next frame
    g_alt_factor = spike::alt_dim_factor(g_alt_level, s.alt_dim);
    g_cd_scale = s.bright * g_alt_factor;
    g_color = s.color;
    g_far_power = 0.25f + s.merge_boost;
    set_quality(s.quality);
    if (placed) {
        g_opt = s.opt;
        resolve_zones();
        reload_all_tiles();
    } else if (rewrite) refresh_light_files();  // nothing goes dark: each band swaps when its new file is loaded
    save_prefs();
    log("stream: settings: brightness %.0f%%, distance %s%d km, traffic %.0f%%, houses %.0f%%, car parks %.0f%%, motorways %d, roads %d, fade %d, "
        "colour %+.0f%%, altitude dimming %.0f%%, late night %d, FPS guard %d, off near \"%s\", quality %s",
        s.bright * 100, s.range_km ? "" : "horizon ", s.range_km, s.opt.traffic * 100, s.opt.houses * 100, s.opt.extras * 100, s.opt.motorway,
        s.opt.country, s.fade ? 1 : 0, s.color * 100, s.alt_dim * 100, s.late_night ? 1 : 0, s.fps_target, s.off_near.c_str(), spike::quality_name(s.quality));
}
void set_fade(bool on) {
    Settings s = g_set;
    s.fade = on;
    apply_settings(s);
    sync_settings_ui();
}

// Presets: a few built in, plus every .txt in LumenGrid\presets (shared presets are dropped in there).
struct Preset { std::string name; Settings s; bool user = false; };
std::vector<Preset> g_presets;
int g_preset_i = 0;
int g_presets_gen = 0;  // counts scans, so the window knows when to list them again
void scan_presets() {
    std::string keep = g_presets.empty() ? "" : g_presets[g_preset_i].name;
    g_presets.clear();
    ++g_presets_gen;
    Settings d;
    g_presets.push_back({"Default (auto by region)", d});
    { Settings s = d; s.bright = 0.5f; g_presets.push_back({"Sharp small dots", s}); }
    { Settings s = d; s.opt.motorway = 0; s.opt.country = 0; g_presets.push_back({"Dark between towns everywhere", s}); }
    { Settings s = d; s.range_km = 100; s.opt.traffic = 0.5f; s.opt.houses = 0.5f; s.opt.extras = 0.5f; s.quality = 1; g_presets.push_back({"Performance", s}); }
    { Settings s = d; s.range_km = 50; s.opt.traffic = 0; s.opt.houses = 0; s.opt.extras = 0; s.quality = 0; g_presets.push_back({"Low-end PC", s}); }
    { Settings s = d; s.bright = 1.5f; s.opt.traffic = 1.5f; s.opt.houses = 1.5f; s.opt.extras = 1.5f; g_presets.push_back({"Bright busy city", s}); }
    // VR: headsets show lights larger and brighter, and need the frame rate most.
    { Settings s = d; s.bright = 0.6f; s.range_km = 120; s.opt.traffic = 0.5f; s.opt.houses = 0.5f; s.opt.extras = 0.6f; s.alt_dim = 0.3f; s.quality = 2;
      g_presets.push_back({"VR (softer, lighter on the PC)", s}); }
    { Settings s = d; s.color = -1.0f; g_presets.push_back({"Classic orange sodium everywhere", s}); }
    { Settings s = d; s.color = 1.0f; g_presets.push_back({"Modern white LED everywhere", s}); }
    plat::make_dir(presets_dir());
    std::vector<Preset> user;
    for (const auto& e : plat::list_dir_u8(presets_dir())) {
        std::string fn = e.name, t;
        if (e.is_dir || fn.size() < 5 || fn.compare(fn.size() - 4, 4, ".txt") != 0) continue;
        Preset p{fn.substr(0, fn.size() - 4), Settings{}, true};
        if (read_file(presets_dir() + fn, t) && settings_from_text(t, p.s)) user.push_back(p);
    }
    std::sort(user.begin(), user.end(), [](const Preset& a, const Preset& b) { return a.name < b.name; });
    for (auto& p : user) g_presets.push_back(p);
    g_preset_i = 0;
    for (size_t i = 0; i < g_presets.size(); ++i)
        if (g_presets[i].name == keep) g_preset_i = (int)i;
}

bool clipboard_set(const std::string& text) { return plat::clipboard_set(text); }
bool clipboard_get(std::string& out) { return plat::clipboard_get(out); }

// The window: X-Plane's standard widgets. Sliders work in whole steps (percent / km).
XPWidgetID g_swin = nullptr, g_status = nullptr, g_preset_name = nullptr, g_save_name = nullptr;
XPWidgetID g_sl_bright, g_sl_range, g_sl_traffic, g_sl_houses, g_sl_extras, g_v_bright, g_v_range, g_v_traffic, g_v_houses, g_v_extras;
XPWidgetID g_cb_update = nullptr;
XPWidgetID g_sl_quality = nullptr, g_v_quality = nullptr, g_sl_boost = nullptr, g_v_boost = nullptr;
XPWidgetID g_sl_color, g_v_color, g_sl_fps, g_v_fps, g_sl_altdim, g_v_altdim, g_cb_night, g_tf_off, g_bt_off, g_bt_report, g_progress, g_progress2;
XPWidgetID g_rb_mw[3], g_rb_cr[3], g_cb_fade, g_bt_apply, g_bt_prev, g_bt_next, g_bt_load, g_bt_save, g_bt_copy, g_bt_paste, g_bt_folder, g_bt_rescan;
Settings g_ui;  // what the window shows; applied on its own ~1 s after the last change (distance and fade at once)
double g_ui_changed_at = 0;
bool g_ui_synced = false;  // g_ui holds the real settings (a settings window was opened); before that it must never be applied
constexpr int kRangeHorizon = kRangeMaxKm;  // slider end: "to the horizon"

void set_status(const char* msg) { if (g_status) XPSetWidgetDescriptor(g_status, msg); }
bool ui_pending() {
    return !(g_ui.opt == g_set.opt) || std::fabs(g_ui.bright - g_set.bright) > 1e-3f || std::fabs(g_ui.color - g_set.color) > 1e-3f ||
           std::fabs(g_ui.alt_dim - g_set.alt_dim) > 1e-3f || g_ui.quality != g_set.quality || std::fabs(g_ui.merge_boost - g_set.merge_boost) > 1e-3f;
}
// The settings as the window shows them: the slider values that wait to be applied, the rest as applied.
Settings ui_settings() {
    Settings s = g_set;
    s.opt = g_ui.opt;
    s.bright = g_ui.bright;
    s.color = g_ui.color;
    s.alt_dim = g_ui.alt_dim;
    s.quality = g_ui.quality;
    s.merge_boost = g_ui.merge_boost;
    return s;
}
void make_bug_report();
// These two act at once, while the slider moves.
void set_fps_now(int fps) {
    g_ui.fps_target = g_set.fps_target = fps;
    save_prefs();
}
void set_range_now(int km) {  // only changes how far out lamps are shown
    g_ui.range_km = g_set.range_km = km;
    g_range_km = km;
    g_last_tile_update = 0;
    save_prefs();
}
void ui_values() {
    if (!g_swin) return;
    char b[64];
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.bright * 100); XPSetWidgetDescriptor(g_v_bright, b);
    XPSetWidgetDescriptor(g_v_quality, spike::quality_name(g_ui.quality));
    if (g_ui.merge_boost > 0.005f) std::snprintf(b, sizeof b, "%.2f", g_ui.merge_boost); else std::snprintf(b, sizeof b, "off");
    XPSetWidgetDescriptor(g_v_boost, b);
    if (g_ui.range_km) std::snprintf(b, sizeof b, "%d km", g_ui.range_km); else std::snprintf(b, sizeof b, "horizon");
    XPSetWidgetDescriptor(g_v_range, b);
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.opt.traffic * 100); XPSetWidgetDescriptor(g_v_traffic, b);
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.opt.houses * 100); XPSetWidgetDescriptor(g_v_houses, b);
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.opt.extras * 100); XPSetWidgetDescriptor(g_v_extras, b);
    if (std::fabs(g_ui.color) < 0.025f) std::snprintf(b, sizeof b, "real mix");
    else std::snprintf(b, sizeof b, "%s %.0f%%", g_ui.color < 0 ? "orange" : "white", std::fabs(g_ui.color) * 100);
    XPSetWidgetDescriptor(g_v_color, b);
    if (g_set.fps_target) std::snprintf(b, sizeof b, "%d FPS", g_set.fps_target); else std::snprintf(b, sizeof b, "off");
    XPSetWidgetDescriptor(g_v_fps, b);
    if (g_ui.alt_dim > 0.005f) std::snprintf(b, sizeof b, "-%.0f %%", g_ui.alt_dim * 100); else std::snprintf(b, sizeof b, "off");
    XPSetWidgetDescriptor(g_v_altdim, b);
    if (!g_presets.empty()) {
        std::string n = g_presets[g_preset_i].name + (g_presets[g_preset_i].user ? "  (yours)" : "");
        XPSetWidgetDescriptor(g_preset_name, n.c_str());
    }
    XPSetWidgetDescriptor(g_bt_apply, ui_pending() ? "Applying in a moment..." : "All changes applied.");
}
void sync_settings_ui() {
    g_ui = g_set;
    g_ui_synced = true;
    if (!g_swin) return;
    XPSetWidgetProperty(g_sl_bright, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.bright * 100));
    XPSetWidgetProperty(g_sl_quality, xpProperty_ScrollBarSliderPosition, g_ui.quality);
    XPSetWidgetProperty(g_sl_boost, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.merge_boost * 100));
    XPSetWidgetProperty(g_sl_range, xpProperty_ScrollBarSliderPosition, g_ui.range_km ? g_ui.range_km : kRangeHorizon);
    XPSetWidgetProperty(g_sl_traffic, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.opt.traffic * 100));
    XPSetWidgetProperty(g_sl_houses, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.opt.houses * 100));
    XPSetWidgetProperty(g_sl_extras, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.opt.extras * 100));
    XPSetWidgetProperty(g_sl_color, xpProperty_ScrollBarSliderPosition, 100 + std::lround(g_ui.color * 100));
    XPSetWidgetProperty(g_sl_fps, xpProperty_ScrollBarSliderPosition, g_ui.fps_target ? g_ui.fps_target : 10);
    XPSetWidgetProperty(g_sl_altdim, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.alt_dim * 100));
    XPSetWidgetProperty(g_cb_night, xpProperty_ButtonState, g_ui.late_night);
    XPSetWidgetDescriptor(g_tf_off, g_ui.off_near.c_str());
    for (int k = 0; k < 3; ++k) {
        XPSetWidgetProperty(g_rb_mw[k], xpProperty_ButtonState, g_ui.opt.motorway == k - 1);
        XPSetWidgetProperty(g_rb_cr[k], xpProperty_ButtonState, g_ui.opt.country == k - 1);
    }
    XPSetWidgetProperty(g_cb_fade, xpProperty_ButtonState, g_ui.fade);
    XPSetWidgetProperty(g_cb_update, xpProperty_ButtonState, g_update_check);
    ui_values();
}

int settings_cb(XPWidgetMessage msg, XPWidgetID, intptr_t p1, intptr_t p2) {
    if (msg == xpMessage_CloseButtonPushed) { XPHideWidget(g_swin); return 1; }
    if (msg == xpMsg_ScrollBarSliderPositionChanged) {
        XPWidgetID w = (XPWidgetID)p1;
        int v = (int)XPGetWidgetProperty(w, xpProperty_ScrollBarSliderPosition, nullptr);
        g_ui_changed_at = qpc_us();
        if (w == g_sl_bright) g_ui.bright = v / 100.0f;
        else if (w == g_sl_quality) g_ui.quality = std::clamp((int)v, 0, 3);
        else if (w == g_sl_boost) g_ui.merge_boost = std::clamp(v, 0, 60) / 100.0f;
        else if (w == g_sl_traffic) g_ui.opt.traffic = v / 100.0f;
        else if (w == g_sl_houses) g_ui.opt.houses = v / 100.0f;
        else if (w == g_sl_extras) g_ui.opt.extras = v / 100.0f;
        else if (w == g_sl_color) g_ui.color = std::abs(v - 100) < 3 ? 0.0f : (v - 100) / 100.0f;  // snaps to "real mix" in the middle
        else if (w == g_sl_altdim) g_ui.alt_dim = v / 100.0f;
        else if (w == g_sl_fps) {  // acts at once, like the distance
            set_fps_now(v < 15 ? 0 : v);
        }
        else if (w == g_sl_range) {  // acts at once: only changes how far out lamps are shown
            set_range_now(v >= kRangeHorizon ? 0 : v);
        }
        ui_values();
        return 1;
    }
    if (msg == xpMsg_ButtonStateChanged) {
        XPWidgetID w = (XPWidgetID)p1;
        for (int k = 0; k < 3; ++k) {
            if (w == g_rb_mw[k]) g_ui.opt.motorway = (int8_t)(k - 1);
            if (w == g_rb_cr[k]) g_ui.opt.country = (int8_t)(k - 1);
        }
        g_ui_changed_at = qpc_us();
        for (int k = 0; k < 3; ++k) {  // radio groups
            XPSetWidgetProperty(g_rb_mw[k], xpProperty_ButtonState, g_ui.opt.motorway == k - 1);
            XPSetWidgetProperty(g_rb_cr[k], xpProperty_ButtonState, g_ui.opt.country == k - 1);
        }
        if (w == g_cb_update) { g_update_check = p2 != 0; save_prefs(); return 1; }
        if (w == g_cb_fade) { g_ui.fade = p2 != 0; Settings s = g_set; s.fade = g_ui.fade; apply_settings(s); }
        if (w == g_cb_night) { g_ui.late_night = p2 != 0; Settings s = g_set; s.late_night = g_ui.late_night; apply_settings(s); }
        ui_values();
        return 1;
    }
    if (msg != xpMsg_PushButtonPressed) return 0;
    XPWidgetID w = (XPWidgetID)p1;
    if (w == g_bt_prev || w == g_bt_next) {
        int n = (int)g_presets.size();
        g_preset_i = ((g_preset_i + (w == g_bt_next ? 1 : -1)) % n + n) % n;
    } else if (w == g_bt_load) {
        apply_settings(spike::keep_machine(g_presets[g_preset_i].s, g_set));
        sync_settings_ui();
        std::string m = "Preset loaded: " + g_presets[g_preset_i].name;
        set_status(m.c_str());
    } else if (w == g_bt_save) {
        char raw[64] = {};
        XPGetWidgetDescriptor(g_save_name, raw, sizeof raw - 1);
        std::string name;
        for (const char* c = raw; *c; ++c)
            if (std::isalnum((unsigned char)*c) || *c == ' ' || *c == '-' || *c == '_') name += *c;
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (name.empty()) { set_status("Type a name for the preset first."); return 1; }
        Settings s = ui_settings();
        plat::make_dir(presets_dir());
        if (write_file(presets_dir() + name + ".txt", settings_to_text(s, name))) {
            scan_presets();
            for (size_t i = 0; i < g_presets.size(); ++i)
                if (g_presets[i].user && g_presets[i].name == name) g_preset_i = (int)i;
            std::string m = std::string("Saved as LumenGrid") + plat::kSep + "presets" + plat::kSep + name + ".txt (share that file).";
            set_status(m.c_str());
        } else set_status("Could not save the preset.");
    } else if (w == g_bt_copy) {
        Settings s = ui_settings();
        set_status(clipboard_set(settings_to_text(s, "shared")) ? "Settings copied. Paste them in a message to share." : "Could not use the clipboard.");
    } else if (w == g_bt_paste) {
        std::string t;
        Settings s = g_set;
        if (clipboard_get(t) && settings_from_text(t, s)) { apply_settings(spike::keep_machine(s, g_set)); sync_settings_ui(); set_status("Settings pasted and applied."); }
        else set_status("The clipboard holds no LumenGrid settings.");
    } else if (w == g_bt_folder) {
        plat::make_dir(presets_dir());
        plat::open_external(presets_dir());
        set_status("Drop shared preset files in this folder, then press Rescan.");
    } else if (w == g_bt_off) {
        char raw[400] = {};
        XPGetWidgetDescriptor(g_tf_off, raw, sizeof raw - 1);
        Settings s = ui_settings();
        s.off_near = spike::off_near_text(spike::parse_off_near(raw));
        apply_settings(s);
        g_ui.off_near = s.off_near;
        XPSetWidgetDescriptor(g_tf_off, s.off_near.c_str());
        std::string m = s.off_near.empty() ? "LumenGrid lights everywhere again (reloading)." : "Off near " + s.off_near + " (reloading, see Log.txt for codes not found).";
        set_status(m.c_str());
    } else if (w == g_bt_report) {
        make_bug_report();
    } else if (w == g_bt_rescan) {
        scan_presets();
        char b[64];
        std::snprintf(b, sizeof b, "%zu presets found.", g_presets.size());
        set_status(b);
    }
    ui_values();
    return 1;
}

// Called every frame: applies the window's changes once the sliders have been still for a moment, so a drag
// does not reload the lamps at every step.
// Brightness from the bindable commands: applied once the presses stop, so five quick presses rewrite once.
float g_bright_pending = -1.0f;
double g_bright_at = 0;
// Loading progress and what the FPS guard and altitude dimming are doing, for the window.
void update_progress() {
    if (!g_progress) return;
    char b[200], c[200];
    int ready = 0, empty = 0, busy = 0, redo = 0;
    for (auto& [k, t] : g_tiles) {
        (t.state == T_READY ? ready : t.state == T_EMPTY ? empty : busy)++;
        if (t.repl) ++redo;
    }
    const int total = ready + empty + busy;
    const size_t held = held_lights();
    char lb[32];
    if (held >= 1000000) std::snprintf(lb, sizeof lb, "%.1f million", held / 1e6);
    else if (held >= 1000) std::snprintf(lb, sizeof lb, "%zu,%03zu", held / 1000, held % 1000);
    else std::snprintf(lb, sizeof lb, "%zu", held);
    const std::string lights = lb;
    if (!g_on) std::snprintf(b, sizeof b, "Lamps are OFF (Plugins > LumenGrid > Lamps: ON).");
    else if (!g_scenery_ready) std::snprintf(b, sizeof b, "Reading the scenery library and airports (first start: a minute)...");
    else if (redo && !busy) std::snprintf(b, sizeof b, "Updating: %d of %d areas still being redone (old lights stay until then). %s lights shown.", redo, total, lights.c_str());
    else if (busy) std::snprintf(b, sizeof b, "Loading: %d of %d areas ready, %d still loading, nearest first. %s lights shown.", ready + empty, total, busy, lights.c_str());
    else std::snprintf(b, sizeof b, "All %d areas loaded. %s lights shown.", total, lights.c_str());
    int n = std::snprintf(c, sizeof c, "Drawing lights to %.0f km, loading to %.0f km.", g_vis_radius / 1000, g_radius / 1000);
    if (g_guard.limit_km > 0 && n > 0) n += std::snprintf(c + n, sizeof c - n, " FPS guard: shortened (%.0f FPS).", g_guard_fps);
    if (g_alt_factor < 0.999f && n > 0 && n < (int)sizeof c) std::snprintf(c + n, sizeof c - n, " Dimmed %.0f%% at this altitude.", (1 - g_alt_factor) * 100);
    XPSetWidgetDescriptor(g_progress, b);
    XPSetWidgetDescriptor(g_progress2, c);
}

// Called every frame: applies the window's changes once the sliders have been still for a moment, so a drag
// does not reload the lamps at every step.
void windows_tick();
void invite_tick();
void vr_changed();
bool g_vr_switch = false;  // entered or left VR: the windows follow on the next frame, when X-Plane has switched
void settings_tick() {
    const double now = qpc_us();
    if (g_bright_pending >= 0 && now - g_bright_at > 0.8e6) {
        Settings s = g_set;
        s.bright = g_bright_pending;
        g_bright_pending = -1.0f;
        apply_settings(s);
        sync_settings_ui();
    }
    if (g_vr_switch) { g_vr_switch = false; vr_changed(); }
    windows_tick();
    invite_tick();
    static double last_progress = 0;
    if (g_swin && now - last_progress > 1e6 && XPIsWidgetVisible(g_swin)) { last_progress = now; update_progress(); }
    if (!g_ui_synced || !ui_pending() || now - g_ui_changed_at < 1.2e6) return;
    const bool placed = !(g_ui.opt == g_set.opt);
    apply_settings(ui_settings());
    set_status(placed ? "Applied: lamps are being placed again, nearest first (a little while)."
                      : "Applied: lights update in a few seconds, nearest first.");
    ui_values();
}

// ---- window placement ---------------------------------------------------------------------------
// XPLMGetScreenBoundsGlobal is the box around all monitors, wasted space included: with monitors of different
// sizes or offsets (or a networked visuals PC), its centre can be off every screen. Windows go on the monitor
// with the mouse (where the user just clicked the menu), else on the first monitor X-Plane reports, else on
// the screen box; and always inside it.
struct Box { int l, t, r, b; };
std::vector<Box> g_mons;
void mon_cb(int, int l, int t, int r, int b, void*) { g_mons.push_back({l, t, r, b}); }
Box target_screen(const char* what) {
    int sl = 0, st = 0, sr = 0, sb = 0;
    XPLMGetScreenBoundsGlobal(&sl, &st, &sr, &sb);
    g_mons.clear();
    XPLMGetAllMonitorBoundsGlobal(mon_cb, nullptr);  // only full-screen X-Plane monitors; none when windowed
    int mx = 0, my = 0;
    XPLMGetMouseLocationGlobal(&mx, &my);
    std::string ms;
    for (auto& m : g_mons) ms += " [" + std::to_string(m.l) + "," + std::to_string(m.t) + "," + std::to_string(m.r) + "," + std::to_string(m.b) + "]";
    log("stream: %s: screen %d,%d,%d,%d, %zu full-screen monitors%s, mouse at %d,%d", what, sl, st, sr, sb, g_mons.size(), ms.c_str(), mx, my);
    for (auto& m : g_mons)
        if (mx >= m.l && mx < m.r && my <= m.t && my > m.b) return m;
    if (!g_mons.empty()) return g_mons.front();
    if (sr - sl < 200 || st - sb < 200) { sl = 0; sb = 0; sr = 1280; st = 720; }  // nonsense bounds: a box every setup has
    // Windowed X-Plane: the screen box is its window. Mouse inside it: centre near the mouse's half of it.
    return {sl, st, sr, sb};
}
// Top-left of a W x H window centred on `s`, kept fully inside it (top edge first: the title bar stays reachable).
void fit_window(const Box& s, int W, int H, int& x0, int& y0) {
    x0 = s.l + (s.r - s.l - W) / 2;
    y0 = s.t - (s.t - s.b - H) / 2;
    x0 = std::max(s.l, std::min(x0, s.r - W));
    y0 = std::min(s.t, std::max(y0, s.b + H));
}
// XPWidgets: moving a parent does not move its children, so the whole tree is moved by hand.
void move_widget_tree(XPWidgetID w, int dx, int dy) {
    int l, t, r, b;
    XPGetWidgetGeometry(w, &l, &t, &r, &b);
    XPSetWidgetGeometry(w, l + dx, t + dy, r + dx, b + dy);
    for (int i = 0, n = XPCountChildWidgets(w); i < n; ++i) move_widget_tree(XPGetNthChildWidget(w, i), dx, dy);
}
// Puts an existing window back on a screen the user can see (on every open: monitors and window modes change).
void place_widget_window(XPWidgetID w, const char* what) {
    int l, t, r, b;
    XPGetWidgetGeometry(w, &l, &t, &r, &b);
    Box s = target_screen(what);
    bool inside = l >= s.l && r <= s.r && t <= s.t && b >= s.b;
    if (!inside) {
        int x0, y0;
        fit_window(s, r - l, t - b, x0, y0);
        move_widget_tree(w, x0 - l, y0 - t);
        log("stream: %s: moved from %d,%d,%d,%d to %d,%d (it was not on the screen)", what, l, t, r, b, x0, y0);
    }
}


// ---- (i) info icons next to the sliders: hover or click shows a short explanation, moving away hides it ----
struct InfoTip { XPWidgetID icon = nullptr; const char* text = ""; };
std::vector<InfoTip> g_tips;
int g_tip_shown = -1;
XPWidgetID g_tip_box = nullptr;
std::vector<std::string> g_tip_lines;

std::vector<std::string> wrap_text(const char* text, float width) {
    std::vector<std::string> lines;
    std::string line, word;
    auto w_of = [](const std::string& t) { return XPLMMeasureString(xplmFont_Proportional, t.c_str(), (int)t.size()); };
    auto flush_word = [&]() {
        if (word.empty()) return;
        std::string cand = line.empty() ? word : line + " " + word;
        if (!line.empty() && w_of(cand) > width) { lines.push_back(line); line = word; }
        else line = cand;
        word.clear();
    };
    for (const char* c = text;; ++c) {
        if (*c == ' ' || *c == '\n' || *c == 0) {
            flush_word();
            if (*c == '\n') { lines.push_back(line); line.clear(); }
            if (*c == 0) break;
        } else word += *c;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}
int info_icon_cb(XPWidgetMessage msg, XPWidgetID id, intptr_t, intptr_t) {
    if (msg == xpMsg_MouseDown) {  // click: show it now (it hides when the mouse leaves)
        for (size_t i = 0; i < g_tips.size(); ++i)
            if (g_tips[i].icon == id) g_tip_shown = (int)i;
        return 1;
    }
    if (msg != xpMsg_Draw) return 0;
    int l, t, r, b;
    XPGetWidgetGeometry(id, &l, &t, &r, &b);
    bool hot = g_tip_shown >= 0 && g_tips[g_tip_shown].icon == id;
    // A small dark badge with a white "i" drawn with X-Plane's own UI calls. (OpenGL shapes do show in
    // X-Plane 12, but X-Plane leaves face culling on and draws upside down: a shape needs glDisable(GL_CULL_FACE), or
    // it is skipped. Seen on 2026-12-23 with the UI test plugin's "OpenGL check".)
    const int n = hot ? 4 : 3;
    for (int k = 0; k < n; ++k) XPLMDrawTranslucentDarkBox(l, t, r, b);
    float col[3] = {1, 1, 1};
    if (hot) { col[0] = 0.55f; col[1] = 0.80f; col[2] = 1.0f; }
    char i_txt[] = "i";
    const int iw = XPLMMeasureString(xplmFont_Proportional, "i", 1) > 0 ? (int)XPLMMeasureString(xplmFont_Proportional, "i", 1) : 3;
    const int x = (l + r - iw) / 2, y = (t + b) / 2 - 4;
    XPLMDrawString(col, x, y, i_txt, nullptr, xplmFont_Proportional);
    XPLMDrawString(col, x + 1, y, i_txt, nullptr, xplmFont_Proportional);  // twice, 1 px apart: bolder
    return 1;
}
int info_box_cb(XPWidgetMessage msg, XPWidgetID id, intptr_t, intptr_t) {
    if (msg != xpMsg_Draw) return 0;
    int l, t, r, b;
    XPGetWidgetGeometry(id, &l, &t, &r, &b);
    XPLMDrawTranslucentDarkBox(l, t, r, b);
    XPLMDrawTranslucentDarkBox(l, t, r, b);  // twice: easier to read over the sliders
    float col[3] = {0.95f, 0.95f, 0.92f};
    int fh = 0;
    XPLMGetFontDimensions(xplmFont_Proportional, nullptr, &fh, nullptr);
    int y = t - 8 - fh;
    for (auto& ln : g_tip_lines) {
        XPLMDrawString(col, l + 10, y, const_cast<char*>(ln.c_str()), nullptr, xplmFont_Proportional);
        y -= fh + 4;
    }
    return 1;
}
// Per frame while the window is open: the tip under the mouse, or none.
void info_tips_tick() {
    if (!g_swin || !g_tip_box) return;
    int want = -1;
    if (XPIsWidgetVisible(g_swin)) {
        int mx, my;
        XPLMGetMouseLocationGlobal(&mx, &my);
        for (size_t i = 0; i < g_tips.size(); ++i) {
            int l, t, r, b;
            XPGetWidgetGeometry(g_tips[i].icon, &l, &t, &r, &b);
            if (mx >= l - 2 && mx <= r + 2 && my <= t + 2 && my >= b - 2) want = (int)i;
        }
    }
    if (want == g_tip_shown && (want < 0) == !XPIsWidgetVisible(g_tip_box)) return;
    g_tip_shown = want;
    if (want < 0) { XPHideWidget(g_tip_box); return; }
    int wl, wt, wr, wb, il, it, ir, ib;
    XPGetWidgetGeometry(g_swin, &wl, &wt, &wr, &wb);
    XPGetWidgetGeometry(g_tips[want].icon, &il, &it, &ir, &ib);
    const int bl = wl + 12, br = wr - 12;
    g_tip_lines = wrap_text(g_tips[want].text, (float)(br - bl - 20));
    int fh = 0;
    XPLMGetFontDimensions(xplmFont_Proportional, nullptr, &fh, nullptr);
    const int h = (int)g_tip_lines.size() * (fh + 4) + 14;
    int top = ib - 4;                                   // under the slider's row
    if (top - h < wb + 8) top = it + h + 4;             // no room below: above it
    XPSetWidgetGeometry(g_tip_box, bl, top, br, top - h);
    XPShowWidget(g_tip_box);
}

void settings_fallback();
void show_settings_plain() {  // the old window: only if the new one cannot start
    log("stream: settings: opening (window %s)", g_swin ? "exists" : "new");
    if (!g_swin) {
        const int W = 540, H = 762;
        int x0, y0;
        fit_window(target_screen("settings"), W, H, x0, y0);
        g_swin = XPCreateWidget(x0, y0, x0 + W, y0 - H, 1, "LumenGrid settings", 1, nullptr, xpWidgetClass_MainWindow);
        if (!g_swin) {
            log("stream: settings: ERROR: X-Plane did not create the settings window (XPCreateWidget failed)");
            settings_fallback();
            return;
        }
        log("stream: settings: window created at %d,%d (%dx%d)", x0, y0, W, H);
        XPSetWidgetProperty(g_swin, xpProperty_MainWindowHasCloseBoxes, 1);
        XPAddWidgetCallback(g_swin, settings_cb);
        int y = y0 - 34;
        auto caption = [&](int x, int yy, int w, const char* text) { return XPCreateWidget(x, yy, x + w, yy - 18, 1, text, 0, g_swin, xpWidgetClass_Caption); };
        g_tips.clear();
        auto slider = [&](const char* label, int lo, int hi, XPWidgetID& sl, XPWidgetID& val, const char* tip) {
            caption(x0 + 14, y, 190, label);
            sl = XPCreateWidget(x0 + 205, y, x0 + 425, y - 18, 1, "", 0, g_swin, xpWidgetClass_ScrollBar);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarType, xpScrollBarTypeSlider);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarMin, lo);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarMax, hi);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarPageAmount, 10);
            val = caption(x0 + 435, y, 75, "");
            InfoTip it;
            it.icon = XPCreateCustomWidget(x0 + 512, y - 1, x0 + 528, y - 17, 1, "", 0, g_swin, info_icon_cb);
            it.text = tip;
            g_tips.push_back(it);
            y -= 28;
        };
        auto button = [&](int x, int yy, int w, const char* text, int type = xpPushButton, int behavior = xpButtonBehaviorPushButton) {
            XPWidgetID bt = XPCreateWidget(x, yy, x + w, yy - 20, 1, text, 0, g_swin, xpWidgetClass_Button);
            XPSetWidgetProperty(bt, xpProperty_ButtonType, type);
            XPSetWidgetProperty(bt, xpProperty_ButtonBehavior, behavior);
            return bt;
        };
        slider("Brightness / dot size", 25, 200, g_sl_bright, g_v_bright,
               "How bright the lights are. In X-Plane, brighter lights are also bigger dots. Lower it for smaller, sharper dots; raise it for a stronger city glow.");
        slider("Quality (far streets drawn)", 0, 3, g_sl_quality, g_v_quality,
               "How many streets of far-away cities are drawn. Small streets go first, highways last.\nHigh (recommended): every street you could tell apart.\nMedium / Low: fewer far streets, more FPS, for slower PCs.\nUltra: more small streets far away, for strong PCs.");
        slider("Far lights brightness match", 0, 60, g_sl_boost, g_v_boost,
               "Far away, not every small street is drawn, so the ones that are get a bit brighter to make up for it.\nMove it right if far cities look too dark compared to close up; left if they look too bright.");
        slider("Lamp colour (orange - white)", 0, 200, g_sl_color, g_v_color,
               "Middle: the real mix of old orange sodium and white LED lamps for each country.\nLeft: more orange, like cities 15 years ago.\nRight: more white LED, like modern cities.");
        slider("Distance (right = horizon)", kRangeMinKm, kRangeHorizon, g_sl_range, g_v_range,
               "How far away LumenGrid draws lights. All the way right goes to the horizon (up to 300 km). Lower it if your FPS drops when flying high.");
        slider("FPS guard (left = off)", 10, 120, g_sl_fps, g_v_fps,
               "Pick the lowest FPS you are OK with. If you drop below it, LumenGrid draws less far (down to 40 km), then slowly further again while your FPS holds. Good for VR.");
        slider("Highway traffic", 0, 200, g_sl_traffic, g_v_traffic,
               "Car headlights and taillights on big roads far away. Close up, X-Plane draws its own cars.");
        slider("House lights", 0, 200, g_sl_houses, g_v_houses,
               "Light from homes and windows in towns. Adds a warm glow between the streets.");
        slider("Car parks and junction masts", 0, 200, g_sl_extras, g_v_extras,
               "Bright lights in big car parks (malls, stores) and the tall light poles at motorway junctions.");
        slider("Dimmer at high altitude", 0, 70, g_sl_altdim, g_v_altdim,
               "Makes lights softer as you climb (steps at 2,000, 4,500 and 7,000 m), so cities do not look like a glowing carpet from cruise. Never on the ground, also at high airports. 0 = off.");
        const char* three[3] = {"Auto (by region)", "Dark", "Lit"};  // -1, 0, 1 (up to 1.2.1 the last two were swapped)
        auto info = [&](const char* tip) {  // (i) at the right end of the current row
            InfoTip it;
            it.icon = XPCreateCustomWidget(x0 + 512, y - 1, x0 + 528, y - 17, 1, "", 0, g_swin, info_icon_cb);
            it.text = tip;
            g_tips.push_back(it);
        };
        auto radios = [&](const char* label, XPWidgetID* rb, const char* tip) {
            caption(x0 + 14, y, 190, label);
            int x = x0 + 205;
            for (int k = 0; k < 3; ++k) {
                int w = k == 0 ? 160 : 55;
                rb[k] = button(x, y, 18, "", xpRadioButton, xpButtonBehaviorRadioButton);
                caption(x + 20, y, w - 20, three[k]);
                x += w + 10;
            }
            info(tip);
            y -= 26;
        };
        radios("Motorways between towns", g_rb_mw,
               "Street lights along motorways outside towns.\nAuto: dark in Europe, the USA and Canada (motorways there have no lights between towns, only at junctions), lit elsewhere.\nLit / Dark: the same everywhere. Lights in and near towns stay either way.");
        radios("Roads between towns", g_rb_cr,
               "Street lights on country roads between towns.\nAuto: dark where that is the custom (Europe, the USA, Canada), lit elsewhere.\nLit / Dark: the same everywhere. Villages keep their lights either way.");
        g_cb_fade = button(x0 + 14, y, 18, "", xpRadioButton, xpButtonBehaviorCheckBox);
        caption(x0 + 36, y, 380, "Fade near the ground (below 1,500 ft, runway lights stand out)");
        info("Below 1,500 ft, LumenGrid's lights get thinner, so runway and approach lights stand out on final. Off: the city stays full all the way down.");
        y -= 26;
        g_cb_night = button(x0 + 14, y, 18, "", xpRadioButton, xpButtonBehaviorCheckBox);
        caption(x0 + 36, y, 460, "Late night (00:30-05:00): some streets go dark or dim, where that is done");
        info("Between 00:30 and 05:00 local time, some streets go dark or dimmer, where towns really do that to save energy (for example France, the UK and Germany). Untick to keep every lamp on all night.");
        y -= 26;
        g_cb_update = button(x0 + 14, y, 18, "", xpRadioButton, xpButtonBehaviorCheckBox);
        caption(x0 + 36, y, 460, "Check for a new version when X-Plane starts (asks GitHub, sends nothing about you)");
        info("When X-Plane starts, LumenGrid asks GitHub once whether a newer version is out, and shows a small notice if there is. Nothing about you or your PC is sent.");
        y -= 28;
        caption(x0 + 14, y, 190, "No LumenGrid lights near");
        g_tf_off = XPCreateWidget(x0 + 205, y, x0 + 425, y - 20, 1, "", 0, g_swin, xpWidgetClass_TextField);
        XPSetWidgetProperty(g_tf_off, xpProperty_MaxCharacters, 300);
        g_bt_off = button(x0 + 435, y, 70, "Set");
        info("For airports whose scenery already has its own street lights. Type their codes, then press Set; LumenGrid adds no lights around them.\nAdd :km for the size, e.g. EGLL KJFK:8 (5 km if left out).");
        y -= 22;
        caption(x0 + 205, y, 300, "airports, e.g. EGLL KJFK:8 (km, default 5)");
        y -= 26;
        g_bt_apply = caption(x0 + 14, y, W - 28, "All changes applied.");
        y -= 20;
        g_progress = caption(x0 + 14, y, W - 28, "");
        y -= 18;
        g_progress2 = caption(x0 + 14, y, W - 28, "");
        y -= 28;
        caption(x0 + 14, y, 300, "PRESETS");
        y -= 24;
        g_bt_prev = button(x0 + 14, y, 30, "<");
        g_preset_name = caption(x0 + 52, y, 290, "");
        g_bt_next = button(x0 + 345, y, 30, ">");
        g_bt_load = button(x0 + 385, y, 120, "Load preset");
        y -= 28;
        g_save_name = XPCreateWidget(x0 + 14, y, x0 + 260, y - 20, 1, "My preset", 0, g_swin, xpWidgetClass_TextField);
        XPSetWidgetProperty(g_save_name, xpProperty_MaxCharacters, 40);
        g_bt_save = button(x0 + 270, y, 235, "Save current as preset (export)");
        y -= 28;
        g_bt_copy = button(x0 + 14, y, 240, "Copy settings (to share)");
        g_bt_paste = button(x0 + 265, y, 240, "Paste settings (import)");
        y -= 28;
        g_bt_folder = button(x0 + 14, y, 240, "Open presets folder");
        g_bt_rescan = button(x0 + 265, y, 240, "Rescan presets folder");
        y -= 28;
        g_bt_report = button(x0 + 14, y, 240, "Make bug report");
        caption(x0 + 265, y, 240, "writes a file to send with a bug");
        y -= 32;
        g_status = caption(x0 + 14, y, W - 28, "Changes apply on their own. Presets: load, save, copy or paste.");
        // Created last, so it is drawn over everything else in the window.
        g_tip_box = XPCreateCustomWidget(x0 + 12, y0 - 40, x0 + W - 12, y0 - 80, 0, "", 0, g_swin, info_box_cb);
        g_tip_shown = -1;
        scan_presets();
    }
    else place_widget_window(g_swin, "settings");
    sync_settings_ui();
    XPShowWidget(g_swin);
    XPBringRootWidgetToFront(g_swin);
    int l, t, r, b;
    XPGetWidgetGeometry(g_swin, &l, &t, &r, &b);
    log("stream: settings: window %s at %d,%d,%d,%d%s", XPIsWidgetVisible(g_swin) ? "shown" : "NOT VISIBLE", l, t, r, b,
        XPIsWidgetVisible(g_swin) ? "" : " - showing the plain fallback window instead");
    if (!XPIsWidgetVisible(g_swin)) settings_fallback();
}


// ---- About window: plain text in an X-Plane floating window ---------------------------------------
XPLMWindowID g_about = nullptr;
const std::string kAboutName = std::string("LumenGrid ") + kVersion;
const char* const kAboutLines[] = {
    kAboutName.c_str(),
    "",
    "Street lights for every city in X-Plane 12, from up close to the horizon.",
    "",
    "LumenGrid reads the roads from the scenery you already have and places",
    "street lamps along them, worldwide. X-Plane's own lamps stay up close,",
    "with their road lighting and glow; LumenGrid takes over where they fade.",
    "",
    "- Real regional mix of orange sodium and white LED lamps",
    "- Lamps switch on gradually at dusk",
    "- Late at night some streets go dark or dim, where that is the practice",
    "- A few failing lamps flicker, a few are burned out",
    "- Far traffic on motorways and main roads, car parks, motorway junctions",
    "- Lamps and house light in built-up areas, the countryside stays dark",
    "- Traffic and house light thin out late at night",
    "- Plugins > LumenGrid > Settings: brightness, distance, traffic, houses,",
    "  roads between towns (Auto: dark in Europe, USA, Canada), presets, import / export",
    "- Tells you when a new version is out (Settings: on/off)",
    "- Lamp colour (orange to white), dimmer at altitude, FPS guard, VR preset",
    "- No lights near airports you list; Make bug report (one file to send)",
    "- Optional fade near the ground; bindable commands (see README.txt)",
    "- Lamps load during the loading screen, so flights start fully lit",
    "- Far streets are thinned and streamed on background threads to keep it light",
    "",
    "Built and optimized by Claude (Anthropic).",
    "Tested by saantiqz.",
};
constexpr int kAboutW = 560, kAboutLineH = 16;

void about_draw(XPLMWindowID w, void*) {
    int l, t, r, b;
    XPLMGetWindowGeometry(w, &l, &t, &r, &b);
    float white[] = {1.0f, 1.0f, 1.0f}, gold[] = {1.0f, 0.82f, 0.45f};
    int y = t - 20;
    for (size_t i = 0; i < sizeof kAboutLines / sizeof kAboutLines[0]; ++i, y -= kAboutLineH) {
        bool head = i == 0 || std::strncmp(kAboutLines[i], "Built", 5) == 0 || std::strncmp(kAboutLines[i], "Tested", 6) == 0;
        XPLMDrawString(head ? gold : white, l + 14, y, (char*)kAboutLines[i], nullptr, xplmFont_Proportional);
    }
}
int about_mouse(XPLMWindowID, int, int, XPLMMouseStatus, void*) { return 1; }
void about_key(XPLMWindowID, char, XPLMKeyFlags, char, void*, int) {}
XPLMCursorStatus about_cursor(XPLMWindowID, int, int, void*) { return xplm_CursorDefault; }
int about_wheel(XPLMWindowID, int, int, int, int, void*) { return 1; }

void show_about_plain() {
    if (!g_about) {
        int sl, st, sr, sb;
        XPLMGetScreenBoundsGlobal(&sl, &st, &sr, &sb);
        int h = 40 + kAboutLineH * (int)(sizeof kAboutLines / sizeof kAboutLines[0]);
        int left = (sl + sr - kAboutW) / 2, top = (st + sb + h) / 2;
        XPLMCreateWindow_t cw{};
        cw.structSize = sizeof cw;
        cw.left = left; cw.top = top; cw.right = left + kAboutW; cw.bottom = top - h;
        cw.visible = 1;
        cw.drawWindowFunc = about_draw;
        cw.handleMouseClickFunc = about_mouse;
        cw.handleRightClickFunc = about_mouse;
        cw.handleKeyFunc = about_key;
        cw.handleCursorFunc = about_cursor;
        cw.handleMouseWheelFunc = about_wheel;
        cw.decorateAsFloatingWindow = xplm_WindowDecorationRoundRectangle;
        cw.layer = xplm_WindowLayerFloatingWindows;
        g_about = XPLMCreateWindowEx(&cw);
        if (!g_about) { log("stream: about: X-Plane did not create the window"); return; }
        XPLMSetWindowTitle(g_about, "About LumenGrid");
        XPLMSetWindowPositioningMode(g_about, xplm_WindowPositionFree, -1);
    }
    XPLMSetWindowIsVisible(g_about, 1);
    XPLMBringWindowToFront(g_about);
}


// ---- settings fallback: a plain X-Plane window (the same kind as About), for setups where the widget window
// cannot show. Lists the current settings and how to change them with the settings file.
XPLMWindowID g_sfb = nullptr;
std::vector<std::string> g_sfb_lines;
void sfb_draw(XPLMWindowID w, void*) {
    int l, t, r, b;
    XPLMGetWindowGeometry(w, &l, &t, &r, &b);
    float white[] = {1.0f, 1.0f, 1.0f}, gold[] = {1.0f, 0.82f, 0.45f};
    int y = t - 20;
    for (size_t i = 0; i < g_sfb_lines.size(); ++i, y -= kAboutLineH)
        XPLMDrawString(i == 0 ? gold : white, l + 14, y, (char*)g_sfb_lines[i].c_str(), nullptr, xplmFont_Proportional);
}
void settings_fallback() {
    char b[400];
    g_sfb_lines.clear();
    g_sfb_lines.push_back("LumenGrid settings (plain window)");
    g_sfb_lines.push_back("");
    std::snprintf(b, sizeof b, "Brightness %.2f   Distance %s   Traffic %.2f   Houses %.2f   Extras %.2f", g_set.bright,
                  g_set.range_km ? (std::to_string(g_set.range_km) + " km").c_str() : "horizon", g_set.opt.traffic, g_set.opt.houses, g_set.opt.extras);
    g_sfb_lines.push_back(b);
    std::snprintf(b, sizeof b, "Lamp colour %+.2f   Altitude dimming %.2f   Late night %s   FPS guard %s   Off near: %s", g_set.color, g_set.alt_dim,
                  g_set.late_night ? "on" : "off", g_set.fps_target ? std::to_string(g_set.fps_target).c_str() : "off",
                  g_set.off_near.empty() ? "-" : g_set.off_near.c_str());
    g_sfb_lines.push_back(b);
    g_sfb_lines.push_back("");
    g_sfb_lines.push_back("The full settings window could not be shown on this setup (see Log.txt).");
    g_sfb_lines.push_back("To change settings, edit this file with a text editor:");
    g_sfb_lines.push_back("  " + prefs_path());
    g_sfb_lines.push_back("then choose Plugins > LumenGrid > Reload settings file");
    g_sfb_lines.push_back("(or bind the command lumengrid/reload_settings). README.txt lists the lines.");
    if (!g_sfb) {
        int h = 40 + kAboutLineH * (int)g_sfb_lines.size(), x0, y0;
        fit_window(target_screen("settings fallback"), kAboutW + 120, h, x0, y0);
        XPLMCreateWindow_t cw{};
        cw.structSize = sizeof cw;
        cw.left = x0; cw.top = y0; cw.right = x0 + kAboutW + 120; cw.bottom = y0 - h;
        cw.visible = 1;
        cw.drawWindowFunc = sfb_draw;
        cw.handleMouseClickFunc = about_mouse;
        cw.handleRightClickFunc = about_mouse;
        cw.handleKeyFunc = about_key;
        cw.handleCursorFunc = about_cursor;
        cw.handleMouseWheelFunc = about_wheel;
        cw.decorateAsFloatingWindow = xplm_WindowDecorationRoundRectangle;
        cw.layer = xplm_WindowLayerFloatingWindows;
        g_sfb = XPLMCreateWindowEx(&cw);
        if (!g_sfb) { log("stream: settings fallback: ERROR: X-Plane did not create the window either. Edit %s and reload it.", prefs_path().c_str()); return; }
        XPLMSetWindowTitle(g_sfb, "LumenGrid settings");
        XPLMSetWindowPositioningMode(g_sfb, xplm_WindowPositionFree, -1);
    }
    XPLMSetWindowIsVisible(g_sfb, 1);
    XPLMBringWindowToFront(g_sfb);
    log("stream: settings fallback: plain window shown");
}
// Reads LumenGrid_prefs.txt again and applies it (for editing the file while X-Plane runs).
void reload_prefs_file() {
    std::string t;
    Settings s = g_set;
    if (!read_file(prefs_path(), t)) { log("stream: reload settings: %s not found", prefs_path().c_str()); return; }
    if (!settings_from_text(t, s)) { log("stream: reload settings: nothing usable in %s", prefs_path().c_str()); return; }
    log("stream: reload settings: applied %s", prefs_path().c_str());
    apply_settings(s);
    if (g_ui_synced) sync_settings_ui();
}

// ---- short on-screen notice (commands: brightness, presets) ------------------------------------------
// A small dark box at the top of the screen for 3 s; in VR it floats in front of the user.
XPLMWindowID g_toast = nullptr;
std::string g_toast_text;
double g_toast_until = 0;
void toast_draw(XPLMWindowID w, void*) {
    if (qpc_us() > g_toast_until) { XPLMSetWindowIsVisible(w, 0); return; }
    int l, t, r, b;
    XPLMGetWindowGeometry(w, &l, &t, &r, &b);
    XPLMDrawTranslucentDarkBox(l, t, r, b);
    float gold[] = {1.0f, 0.82f, 0.45f};
    XPLMDrawString(gold, l + 12, t - 20, (char*)g_toast_text.c_str(), nullptr, xplmFont_Proportional);
}
int toast_mouse(XPLMWindowID w, int, int, XPLMMouseStatus, void*) { XPLMSetWindowIsVisible(w, 0); return 1; }
void toast(const std::string& text);
void toast_plain(const std::string& text) {
    log("stream: %s", text.c_str());
    g_toast_text = text;
    g_toast_until = qpc_us() + 3e6;
    const int W = std::max(260, 24 + (int)text.size() * 7), H = 32;
    const bool vr = dr_vr && XPLMGetDatai(dr_vr) != 0;
    Box sc = target_screen("notice");
    const int x0 = sc.l + (sc.r - sc.l - W) / 2, y0 = sc.t - 60;
    if (!g_toast) {
        XPLMCreateWindow_t cw{};
        cw.structSize = sizeof cw;
        cw.left = x0; cw.top = y0; cw.right = x0 + W; cw.bottom = y0 - H;
        cw.visible = 0;
        cw.drawWindowFunc = toast_draw;
        cw.handleMouseClickFunc = toast_mouse;
        cw.handleRightClickFunc = toast_mouse;
        cw.handleKeyFunc = about_key;
        cw.handleCursorFunc = about_cursor;
        cw.handleMouseWheelFunc = about_wheel;
        cw.decorateAsFloatingWindow = xplm_WindowDecorationNone;
        cw.layer = xplm_WindowLayerFloatingWindows;
        g_toast = XPLMCreateWindowEx(&cw);
        if (!g_toast) return;  // the log line above still says it
    }
    if (vr) {
        XPLMSetWindowPositioningMode(g_toast, xplm_WindowVR, -1);
        XPLMSetWindowGeometryVR(g_toast, W, H);
    } else {
        XPLMSetWindowPositioningMode(g_toast, xplm_WindowPositionFree, -1);
        XPLMSetWindowGeometry(g_toast, x0, y0, x0 + W, y0 - H);
    }
    XPLMSetWindowIsVisible(g_toast, 1);
    XPLMBringWindowToFront(g_toast);
}

// Bindable commands: brightness in 10 % steps, presets forwards and backwards.
void step_brightness(float d) {
    float cur = g_bright_pending >= 0 ? g_bright_pending : g_set.bright;
    g_bright_pending = std::clamp(std::round((cur + d) * 20.0f) / 20.0f, 0.25f, 2.0f);
    g_bright_at = qpc_us();
    toast("LumenGrid brightness " + std::to_string((int)std::lround(g_bright_pending * 100)) + " %");
}
void set_active_preset(const std::string& name);
void step_preset(int d) {
    if (g_presets.empty()) scan_presets();
    const int n = (int)g_presets.size();
    if (!n) return;
    g_preset_i = ((g_preset_i + d) % n + n) % n;
    set_active_preset(g_presets[g_preset_i].name);
    apply_settings(spike::keep_machine(g_presets[g_preset_i].s, g_set));
    sync_settings_ui();
    toast("LumenGrid preset: " + g_presets[g_preset_i].name);
}

// ---- bug report -----------------------------------------------------------------------------------
// One text file with what a bug report needs: versions, screens, the settings, what LumenGrid is doing, the
// top of Log.txt (system and graphics card) and LumenGrid's own lines in it, never another program's text. The
// X-Plane folder, the user's home folder and email addresses are replaced. Nothing is sent anywhere: the user
// decides what to share.
bool g_set_open = false;  // the settings window; our own note, so a closed window costs one test per frame
void ui_note_text(bool ok, const char* text);
void make_bug_report() {
    std::string r = "LumenGrid bug report\nPlease read it before you post it. Nothing was sent anywhere.\n\n";
    char b[512];
    int xpv = 0, xplmv = 0;
    XPLMHostApplicationID host;
    XPLMGetVersions(&xpv, &xplmv, &host);
#if defined(_WIN32)
    const char* os = "Windows";
#elif defined(__APPLE__)
    const char* os = "macOS";
#else
    const char* os = "Linux";
#endif
    std::time_t now = std::time(nullptr);
    char when[64] = "?";
    std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", std::localtime(&now));
    std::snprintf(b, sizeof b, "LumenGrid %s, X-Plane %d (SDK %d), %s, VR %s, made %s\n", kVersion, xpv, xplmv, os,
                  dr_vr && XPLMGetDatai(dr_vr) ? "on" : "off", when);
    r += b;
    int sl, st, sr, sb;
    XPLMGetScreenBoundsGlobal(&sl, &st, &sr, &sb);
    g_mons.clear();
    XPLMGetAllMonitorBoundsGlobal(mon_cb, nullptr);
    std::snprintf(b, sizeof b, "Screen %d,%d,%d,%d, %zu full-screen monitors, settings window %s\n", sl, st, sr, sb, g_mons.size(),
                  g_swin ? "old one in use" : g_set_open ? "open" : "closed");
    r += b;
    int ready = 0, empty = 0, busy = 0;
    for (auto& [k, t] : g_tiles) (t.state == T_READY ? ready : t.state == T_EMPTY ? empty : busy)++;
    std::snprintf(b, sizeof b,
                  "Lamps %s, scenery %s, %zu packs. Camera %.2f %.2f at %.0f m. Areas: %d ready, %d empty, %d loading. %zu lights shown.\n"
                  "Drawing to %.0f km, loading to %.0f km. FPS guard %s (%.0f FPS). Altitude dimming x%.2f.\n",
                  g_on ? "ON" : "OFF", g_scenery_ready ? "ready" : "not ready", g_packs.size(), g_cam_lat, g_cam_lon, g_cam_alt, ready, empty, busy,
                  held_lights(), g_vis_radius / 1000, g_radius / 1000, g_guard.limit_km > 0 ? "limiting" : "not limiting", g_guard_fps, g_alt_factor);
    r += b;
    r += "\n--- settings (LumenGrid_prefs.txt) ---\n" + settings_to_text(g_set, "current", true);
    // Log.txt: X-Plane keeps writing it; a plain shared read works on every system.
    std::string logp = g_xp_root + "Log.txt", text;
    if (FILE* f = std::fopen(logp.c_str(), "rb")) {
        char buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && text.size() < (64u << 20)) text.append(buf, n);
        std::fclose(f);
    }
    if (text.empty()) r += "\n--- Log.txt could not be read ---\n";
    else {
        std::vector<std::string> head, ours;
        spike::bug_report_lines(text, head, ours);
        r += "\n--- top of Log.txt ---\n";
        for (auto& l : head) r += l + "\n";
        const size_t keep = 1500;
        r += "\n--- LumenGrid lines in Log.txt (" + std::to_string(ours.size()) + (ours.size() > keep ? ", last 1500" : "") + ") ---\n";
        for (size_t i = ours.size() > keep ? ours.size() - keep : 0; i < ours.size(); ++i) r += ours[i] + "\n";
    }
    spike::hide_folder(r, g_xp_root, "<X-Plane folder>");
    for (const char* var : {"USERPROFILE", "HOME"})
        if (const char* h = std::getenv(var)) spike::hide_folder(r, h, "<home>");
    spike::hide_emails(r);
    const std::string out = g_dir + "LumenGrid_bug_report.txt";
    if (write_file(out, r)) {
        log("stream: bug report written to %s", out.c_str());
        set_status("Bug report saved: LumenGrid_bug_report.txt (folder opened). Read it, then send it.");
        ui_note_text(true, "Bug report saved. Read it before you send it.");
        if (!g_set_open) toast("LumenGrid: bug report saved in the LumenGrid folder");
        plat::open_external(g_dir);
    } else {
        set_status("Could not write the bug report (see Log.txt).");
        ui_note_text(false, "Could not write the bug report (see Log.txt).");
    }
}

// ---- update check ---------------------------------------------------------------------------------
// Once at start (if on) a background thread asks GitHub for the latest release tag. Nothing about the user is
// sent: a plain HTTPS GET with a generic User-Agent. A newer version shows a small notice once (per version,
// "Skip" remembers it) and renames the menu item into a link to the download page.
constexpr const char* kDiscordUrl = "https://discord.gg/2kNsJ7TdMa";  // never ends, opens #welcome
constexpr const char* kDownloadUrl = "https://forums.x-plane.org/files/file/103071-lumengrid-street-lights-to-the-horizon-for-every-city/";
std::thread g_upd_thread;
std::mutex g_upd_mx;
std::string g_upd_latest;          // e.g. "1.2", empty on failure
std::atomic<int> g_upd_state{0};   // 0 idle, 1 checking, 2 finished (result in g_upd_latest)
bool g_upd_manual = false;         // started from the menu: also say "up to date" / "could not check"
int g_mi_update = -1;
XPWidgetID g_upd_win = nullptr, g_upd_text = nullptr, g_upd_open = nullptr, g_upd_later = nullptr, g_upd_skip = nullptr;

std::string fetch_latest_tag() {
    std::string body = plat::https_get("api.github.com", "/repos/saaantiqz/LumenGrid/releases/latest", "LumenGrid-update-check");
    size_t p = body.find("\"tag_name\"");
    if (p == std::string::npos) return "";
    p = body.find('"', body.find(':', p) + 1);
    size_t e = p == std::string::npos ? p : body.find('"', p + 1);
    if (e == std::string::npos) return "";
    std::string tag = body.substr(p + 1, e - p - 1);
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);
    for (char c : tag)
        if (!std::isdigit((unsigned char)c) && c != '.') return "";
    return tag;
}
// a < b, comparing dotted numbers ("1.1.10" > "1.1.9")
bool version_less(const std::string& a, const std::string& b) {
    int x[3] = {}, y[3] = {};
    std::sscanf(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
    std::sscanf(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; ++i)
        if (x[i] != y[i]) return x[i] < y[i];
    return false;
}
void start_update_check(bool manual) {
    if (g_upd_state == 1) return;
    if (g_upd_thread.joinable()) g_upd_thread.join();
    g_upd_manual = manual;
    g_upd_state = 1;
    g_upd_thread = std::thread([] {
        std::string t = fetch_latest_tag();
        { std::lock_guard<std::mutex> lk(g_upd_mx); g_upd_latest = t; }
        g_upd_state = 2;
    });
}

int update_cb(XPWidgetMessage msg, XPWidgetID, intptr_t p1, intptr_t) {
    if (msg == xpMessage_CloseButtonPushed) { XPHideWidget(g_upd_win); return 1; }
    if (msg != xpMsg_PushButtonPressed) return 0;
    XPWidgetID w = (XPWidgetID)p1;
    if (w == g_upd_open) plat::open_external(kDownloadUrl);
    if (w == g_upd_skip) { std::lock_guard<std::mutex> lk(g_upd_mx); g_skip_ver = g_upd_latest; save_prefs(); }
    XPHideWidget(g_upd_win);
    return 1;
}
std::string g_newer;  // a version newer than this one, once known
void show_update_notice(const std::string& head, const std::string& text, bool offer);
void show_update_notice_plain(const std::string& text, bool offer) {
    if (!g_upd_win) {
        int l, t, r, b;
        XPLMGetScreenBoundsGlobal(&l, &t, &r, &b);
        const int W = 470, H = 110, x0 = l + (r - l - W) / 2, y0 = t - 120;
        g_upd_win = XPCreateWidget(x0, y0, x0 + W, y0 - H, 1, "LumenGrid update", 1, nullptr, xpWidgetClass_MainWindow);
        XPSetWidgetProperty(g_upd_win, xpProperty_MainWindowHasCloseBoxes, 1);
        XPAddWidgetCallback(g_upd_win, update_cb);
        g_upd_text = XPCreateWidget(x0 + 14, y0 - 34, x0 + W - 14, y0 - 52, 1, "", 0, g_upd_win, xpWidgetClass_Caption);
        auto bt = [&](int x, int w, const char* name) {
            XPWidgetID id = XPCreateWidget(x, y0 - 70, x + w, y0 - 90, 1, name, 0, g_upd_win, xpWidgetClass_Button);
            XPSetWidgetProperty(id, xpProperty_ButtonType, xpPushButton);
            return id;
        };
        g_upd_open = bt(x0 + 14, 170, "Open download page");
        g_upd_later = bt(x0 + 194, 120, "Later");
        g_upd_skip = bt(x0 + 324, 132, "Skip this version");
    }
    XPSetWidgetDescriptor(g_upd_text, text.c_str());
    if (offer) { XPShowWidget(g_upd_open); XPShowWidget(g_upd_skip); XPSetWidgetDescriptor(g_upd_later, "Later"); }
    else { XPHideWidget(g_upd_open); XPHideWidget(g_upd_skip); XPSetWidgetDescriptor(g_upd_later, "OK"); }
    XPShowWidget(g_upd_win);
    XPBringRootWidgetToFront(g_upd_win);
}
// Every frame: picks up a finished check on the main thread (widgets and menus are main-thread only).
void update_tick() {
    if (g_upd_state != 2) return;
    g_upd_state = 0;
    std::string latest;
    { std::lock_guard<std::mutex> lk(g_upd_mx); latest = g_upd_latest; }
    if (latest.empty()) {
        log("stream: update check: could not reach GitHub");
        if (g_upd_manual) show_update_notice("Could not check", "There was no answer from GitHub. Try again later, or look at the download page.", false);
        return;
    }
    const bool newer = version_less(kVersion, latest);
    log("stream: update check: latest %s, this is %s%s", latest.c_str(), kVersion, newer ? " - update available" : "");
    if (!newer) {
        if (g_upd_manual) show_update_notice("You are up to date", std::string("LumenGrid ") + kVersion + " is the latest version.", false);
        return;
    }
    g_newer = latest;
    std::string item = "Update available: " + latest + " (open download page)";
    if (g_mi_update >= 0) XPLMSetMenuItemName(g_menu, g_mi_update, item.c_str(), 0);
    if (g_upd_manual || latest != g_skip_ver)
        show_update_notice("LumenGrid " + latest + " is out", std::string("You have ") + kVersion + ". To update, replace the LumenGrid folder.", true);
}

void place_settings();
#include "spike/windows.inc"

void menu_cb(void*, void* item) {
    switch ((intptr_t)item) {
        case M_ON: g_bench.running = false; if (g_suite.running) suite_finish("lamps switched by hand"); set_on(true); break;
        case M_OFF: g_bench.running = false; if (g_suite.running) suite_finish("lamps switched by hand"); set_on(false); break;
        case M_BENCH:
            g_bench = Bench{};
            g_bench.running = true;
            g_bench.t0 = qpc_us();
            set_on(kBenchOn[0]);
            log("stream: benchmark started: 3 rounds of OFF, ON - 12 s each. Hands off for 75 seconds.");
            break;
        case M_SUITE:
            if (g_suite.running) suite_finish("stopped from the menu");
            else suite_start();
            break;
        case M_ABOUT: show_about(); break;
        case M_SETTINGS: log("stream: menu: Settings and presets clicked"); show_settings(); break;
        case M_RELOAD: reload_prefs_file(); break;
        case M_REPORT: make_bug_report(); break;
        case M_UPDATE: {
            bool known;
            { std::lock_guard<std::mutex> lk(g_upd_mx); known = !g_upd_latest.empty() && version_less(kVersion, g_upd_latest); }
            if (known) plat::open_external(kDownloadUrl);
            else start_update_check(true);
            break;
        }
    }
}

// Bindable commands (Settings > Keyboard / Joystick): lumengrid/toggle and lumengrid/fade_low_toggle.
int cmd_cb(XPLMCommandRef cmd, XPLMCommandPhase phase, void*) {
    if (phase != xplm_CommandBegin) return 0;
    if (cmd == g_cmd_toggle) { g_bench.running = false; set_on(!g_on); }
    else if (cmd == g_cmd_fade) set_fade(!g_fade_low);
    else if (cmd == g_cmd_settings) { log("stream: command lumengrid/settings"); show_settings(); }
    else if (cmd == g_cmd_reload) reload_prefs_file();
    else if (cmd == g_cmd_bright_up) step_brightness(0.1f);
    else if (cmd == g_cmd_bright_down) step_brightness(-0.1f);
    else if (cmd == g_cmd_next_preset) step_preset(1);
    else if (cmd == g_cmd_prev_preset) step_preset(-1);
    else if (cmd == g_cmd_report) make_bug_report();
    else if (cmd == g_cmd_bench) menu_cb(nullptr, (void*)M_BENCH);
    else if (cmd == g_cmd_suite) menu_cb(nullptr, (void*)M_SUITE);
    return 0;
}

}  // namespace
namespace lg {  // for the tools in tests/, which use the real X-Plane folder: what comes only once is not for them
bool stream_at_rest() { return stream_idle(); }
void stream_no_invite() { g_invite = kInviteDone; }
}

// The light files of the last session are out of the way at once; a worker deletes them when it has nothing else to do. (X-Plane's
// start stood still for over a second while thousands of them were deleted here.)
void clear_generated() {
    const std::string gen = g_gen_dir.substr(0, g_gen_dir.size() - 1), old = "generated_old";
    auto is_obj = [](const std::string& n) { return n.size() > 4 && n.substr(n.size() - 4) == ".obj"; };
    std::vector<std::string> aside;  // those of earlier sessions too, if they ended before all was deleted
    for (const auto& e : plat::list_dir(g_dir))
        if (e.is_dir && e.name.compare(0, old.size(), old) == 0 && e.name.find_first_not_of("0123456789", old.size()) == std::string::npos) aside.push_back(g_dir + e.name);
    const auto left = plat::list_dir(gen);
    if (!left.empty()) {
        std::string to;
        for (int i = 1; i < 10 && to.empty(); ++i) {
            const std::string name = g_dir + old + std::to_string(i);
            if (std::find(aside.begin(), aside.end(), name) == aside.end()) to = name;
        }
        if (!to.empty() && plat::replace_file(gen, to)) aside.push_back(to);
        else  // some file is in use, or there is no name left: here and now
            for (const auto& e : left) {
                if (e.is_dir) delete_dir(g_gen_dir + e.name);
                else if (is_obj(e.name)) plat::delete_file(g_gen_dir + e.name);
            }
    }
    plat::make_dir(g_gen_dir);
    for (const std::string& dir : aside) {
        for (const auto& e : plat::list_dir(dir)) {
            const std::string path = dir + plat::kSep + e.name;
            if (!e.is_dir) {
                if (is_obj(e.name)) plat::delete_file(path);
                else plat::replace_file(path, g_gen_dir + e.name);  // not ours: back to where it was
                continue;
            }
            Job j;
            j.type = J_DELETE_DIR;
            j.prio = 1e18;
            j.path = path;
            j.old_path = dir;
            push_job(std::move(j));
        }
        plat::remove_dir(dir);  // if nothing is left in it
    }
}

PLUGIN_API int XPluginStart(char* name, char* sig, char* desc) {
    log_main_thread();
    std::strcpy(name, "LumenGrid");
    std::strcpy(sig, "claude.lumengrid");
    std::strcpy(desc, "LumenGrid: street lamps on the real roads of every city, from up close to the horizon. Built and optimized by Claude.");
    XPLMEnableFeature("XPLM_USE_NATIVE_PATHS", 1);
    log_banner("LumenGrid (street lamps to the horizon)", kVersion);

    char path[512];
    XPLMGetPluginInfo(XPLMGetMyID(), nullptr, path, nullptr, nullptr);
    g_dir = path;
    for (int i = 0; i < 2; ++i) g_dir = g_dir.substr(0, g_dir.find_last_of("\\/"));
    g_dir += plat::kSep;
    g_gen_dir = g_dir + "generated" + plat::kSep;
    g_cache_dir = g_dir + "cache" + plat::kSep;
    {
        int xplmv = 0;
        XPLMHostApplicationID host;
        XPLMGetVersions(&g_xp_ver, &xplmv, &host);
    }
    {
        // Path X-Plane loads objects by: relative to its own folder, whatever this plugin's folder is called.
        std::string folder = g_dir.substr(0, g_dir.size() - 1);
        folder = folder.substr(folder.find_last_of("\\/") + 1);
        g_rel_gen = "Resources/plugins/" + folder + "/generated/";
    }
    char sys[512];
    XPLMGetSystemPath(sys);
    g_xp_root = sys;
    read_xp_lights();

    dr_zulu = XPLMFindDataRef("sim/time/zulu_time_sec");
    dr_gpu = XPLMFindDataRef("sim/time/gpu_time_per_frame_sec_approx");
    dr_paused = XPLMFindDataRef("sim/time/paused");
    dr_fov = XPLMFindDataRef("sim/graphics/view/field_of_view_deg");
    dr_win_w = XPLMFindDataRef("sim/graphics/view/window_width");
    dr_win_h = XPLMFindDataRef("sim/graphics/view/window_height");
    dr_vis = XPLMFindDataRef("sim/graphics/view/visibility_effective_m");
    dr_zulu_w = XPLMFindDataRef("sim/time/zulu_time_sec");
    g_cmd_pause = XPLMFindCommand("sim/operation/pause_on");
    g_cmd_unpause = XPLMFindCommand("sim/operation/pause_off");
    g_cmd_shot = XPLMFindCommand("sim/operation/screenshot");
    g_cmd_chase = XPLMFindCommand("sim/view/chase");
    dr_vx = XPLMFindDataRef("sim/graphics/view/view_x");
    dr_px = XPLMFindDataRef("sim/flightmodel/position/local_x");
    dr_py = XPLMFindDataRef("sim/flightmodel/position/local_y");
    dr_pz = XPLMFindDataRef("sim/flightmodel/position/local_z");
    dr_avx = XPLMFindDataRef("sim/flightmodel/position/local_vx");  // optional: read-ahead along the track
    dr_avy = XPLMFindDataRef("sim/flightmodel/position/local_vy");
    dr_avz = XPLMFindDataRef("sim/flightmodel/position/local_vz");
    dr_vy = XPLMFindDataRef("sim/graphics/view/view_y");
    dr_vz = XPLMFindDataRef("sim/graphics/view/view_z");
    dr_sun = XPLMFindDataRef("sim/graphics/scenery/sun_pitch_degrees");
    dr_xp_lights = XPLMFindDataRef("sim/graphics/scenery/percent_lights_on");
    // Our objects animate on this dataref: it must exist before any of them loads.
    auto reg = [](const char* name, intptr_t i) {
        return XPLMRegisterDataAccessor(name, xplmType_Float, 0, nullptr, nullptr, fx_get, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                        nullptr, (void*)i, nullptr);
    };
    dr_dusk_own = reg(kDuskDataref, 0);
    dr_night_own = reg(kNightDataref, 1);
    dr_flicker_own = reg(kFlickerDataref, 2);
    for (int i = 0; i < 4; ++i) dr_glow_own[i] = reg(kGlowDataref[i], 3 + i);
    dr_off_own = reg(kOffDataref, 7);
    dr_local_time = XPLMFindDataRef("sim/time/local_time_sec");
    dr_agl = XPLMFindDataRef("sim/flightmodel/position/y_agl");
    dr_elev = XPLMFindDataRef("sim/flightmodel/position/elevation");
    dr_vr = XPLMFindDataRef("sim/graphics/VR/enabled");
    dr_scen_load = XPLMFindDataRef("sim/graphics/scenery/async_scenery_load_in_progress");
    dr_run_time = XPLMFindDataRef("sim/time/total_running_time_sec");
    dr_lat_ref = XPLMFindDataRef("sim/flightmodel/position/lat_ref");
    dr_lon_ref = XPLMFindDataRef("sim/flightmodel/position/lon_ref");
    if (!dr_px || !dr_py || !dr_pz || !dr_zulu || !dr_gpu || !dr_vx || !dr_vy || !dr_vz || !dr_lat_ref || !dr_lon_ref || !dr_sun || !dr_local_time || !dr_run_time) {
        log("stream: required dataref missing, not starting");
        return 0;
    }

    // Our own scratch folder: start clean (files from earlier versions and sessions).
    clear_generated();
    plat::main_cpu_init();

    g_probe = XPLMCreateProbe(xplm_ProbeY);

    int top = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "LumenGrid", nullptr, 0);
    g_menu = XPLMCreateMenu("LumenGrid", XPLMFindPluginsMenu(), top, menu_cb, nullptr);
    g_mi_on = XPLMAppendMenuItem(g_menu, "Lamps: ON", (void*)M_ON, 0);
    g_mi_off = XPLMAppendMenuItem(g_menu, "Lamps: OFF", (void*)M_OFF, 0);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Settings and presets...", (void*)M_SETTINGS, 0);
    load_prefs();
    load_winstate();
    g_cmd_toggle = XPLMCreateCommand("lumengrid/toggle", "LumenGrid: lamps on/off");
    g_cmd_fade = XPLMCreateCommand("lumengrid/fade_low_toggle", "LumenGrid: fade near the ground on/off");
    XPLMRegisterCommandHandler(g_cmd_toggle, cmd_cb, 1, nullptr);
    XPLMRegisterCommandHandler(g_cmd_fade, cmd_cb, 1, nullptr);
    g_cmd_settings = XPLMCreateCommand("lumengrid/settings", "LumenGrid: open settings");
    XPLMRegisterCommandHandler(g_cmd_settings, cmd_cb, 1, nullptr);
    g_cmd_reload = XPLMCreateCommand("lumengrid/reload_settings", "LumenGrid: reload LumenGrid_prefs.txt");
    XPLMRegisterCommandHandler(g_cmd_reload, cmd_cb, 1, nullptr);
    XPLMAppendMenuItem(g_menu, "Reload settings file", (void*)M_RELOAD, 0);
    XPLMAppendMenuItem(g_menu, "Make bug report", (void*)M_REPORT, 0);
    struct { XPLMCommandRef* ref; const char* name; const char* desc; } extra[] = {
        {&g_cmd_bright_up, "lumengrid/brightness_up", "LumenGrid: brighter (+10 %)"},
        {&g_cmd_bright_down, "lumengrid/brightness_down", "LumenGrid: dimmer (-10 %)"},
        {&g_cmd_next_preset, "lumengrid/next_preset", "LumenGrid: load the next preset"},
        {&g_cmd_prev_preset, "lumengrid/previous_preset", "LumenGrid: load the previous preset"},
        {&g_cmd_report, "lumengrid/bug_report", "LumenGrid: make a bug report file"},
        // Testing tools, not in the menu (1.2): bind them to a key or run them from X-Plane's command search.
        {&g_cmd_bench, "lumengrid/benchmark", "LumenGrid: run the benchmark (75 s, hands off)"},
        {&g_cmd_suite, "lumengrid/benchmark_suite", "LumenGrid: run or stop the benchmark suite (10 scenes, ~80 min, hands off)"},
    };
    for (auto& c : extra) {
        *c.ref = XPLMCreateCommand(c.name, c.desc);
        XPLMRegisterCommandHandler(*c.ref, cmd_cb, 1, nullptr);
    }
    XPLMAppendMenuSeparator(g_menu);
    g_mi_update = XPLMAppendMenuItem(g_menu, "Check for updates", (void*)M_UPDATE, 0);
    XPLMAppendMenuSeparator(g_menu);
    {
        char about[96];
        std::snprintf(about, sizeof about, "About LumenGrid %s", kVersion);
        XPLMAppendMenuItem(g_menu, about, (void*)M_ABOUT, 0);
    }
    XPLMCheckMenuItem(g_menu, g_mi_on, xplm_Menu_Checked);

    g_workers.emplace_back(worker_main, 0);
    g_workers.emplace_back(worker_main, 1);
    g_workers.emplace_back(worker_main, 2);
    if (g_update_check) start_update_check(false);
    log("stream: started - lamps stream in around the aircraft, nearest first");

    XPLMCreateFlightLoop_t fl{sizeof(XPLMCreateFlightLoop_t), xplm_FlightLoop_Phase_BeforeFlightModel, loop_cb, nullptr};
    g_loop = XPLMCreateFlightLoop(&fl);
    XPLMScheduleFlightLoop(g_loop, -1.0f, 1);
    return 1;
}

PLUGIN_API void XPluginStop() {
    if (g_suite.cam) XPLMDontControlCamera();
    g_suite = Suite{};
    destroy_windows();
    if (g_about) { XPLMDestroyWindow(g_about); g_about = nullptr; }
    if (g_sfb) { XPLMDestroyWindow(g_sfb); g_sfb = nullptr; }
    if (g_toast) { XPLMDestroyWindow(g_toast); g_toast = nullptr; }
    if (g_cmd_toggle) XPLMUnregisterCommandHandler(g_cmd_toggle, cmd_cb, 1, nullptr);
    if (g_cmd_fade) XPLMUnregisterCommandHandler(g_cmd_fade, cmd_cb, 1, nullptr);
    if (g_cmd_settings) XPLMUnregisterCommandHandler(g_cmd_settings, cmd_cb, 1, nullptr);
    if (g_cmd_reload) XPLMUnregisterCommandHandler(g_cmd_reload, cmd_cb, 1, nullptr);
    for (XPLMCommandRef c : {g_cmd_bright_up, g_cmd_bright_down, g_cmd_next_preset, g_cmd_prev_preset, g_cmd_report, g_cmd_bench, g_cmd_suite})
        if (c) XPLMUnregisterCommandHandler(c, cmd_cb, 1, nullptr);
    if (g_swin) { XPDestroyWidget(g_swin, 1); g_swin = nullptr; }
    {
        std::lock_guard<std::mutex> lk(g_mx);
        g_quit = true;
        g_jobs.clear();
    }
    g_cv.notify_all();
    if (g_upd_thread.joinable()) g_upd_thread.join();  // at most a few seconds (request timeouts)
    if (g_upd_win) { XPDestroyWidget(g_upd_win, 1); g_upd_win = nullptr; }
    for (auto& t : g_workers)
        if (t.joinable()) t.join();
    log_flush();
    if (!g_csv.empty()) dump_csv();
    end_dissolves();
    for (size_t i = 0; i < g_cells.size(); ++i) {
        Cell& c = g_cells[i];
        if (c.inst) XPLMDestroyInstance(c.inst);
        for (auto& o : c.obj)
            if (o) XPLMUnloadObject(o);
        c.alive = false;  // late load callbacks unload their object
    }
    if (g_loop) XPLMDestroyFlightLoop(g_loop);
    if (g_probe) XPLMDestroyProbe(g_probe);
    if (g_menu) XPLMDestroyMenu(g_menu);
    for (XPLMDataRef d : {dr_dusk_own, dr_night_own, dr_flicker_own, dr_glow_own[0], dr_glow_own[1], dr_glow_own[2], dr_glow_own[3], dr_off_own})
        if (d) XPLMUnregisterDataAccessor(d);
    plat::main_cpu_shutdown();
}

PLUGIN_API int XPluginEnable() { return 1; }
PLUGIN_API void XPluginDisable() { destroy_all_instances(); }
// Preload: when X-Plane has loaded the scenery for a new flight (or a move), it is still showing its loading
// screen. Building the lamps around the camera right there makes that screen last longer, but the flight
// starts with every lamp out to the horizon already in place. Gives up after kPreloadMaxS and lets the normal
// background streaming finish. Each pass is the same work the frame loop does, minus the time slicing.
constexpr double kPreloadMaxS = 25.0;  // hard limit, also inside a pass (1.1.1: 120 s, and one pass could run past it)
void preload() {
    g_preload_pending = false;
    if (qpc_us() - g_pre_t > 30e6) g_pre_redone = false;  // a new load, not the follow-up of the last one
    if (!g_on || !g_loop) return;
    double t0 = qpc_us();
    auto secs = [&] { return (qpc_us() - t0) / 1e6; };
    while (!g_scenery_ready && secs() < 30) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (!g_scenery_ready) { log("stream: preload skipped: scenery index not ready"); return; }
    g_sync_load = true;
    g_trail.clear();  // the camera was somewhere else
    g_been.push_back(Been{});
    tick_wide(t0);
    g_sync_deadline = t0 + kPreloadMaxS * 1e6;
    g_preload_cap_m = kPreloadNearM;  // near tiles only; the rest streams in the background after the flight starts
    g_ahead_ok = false;
    size_t loads0 = g_loads_done;
    int calm = 0, passes = 0;
    while (secs() < kPreloadMaxS) {
        ++passes;
        g_cx = XPLMGetDatad(dr_px); g_cy = XPLMGetDatad(dr_py); g_cz = XPLMGetDatad(dr_pz);
        XPLMLocalToWorld(g_cx, g_cy, g_cz, &g_cam_lat, &g_cam_lon, &g_cam_alt);
        check_origin();
        update_tiles();
        process_done();
        update_dusk();
        update_night_and_flicker();
        probe_tiles();
        size_t swaps0 = g_swaps;
        select_lamps();
        reap_cells();
        ++g_frame;
        bool busy = !g_load_reqs.empty() || g_swaps != swaps0;
        for (auto& [k, t] : g_tiles)  // only the near tiles the preload waits for
            if (t.state != T_READY && t.state != T_EMPTY && t.near_m <= g_preload_cap_m) { busy = true; break; }
        if (!busy)
            for (auto& c : g_cells)
                if (c.alive && !c.dying && std::find(std::begin(c.fstate), std::end(c.fstate), 1) != std::end(c.fstate)) { busy = true; break; }
        calm = busy ? 0 : calm + 1;
        if (calm >= 3) break;
        if (!busy || g_load_reqs.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    g_sync_load = false;
    g_sync_deadline = 1e300;
    g_preload_cap_m = 0;
    g_have_last = true;
    g_last_lat = g_cam_lat; g_last_lon = g_cam_lon;
    g_pre_lat = g_cam_lat; g_pre_lon = g_cam_lon; g_pre_t = qpc_us();
    size_t lv[kNumLevels] = {}, il[kNumLevels] = {};
    size_t held = held_lights(lv, il);
    log("stream: preload at %.3f %.3f, %.0f m: %s in %.1f s (%d passes): %zu tiles, %zu objects loaded, %zu lights shown", g_cam_lat, g_cam_lon, g_cam_alt, calm >= 3 ? "done" : "stopped at the time limit",
        secs(), passes, g_tiles.size(), g_loads_done - loads0, held);
}

PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int msg, void*) {
    if (msg == XPLM_MSG_ENTERED_VR || msg == XPLM_MSG_EXITING_VR) { g_vr_switch = true; return; }
    if (msg != XPLM_MSG_SCENERY_LOADED) return;
    g_scenery_msg_t = qpc_us();
    g_await_idle_t = g_scenery_msg_t;
    // Preload where the aircraft is. If X-Plane has not placed it yet (still at 0,0), do it on the first frame.
    double la, lo, al;
    XPLMLocalToWorld(XPLMGetDatad(dr_px), XPLMGetDatad(dr_py), XPLMGetDatad(dr_pz), &la, &lo, &al);
    if (std::abs(la) < 0.01 && std::abs(lo) < 0.01) { g_preload_pending = true; log("stream: preload waits for the aircraft to be placed"); return; }
    // X-Plane also sends this message when it loads the next scenery during a flight. Then the lights are
    // already streaming around the aircraft: a preload would only freeze the sim. Preload only for a new
    // flight or a move (aircraft over 20 km from where the camera was last frame).
    if (g_have_last) {
        double dn = (la - g_last_lat) * 110574.0, de = (lo - g_last_lon) * 111320.0 * std::cos(la * geo::kDeg);
        if (std::fabs(lo - g_last_lon) > 180) de = 1e9;
        if (dn * dn + de * de < 20000.0 * 20000.0) {
            log("stream: X-Plane loaded more scenery during the flight: no preload, lights keep streaming");
            return;
        }
    }
    preload();
}
