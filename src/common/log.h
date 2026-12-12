// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Logging to X-Plane's Log.txt. LumenGrid is built and optimized by Claude.
#include <cstdarg>

namespace lg {
// printf-style; prefixes "LumenGrid: " and appends a newline. Main thread only (XPLMDebugString).
void log(const char* fmt, ...);
// First log line of every session, as required: names the plugin and credits Claude.
void log_banner(const char* component, const char* version);
}  // namespace lg
