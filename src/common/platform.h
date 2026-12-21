// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Everything that differs between Windows, macOS and Linux, behind one small interface.
// Implementations: platform.cpp (#ifdef _WIN32 / __APPLE__ / Linux). No third-party code.
#include <string>
#include <vector>

namespace plat {

#ifdef _WIN32
constexpr const char* kSep = "\\";
#else
constexpr const char* kSep = "/";
#endif

double now_us();  // monotonic clock, microseconds

void make_dir(const std::string& dir);  // one level; fine if it exists
struct DirEntry {
    std::string name;
    bool is_dir;
};
std::vector<DirEntry> list_dir(const std::string& dir);  // without "." and ".."
void delete_file(const std::string& path);
// Moves `from` over `to` in one step (the old file stays whole until the new one is in place).
bool replace_file(const std::string& from, const std::string& to);
void remove_dir(const std::string& dir);  // must be empty

void lower_thread_priority();  // for background workers

// CPU time used by the main (sim) thread. init and main_cpu_us are called on that thread.
void main_cpu_init();
double main_cpu_us();  // < 0 while not ready
// Memory of the whole X-Plane process, MB: resident (working set) and private (committed). 0 if unknown.
void process_mem_mb(double& resident, double& priv);
void main_cpu_shutdown();

bool clipboard_set(const std::string& text);
bool clipboard_get(std::string& out);

void open_external(const std::string& path_or_url);  // folder in the file browser, or URL in the web browser

// HTTPS GET; returns the body on status 200, "" otherwise. Blocks for at most a few seconds: call off the
// main thread.
std::string https_get(const char* host, const char* path, const char* user_agent);

}  // namespace plat
