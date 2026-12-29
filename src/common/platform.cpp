// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "common/platform.h"

#include <cstdio>
#include <cstring>

#ifdef _WIN32
// ================================================================================================== Windows
#include <windows.h>
#include <psapi.h>
#include <intrin.h>
#include <shellapi.h>
#include <winhttp.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "winhttp.lib")


namespace plat {

double now_us() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}

double screen_scale() { return 1; }

void make_dir(const std::string& dir) { CreateDirectoryA(dir.c_str(), nullptr); }
std::vector<DirEntry> list_dir(const std::string& dir) {
    std::vector<DirEntry> out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (std::strcmp(fd.cFileName, ".") && std::strcmp(fd.cFileName, ".."))
            out.push_back({fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return out;
}
void delete_file(const std::string& path) { DeleteFileA(path.c_str()); }
bool replace_file(const std::string& from, const std::string& to) {
    return MoveFileExA(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
void remove_dir(const std::string& dir) { RemoveDirectoryA(dir.c_str()); }

namespace {
std::wstring wide_part(const std::string& s) {  // UTF-8; anything else is Windows' code page (X-Plane's folder may come that way)
    if (s.empty()) return L"";
    UINT cp = CP_UTF8;
    int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) { cp = CP_ACP; n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0); }
    std::wstring w((size_t)std::max(0, n), L'\0');
    if (n > 0) MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::wstring wide(const std::string& path) {  // folder and name on their own: they may be written differently
    const size_t p = path.find_last_of("\\/");
    return p == std::string::npos ? wide_part(path) : wide_part(path.substr(0, p + 1)) + wide_part(path.substr(p + 1));
}
std::string narrow(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s((size_t)std::max(1, n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    s.resize(std::strlen(s.c_str()));
    return s;
}
}  // namespace
std::vector<DirEntry> list_dir_u8(const std::string& dir) {
    std::vector<DirEntry> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((wide(dir) + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (std::wcscmp(fd.cFileName, L".") && std::wcscmp(fd.cFileName, L".."))
            out.push_back({narrow(fd.cFileName), (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}
std::FILE* open_file(const std::string& path, const char* mode) { return _wfopen(wide(path).c_str(), wide_part(mode).c_str()); }
bool replace_file_u8(const std::string& from, const std::string& to) {
    return MoveFileExW(wide(from).c_str(), wide(to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
void delete_file_u8(const std::string& path) { DeleteFileW(wide(path).c_str()); }

void lower_thread_priority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

// Main-thread CPU time from its cycle count; cycles per second measured once against the clock.
namespace {
HANDLE g_main = nullptr;
double g_tsc_hz = 0, g_tsc_t0 = 0;
unsigned long long g_tsc_c0 = 0;
}  // namespace
void main_cpu_init() {
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main, 0, FALSE, DUPLICATE_SAME_ACCESS);
    g_tsc_hz = 0;
    g_tsc_t0 = now_us();
    g_tsc_c0 = __rdtsc();
}
double main_cpu_us() {
    if (!g_main) return -1;
    if (g_tsc_hz <= 0) {
        const double s = (now_us() - g_tsc_t0) / 1e6;
        if (s < 0.2) return -1;
        g_tsc_hz = (double)(__rdtsc() - g_tsc_c0) / s;
    }
    const double hz = g_tsc_hz;
    ULONG64 cyc = 0;
    QueryThreadCycleTime(g_main, &cyc);
    return (double)cyc / hz * 1e6;
}
void main_cpu_shutdown() {
    if (g_main) CloseHandle(g_main);
    g_main = nullptr;
}
void process_mem_mb(double& resident, double& priv) {
    PROCESS_MEMORY_COUNTERS_EX pm{};
    pm.cb = sizeof pm;
    resident = priv = 0;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm)) {
        resident = pm.WorkingSetSize / 1048576.0;
        priv = pm.PrivateUsage / 1048576.0;
    }
}

bool clipboard_set(const std::string& text) {
    const std::wstring w = wide_part(text);
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t))) {
        if (void* p = GlobalLock(m)) {
            std::memcpy(p, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(m);
            ok = SetClipboardData(CF_UNICODETEXT, m) != nullptr;
        }
        if (!ok) GlobalFree(m);
    }
    CloseClipboard();
    return ok;
}
bool clipboard_get(std::string& out) {
    if (!OpenClipboard(nullptr)) return false;
    bool ok = false;
    if (HANDLE m = GetClipboardData(CF_UNICODETEXT)) {  // Windows also makes this from plain text
        if (const wchar_t* p = (const wchar_t*)GlobalLock(m)) {
            out = narrow(std::wstring(p, wcsnlen(p, 8192)).c_str());
            ok = true;
            GlobalUnlock(m);
        }
    }
    CloseClipboard();
    return ok;
}
void open_external(const std::string& what) { ShellExecuteA(nullptr, "open", what.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

std::string https_get(const char* host, const char* path, const char* user_agent) {
    auto wide = [](const char* s) { return std::wstring(s, s + std::strlen(s)); };  // ASCII only
    std::string body;
    HINTERNET ses = WinHttpOpen(wide(user_agent).c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return "";
    WinHttpSetTimeouts(ses, 4000, 4000, 4000, 4000);
    HINTERNET con = WinHttpConnect(ses, wide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", wide(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                        : nullptr;
    if (req && WinHttpSendRequest(req, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            char buf[4096];
            DWORD got = 0;
            while (body.size() < 256 * 1024 && WinHttpReadData(req, buf, sizeof buf, &got) && got) body.append(buf, got);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return body;
}

}  // namespace plat

#else
// ================================================================================================== macOS / Linux
#include <dirent.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <CoreGraphics/CoreGraphics.h>
#include <mach/mach.h>
#include <pthread.h>
#include <sys/qos.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#endif

extern char** environ;

namespace plat {

double now_us() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

#if defined(__APPLE__) && !defined(LG_TEST_SYSTEM)  // (the tests bring their own screen: one real pixel for each)
// The finest screen that is on: which one X-Plane's window is on can change, and too many lamps look the same, too few do not.
double screen_scale() {
    CGDirectDisplayID ids[16];
    uint32_t n = 0;
    double most = 0;
    if (CGGetActiveDisplayList(16, ids, &n) == kCGErrorSuccess)
        for (uint32_t i = 0; i < n; ++i)
            if (CGDisplayModeRef m = CGDisplayCopyDisplayMode(ids[i])) {
                const double told = (double)CGDisplayModeGetWidth(m), real = (double)CGDisplayModeGetPixelWidth(m);
                if (told > 0 && real / told > most) most = real / told;
                CGDisplayModeRelease(m);
            }
    return most >= 1 ? most : 2;  // it does not say: as for a Retina screen
}
#else
double screen_scale() { return 1; }
#endif

void make_dir(const std::string& dir) {
    std::string d = dir;
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    mkdir(d.c_str(), 0755);
}
std::vector<DirEntry> list_dir(const std::string& dir) {
    std::vector<DirEntry> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
        bool is_dir = e->d_type == DT_DIR;
        if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) {
            struct stat st;
            is_dir = stat((dir + "/" + e->d_name).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
        }
        out.push_back({e->d_name, is_dir});
    }
    closedir(d);
    return out;
}
void delete_file(const std::string& path) { unlink(path.c_str()); }
bool replace_file(const std::string& from, const std::string& to) { return rename(from.c_str(), to.c_str()) == 0; }
void remove_dir(const std::string& dir) { rmdir(dir.c_str()); }

// File names are UTF-8 already.
std::vector<DirEntry> list_dir_u8(const std::string& dir) { return list_dir(dir); }
std::FILE* open_file(const std::string& path, const char* mode) { return std::fopen(path.c_str(), mode); }
bool replace_file_u8(const std::string& from, const std::string& to) { return replace_file(from, to); }
void delete_file_u8(const std::string& path) { delete_file(path); }

void lower_thread_priority() {
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#else
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);  // per thread on Linux
#endif
}

void main_cpu_init() {}
double main_cpu_us() {
    timespec t;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0) return -1;
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}
void main_cpu_shutdown() {}
void process_mem_mb(double& resident, double& priv) {
    resident = priv = 0;
#ifdef __APPLE__
    mach_task_basic_info info;
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &n) == KERN_SUCCESS) resident = priv = info.resident_size / 1048576.0;
#else
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        long size = 0, res = 0;
        if (std::fscanf(f, "%ld %ld", &size, &res) == 2) {
            const double pg = (double)sysconf(_SC_PAGESIZE) / 1048576.0;
            resident = res * pg;
            priv = size * pg;
        }
        std::fclose(f);
    }
#endif
}

namespace {
// Runs a fixed command line (no user text in it) and returns what it printed; false if it failed.
bool run_read(const char* cmd, std::string& out, size_t limit) {
    FILE* p = popen(cmd, "r");
    if (!p) return false;
    char buf[4096];
    size_t n;
    out.clear();
    while ((n = std::fread(buf, 1, sizeof buf, p)) > 0 && out.size() < limit) out.append(buf, n);
    return pclose(p) == 0;
}
bool run_write(const char* cmd, const std::string& in) {
    FILE* p = popen(cmd, "w");
    if (!p) return false;
    std::fwrite(in.data(), 1, in.size(), p);
    return pclose(p) == 0;
}
}  // namespace

#ifdef __APPLE__
bool clipboard_set(const std::string& text) { return run_write("/usr/bin/pbcopy", text); }
bool clipboard_get(std::string& out) { return run_read("/usr/bin/pbpaste", out, 8192); }
#else
// Wayland first, then the two common X11 tools; whichever is installed.
bool clipboard_set(const std::string& text) {
    if (getenv("WAYLAND_DISPLAY") && run_write("wl-copy 2>/dev/null", text)) return true;
    return run_write("xclip -selection clipboard 2>/dev/null", text) || run_write("xsel -b -i 2>/dev/null", text);
}
bool clipboard_get(std::string& out) {
    if (getenv("WAYLAND_DISPLAY") && run_read("wl-paste -n 2>/dev/null", out, 8192)) return true;
    return run_read("xclip -selection clipboard -o 2>/dev/null", out, 8192) || run_read("xsel -b -o 2>/dev/null", out, 8192);
}
#endif

void open_external(const std::string& what) {
#ifdef __APPLE__
    const char* tool = "/usr/bin/open";
#else
    const char* tool = "xdg-open";
#endif
    // The shell starts it and ends at once: nothing to wait for here (some browsers only end when they are closed), and no
    // thread of ours that could still be running when the plugin goes.
    char* argv[] = {(char*)"sh", (char*)"-c", (char*)"\"$0\" \"$1\" >/dev/null 2>&1 &", (char*)tool, (char*)what.c_str(), nullptr};
    pid_t pid = 0;
    int st = 0;
    if (posix_spawn(&pid, "/bin/sh", nullptr, nullptr, argv, environ) == 0) waitpid(pid, &st, 0);
}

// The system's curl command (on every Mac; on nearly every Linux): no library to link or ship.
std::string https_get(const char* host, const char* path, const char* user_agent) {
#ifdef __APPLE__
    const char* curl = "/usr/bin/curl";
#else
    const char* curl = "curl";
#endif
    char cmd[512];
    std::snprintf(cmd, sizeof cmd, "%s -s -f -m 6 -A '%s' -H 'Accept: application/vnd.github+json' 'https://%s%s' 2>/dev/null", curl, user_agent,
                  host, path);
    std::string body;
    return run_read(cmd, body, 256 * 1024) ? body : std::string();
}

}  // namespace plat
#endif
