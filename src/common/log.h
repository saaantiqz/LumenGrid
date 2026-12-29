// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Logging to X-Plane's Log.txt. LumenGrid is built and optimized by Claude.
#include <cstdarg>

namespace lg {
// printf-style; prefixes "LumenGrid: " and appends a newline. X-Plane is only called from its main thread: what other threads
// log is kept until the main thread logs something itself or calls log_flush.
void log(const char* fmt, ...);
void log_main_thread();  // the caller is it (first thing in XPluginStart)
void log_flush();        // main thread only
// First log line of every session, as required: names the plugin and credits Claude.
void log_banner(const char* component, const char* version);
}  // namespace lg
