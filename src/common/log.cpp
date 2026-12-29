// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "common/log.h"

#include <XPLMUtilities.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lg {

static std::thread::id g_main;
static std::mutex g_mx;
static std::vector<std::string> g_kept;
static std::atomic<bool> g_any{false};

void log_main_thread() { g_main = std::this_thread::get_id(); }

void log_flush() {
    if (!g_any) return;
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        lines.swap(g_kept);
        g_any = false;
    }
    for (const std::string& l : lines) XPLMDebugString(l.c_str());
}

void log(const char* fmt, ...) {
    char buf[1024];
    int n = std::snprintf(buf, sizeof buf, "LumenGrid: ");
    va_list ap;
    va_start(ap, fmt);
    int m = std::vsnprintf(buf + n, sizeof buf - n - 2, fmt, ap);
    va_end(ap);
    size_t len = (m < 0) ? (size_t)n : (size_t)n + ((size_t)m < sizeof buf - n - 2 ? (size_t)m : sizeof buf - n - 3);
    buf[len] = '\n';
    buf[len + 1] = 0;
    if (g_main != std::thread::id() && std::this_thread::get_id() != g_main) {
        std::lock_guard<std::mutex> lk(g_mx);
        g_kept.emplace_back(buf);
        g_any = true;
        return;
    }
    log_flush();
    XPLMDebugString(buf);
}

void log_banner(const char* component, const char* version) {
    log("%s %s - built and optimized by Claude (Anthropic).", component, version);
}

}  // namespace lg
