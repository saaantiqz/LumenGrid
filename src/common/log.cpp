// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "common/log.h"

#include <XPLMUtilities.h>

#include <cstdio>

namespace lg {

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
    XPLMDebugString(buf);
}

void log_banner(const char* component, const char* version) {
    log("%s %s - built and optimized by Claude (Anthropic).", component, version);
}

}  // namespace lg
