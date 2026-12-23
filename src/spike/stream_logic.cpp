// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "spike/stream_logic.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>

#include "spike/lamp_obj.h"

namespace lg::spike {

std::vector<std::pair<int, int>> tiles_within(double lat, double lon, double radius_m) {
    std::vector<std::pair<int, int>> out;
    double coslat = std::max(0.02, std::cos(std::min(89.0, std::fabs(lat)) * 0.017453292519943295));
    double dlat = radius_m / 110574.0, dlon = std::min(180.0, radius_m / (111320.0 * coslat));
    for (int la = (int)std::floor(lat - dlat); la <= (int)std::floor(lat + dlat); ++la)
        for (int lo = (int)std::floor(lon - dlon); lo <= (int)std::floor(lon + dlon); ++lo) {
            if (la < -90 || la > 89) continue;
            int w = ((lo + 180) % 360 + 360) % 360 - 180;
            if (tile_near_from(lat, lon, la, w) > radius_m) continue;
            if (std::find(out.begin(), out.end(), std::make_pair(la, w)) == out.end()) out.push_back({la, w});
        }
    return out;
}

std::string settings_to_text(const Settings& s, const std::string& name, bool machine) {
    char b[640];
    std::snprintf(b, sizeof b,
                  "LumenGrid preset: %s\nbrightness %.2f\nrange_km %d\ntraffic %.2f\nhouses %.2f\nextras %.2f\nmotorway %d\ncountry %d\nfade_low %d\n"
                  "lamp_color %.2f\nhigh_alt_dim %.2f\nlate_night %d\nquality %d\nmerge_boost %.2f\n",
                  name.c_str(), s.bright, s.range_km, s.opt.traffic, s.opt.houses, s.opt.extras, s.opt.motorway, s.opt.country, s.fade ? 1 : 0,
                  s.color, s.alt_dim, s.late_night ? 1 : 0, s.quality, s.merge_boost);
    std::string t = b;
    if (machine) t += "fps_target " + std::to_string(s.fps_target) + "\noff_near " + (s.off_near.empty() ? "-" : s.off_near) + "\n";
    return t;
}
// Tolerant reader: unknown or missing lines keep their defaults, values are clamped. Returns false when
// nothing in the text looks like LumenGrid settings.
bool settings_from_text(const std::string& text, Settings& out) {
    Settings s = out;
    int got = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? text.size() : e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 9, "off_near ") == 0 || line == "off_near") {
            s.off_near = off_near_text(parse_off_near(line.size() > 9 ? line.substr(9) : ""));
            ++got;
            continue;
        }
        char key[32];
        float v;
        if (std::sscanf(line.c_str(), " %31s %f", key, &v) != 2) continue;
        if (!std::isfinite(v)) continue;  // "nan", "inf": a broken or hand-edited file keeps the default
        std::string k = key;
        ++got;
        if (k == "brightness") s.bright = std::clamp(v, 0.25f, 2.0f);
        else if (k == "size") s.bright = v < 0.5f ? 0.5f : v < 1.5f ? 1.0f : 1.6f;  // 1.1.1 test builds: 0/1/2
        else if (k == "range_km") {
            int r = (int)std::lround(std::clamp(v, 0.0f, 100000.0f));
            s.range_km = r <= 0 || r >= kRangeMaxKm ? 0 : std::max(r, kRangeMinKm);  // the slider's range; its end is "horizon"
        }
        else if (k == "traffic") s.opt.traffic = std::clamp(v, 0.0f, 2.0f);
        else if (k == "houses") s.opt.houses = std::clamp(v, 0.0f, 2.0f);
        else if (k == "extras") s.opt.extras = std::clamp(v, 0.0f, 2.0f);
        else if (k == "motorway") s.opt.motorway = (int8_t)std::clamp((int)std::lround(v), -1, 1);
        else if (k == "country") s.opt.country = (int8_t)std::clamp((int)std::lround(v), -1, 1);
        else if (k == "fade_low") s.fade = v != 0;
        else if (k == "lamp_color") s.color = std::clamp(v, -1.0f, 1.0f);
        else if (k == "high_alt_dim") s.alt_dim = std::clamp(v, 0.0f, 0.7f);
        else if (k == "late_night") s.late_night = v != 0;
        else if (k == "quality") s.quality = std::clamp((int)std::lround(v), 0, 3);
        else if (k == "merge_boost") s.merge_boost = std::clamp(v, 0.0f, 0.6f);
        else if (k == "fps_target") s.fps_target = v < 15 ? 0 : (int)std::lround(std::min(v, 120.0f));
        else --got;
    }
    if (!got) return false;
    out = s;
    return true;
}

// ---- 1.2 features -------------------------------------------------------------------------------
void shift_color(float rgb[3], float shift) {
    shift = std::clamp(shift, -1.0f, 1.0f);
    if (shift == 0 || !std::isfinite(rgb[0] + rgb[1] + rgb[2])) return;
    const float* to = lamp_color(shift < 0 ? 0 : 2);  // HPS ~2050 K / LED 4000 K
    const float k = std::fabs(shift);
    float mx = 0;
    for (int c = 0; c < 3; ++c) { rgb[c] = rgb[c] * (1 - k) + to[c] * k; mx = std::max(mx, rgb[c]); }
    if (mx > 0) for (int c = 0; c < 3; ++c) rgb[c] /= mx;
}

int alt_dim_level(double alt_m, int cur) {
    static const double T[3] = {2000.0, 4500.0, 7000.0};
    constexpr double H = 250.0;
    int l = std::clamp(cur, 0, 3);
    if (!std::isfinite(alt_m)) return l;
    while (l < 3 && alt_m > T[l] + H) ++l;
    while (l > 0 && alt_m < T[l - 1] - H) --l;
    return l;
}

void bug_report_lines(const std::string& log, std::vector<std::string>& head, std::vector<std::string>& ours) {
    static const std::string kOurs = "LumenGrid:";
    auto starts = [](const std::string& l, const char* p) { return l.rfind(p, 0) == 0; };
    // X-Plane's own messages: "0:08:46.565 W/TEX: ..." (plugins that copy the time have no "letter/" after it).
    auto xplane = [](const std::string& l) {
        size_t i = 0;
        while (i < l.size() && (std::isdigit((unsigned char)l[i]) || l[i] == ':' || l[i] == '.')) ++i;
        return i >= 8 && i + 2 < l.size() && l[i] == ' ' && std::isupper((unsigned char)l[i + 1]) && l[i + 2] == '/';
    };
    bool top = true;
    for (size_t pos = 0; pos < log.size();) {
        size_t e = log.find('\n', pos);
        if (e == std::string::npos) e = log.size();
        std::string line = log.substr(pos, e - pos);
        pos = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t at = line.find(kOurs);
        if (at != std::string::npos || starts(line, "Fetching plugins") || starts(line, "Loaded:") || head.size() >= 60) top = false;
        if (top) head.push_back(line);
        else if (at != std::string::npos) ours.push_back(line.substr(at));
        else if (line.find("LumenGrid") != std::string::npos && (starts(line, "Loaded:") || starts(line, "Unloading plugin") || xplane(line)))
            ours.push_back(line);
    }
}

void hide_folder(std::string& text, std::string folder, const std::string& to) {
    auto norm = [](char c) { return c == '\\' ? '/' : (char)std::tolower((unsigned char)c); };
    while (!folder.empty() && (folder.back() == '/' || folder.back() == '\\')) folder.pop_back();
    if (folder.size() < 4) return;
    for (char& c : folder) c = norm(c);
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        size_t k = 0;
        while (k < folder.size() && i + k < text.size() && norm(text[i + k]) == folder[k]) ++k;
        const char next = i + k < text.size() ? text[i + k] : '\n';
        // Only the whole folder name: "C:/Users/Sam" is not part of "C:/Users/Samuel".
        if (k == folder.size() && !std::isalnum((unsigned char)next) && next != '_' && next != '-' && (unsigned char)next < 128) { out += to; i += k; }
        else out += text[i++];
    }
    text.swap(out);
}

void hide_emails(std::string& text) {
    auto part = [](char c) { return std::isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-' || c == '+' || c == '%' || (unsigned char)c >= 128; };
    for (size_t p = text.find('@'); p != std::string::npos; p = text.find('@', p)) {
        size_t a = p, b = p + 1;
        while (a > 0 && part(text[a - 1])) --a;
        while (b < text.size() && part(text[b])) ++b;
        const size_t dot = text.find('.', p + 1);
        if (a == p || dot == std::string::npos || dot <= p + 1 || dot + 1 >= b) { ++p; continue; }
        text.replace(a, b - a, "<email>");
        p = a + 7;
    }
}

bool FpsGuard::update(int target, double fps, double dt, double cur_km) {
    const double before = limit_km;
    if (target <= 0) {
        *this = FpsGuard{};
        return before != 0;
    }
    if (!std::isfinite(fps) || fps <= 0) {
        low_s = high_s = 0;
        return false;
    }
    if (fps < target - 1.0) {
        high_s = 0;
        hold_s = std::max(0.0, hold_s - 5 * dt);  // now and then a slow second: not back to the start
        low_s += dt;
        if (low_s >= 3.0) {  // a few seconds under the target
            low_s = hold_s = good_s = 0;
            if (prev_km > 0) {  // the last step up was too much: back to where it was
                limit_km = prev_km;
                prev_km = 0;
                wait_s = std::min(kGuardTryMaxS, wait_s * 2);
            } else {  // draw 20 % less far
                double from = limit_km > 0 ? limit_km : cur_km;
                limit_km = std::max(kGuardMinKm, std::floor(from * 0.8));
            }
        }
        return limit_km != before;
    }
    low_s = 0;
    high_s = fps > target * 1.15 + 2.0 ? high_s + dt : 0;
    hold_s += dt;
    up_s += dt;
    good_s += dt;
    if (up_s >= kGuardUndoS) prev_km = 0;
    if (good_s >= kGuardCalmS) wait_s = kGuardTryS;
    if (limit_km > 0 && (high_s >= 15.0 || hold_s >= wait_s)) {  // comfortably above, or holding the target: 15 % further again
        prev_km = limit_km;
        up_s = high_s = hold_s = 0;
        limit_km = std::floor(limit_km * 1.15);
        if (limit_km >= kRangeMaxKm) limit_km = 0;
    }
    return limit_km != before;
}

std::vector<OffNear> parse_off_near(const std::string& text) {
    std::vector<OffNear> out;
    std::string tok;
    auto flush = [&] {
        if (tok.empty()) return;
        std::string icao = tok, km;
        size_t c = tok.find(':');
        if (c != std::string::npos) { icao = tok.substr(0, c); km = tok.substr(c + 1); }
        bool ok = icao.size() >= 3 && icao.size() <= 7;
        for (char& ch : icao) {
            if (!std::isalnum((unsigned char)ch)) ok = false;
            ch = (char)std::toupper((unsigned char)ch);
        }
        float r = kOffNearKm;
        if (!km.empty()) {
            char* e = nullptr;
            double v = std::strtod(km.c_str(), &e);
            if (e && *e == 0 && std::isfinite(v)) r = (float)std::clamp(v, 1.0, 50.0);
        }
        if (ok && std::none_of(out.begin(), out.end(), [&](const OffNear& o) { return o.icao == icao; }) && out.size() < 64) out.push_back({icao, r});
        tok.clear();
    };
    for (char ch : text) {
        if (ch == ' ' || ch == ',' || ch == ';' || ch == '\t' || ch == '\r' || ch == '\n') flush();
        else tok += ch;
    }
    flush();
    return out;
}

std::string off_near_text(const std::vector<OffNear>& v) {
    std::string t;
    for (auto& o : v) {
        if (!t.empty()) t += ' ';
        t += o.icao;
        if (std::fabs(o.km - kOffNearKm) > 0.01f) {
            char b[16];
            std::snprintf(b, sizeof b, ":%g", std::round(o.km * 10) / 10);
            t += b;
        }
    }
    return t;
}

const char* quality_name(int q) {
    static const char* const n[] = {"Low", "Medium", "High", "Ultra"};
    return n[std::clamp(q, 0, 3)];
}

int radial_k(double ratio, int cur_k, int kmax) {
    int k = 1;
    while (k * 2 <= kmax && ratio >= k * 2) k *= 2;  // largest power of two not above the ratio
    if (cur_k > 1 && cur_k <= kmax && k != cur_k) {
        // Keep the current strip unless the ratio is well past it: up only at 1.25 x the next step, down only
        // below 0.8 x the current one.
        if (k > cur_k && ratio < cur_k * 2 * 1.25) k = cur_k;
        else if (k < cur_k && ratio >= cur_k * 0.8) k = cur_k;
    } else if (cur_k == 1 && k == 2 && ratio < 2.5) k = 1;
    return k;
}

int radial_sector(double ang, int cur) {
    const double step = 6.283185307179586 / kRadialSectors;
    double a = std::fmod(ang, 6.283185307179586);
    if (a < 0) a += 6.283185307179586;
    if (cur >= 0 && cur < kRadialSectors) {
        double d = std::fabs(a - sector_angle(cur));
        d = std::min(d, 6.283185307179586 - d);
        if (d <= 0.625 * step) return cur;
    }
    return std::min(kRadialSectors - 1, (int)(a / step));
}

}  // namespace lg::spike
