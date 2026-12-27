// The Switch (homebrew, libnx): what the program needs before and around
// main() on that system. Built only for it (cmake/PortableKit.cmake).
//
// - Networking, and the log: sent back over Wi-Fi when the program was started
//   with nxlink (`nxlink -s <program>.nro`), else written to log.txt next to
//   the .nro.
// - Environment variables: homebrew has none, so the lines NAME=value of
//   environment.txt next to the .nro are set before main() runs, which is how
//   a test run gets <PREFIX>_PERF=log and the like. No file, nothing set.
// - A .nro that carries files (romfs:/, tools/make_switch_kit.py): its
//   environment.txt is read first, the one on the SD card after it and winning.
//   One put straight into sdmc:/switch keeps its log in a folder of its own.
// - A watcher thread: it keeps the system's applet messages handled, so the
//   Home button works while the game runs without a renderer, and it ends the
//   program when the system asks it to close or, when environment.txt sets
//   SWITCH_SECONDS=<n>, after n seconds (every test run is bounded).
// - main(): runs the program (host/main.cpp's portablekit_main) on a thread
//   with a 64 MiB stack, the size the other systems give the main thread;
//   chained calls in the recompiled code nest deeply.
//
// - Crashes: written to the log with the address in the program, the registers
//   and the callers, before the system closes it.
// - SWITCH_SAFE_START=1: a run that crashes within its first 60 seconds (the
//   crash report was written; closing the game early is not a crash) makes
//   the next start leave out a part (first the
//   drawing thread and compressed textures, SWITCH_PLAIN_DRAWING=1; then the
//   threads' places and sound too), and add to log.txt instead of emptying it.
//
// userAppInit() runs before the C++ runtime's static constructors, so this
// file uses only C and libnx there: no iostreams, std::string or std::thread.

#include <arpa/inet.h>
#include <fcntl.h>
#include <switch.h>
#include <sys/stat.h>
#include <sys/iosupport.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

extern "C" char **__system_argv;
extern "C" int __system_argc;

int portablekit_main(int argc, char **argv);

namespace portablekit {
void set_bundled_resource_directory(std::filesystem::path directory);  // app_paths.hpp
}

namespace {

#if !defined(PORTABLEKIT_SWITCH_FOLDER)
#define PORTABLEKIT_SWITCH_FOLDER "portablekit"
#endif

char g_directory[768] = "sdmc:/switch/" PORTABLEKIT_SWITCH_FOLDER;
unsigned g_seconds = 0;
volatile bool g_stop = false;
Thread g_watcher;
bool g_watcher_running = false;
bool g_carries_files = false;

// The folder holding the .nro, from argv[0]; sdmc:/switch/<output name> when
// argv[0] is not a path on the SD card (an emulator may pass none).
void find_program_directory() {
    if (__system_argc < 1 || __system_argv == nullptr || __system_argv[0] == nullptr) return;
    const char *self = __system_argv[0];
    if (std::strncmp(self, "sdmc:/", 6) != 0) return;
    const char *slash = std::strrchr(self, '/');
    if (slash == nullptr) return;
    const std::size_t length = static_cast<std::size_t>(slash - self);
    if (length == 0 || length >= sizeof(g_directory)) return;
    std::memcpy(g_directory, self, length);
    g_directory[length] = '\0';
}

// The files inside the .nro, if it has any.
void open_carried_files() {
    struct stat info {};
    if (R_FAILED(romfsInit())) return;
    if (stat("romfs:/environment.txt", &info) != 0) {
        romfsExit();
        return;
    }
    g_carries_files = true;
    if (std::strcmp(g_directory, "sdmc:/switch") != 0 && std::strcmp(g_directory, "sdmc:") != 0) return;
    std::snprintf(g_directory, sizeof(g_directory), "sdmc:/switch/%s", PORTABLEKIT_SWITCH_FOLDER);
    mkdir(g_directory, 0777);
}

void path_in_directory(char *out, std::size_t size, const char *name) {
    std::snprintf(out, size, "%s/%s", g_directory, name);
}

void read_environment_file(const char *path) {
    std::FILE *in = std::fopen(path, "r");
    if (in == nullptr) return;
    char line[1024];
    while (std::fgets(line, sizeof(line), in) != nullptr) {
        std::size_t length = std::strlen(line);
        while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r')) line[--length] = '\0';
        if (length == 0 || line[0] == '#') continue;
        char *equals = std::strchr(line, '=');
        if (equals == nullptr || equals == line) continue;
        *equals = '\0';
        if (std::strcmp(line, "SWITCH_SECONDS") == 0) g_seconds = static_cast<unsigned>(std::strtoul(equals + 1, nullptr, 10));
        else setenv(line, equals + 1, 1);
    }
    std::fclose(in);
}

// SWITCH_SAFE_START's count of starts that crashed in a row. The crash report
// writes the file. It used to be written at every start and removed after a
// minute, so closing the game from the Home menu early counted as a crash and
// took the compressed textures, then the sound, away.
unsigned g_failed_starts = 0;

bool g_count_crashes = false;
char g_crashed_path[800];

void read_failed_starts() {
    path_in_directory(g_crashed_path, sizeof(g_crashed_path), "crashed.txt");
    if (std::FILE *in = std::fopen(g_crashed_path, "r"); in != nullptr) {
        if (std::fscanf(in, "%u", &g_failed_starts) != 1) g_failed_starts = 1;
        std::fclose(in);
    }
    // The file of the older rule.
    char old[800];
    path_in_directory(old, sizeof(old), "starting.txt");
    std::remove(old);
}

void begin_safe_start() {
    if (std::getenv("SWITCH_SAFE_START") == nullptr) return;
    g_count_crashes = true;
    if (g_failed_starts >= 1) setenv("SWITCH_PLAIN_DRAWING", "1", 1);
    if (g_failed_starts >= 2) setenv("SWITCH_ONE_CORE", "1", 1);
    if (g_failed_starts >= 2) setenv("SWITCH_NO_SOUND", "1", 1);
    if (g_failed_starts != 0)
        std::printf("[switch] the last %u starts crashed: one drawing thread, no compressed textures%s\n", g_failed_starts,
                    g_failed_starts >= 2 ? ", threads on one core, no sound" : "");
}

// Called from the crash report.
void count_crash() {
    if (!g_count_crashes) return;
    const int file = open(g_crashed_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file < 0) return;
    char text[16];
    const int length = std::snprintf(text, sizeof(text), "%u\n", g_failed_starts + 1u);
    write(file, text, static_cast<std::size_t>(length));
    fsync(file);
    close(file);
}

// This start lasted: a later crash is not the start's.
void end_safe_start() {
    g_count_crashes = false;
    std::remove(g_crashed_path);
}

// The log. Writing to the SD card takes milliseconds, so a line printed by a
// thread a frame waits for made that frame late. Everything printed goes to
// memory instead (a device of its own, "log:"), and a thread that nothing
// waits for writes it to log.txt four times a second. A crash and the exit
// write what is left. SWITCH_LOG_AT_ONCE=1 writes each line where it is printed.
constexpr std::size_t kLogRoom = 256u * 1024u;
char g_log_memory[2][kLogRoom];
std::size_t g_log_used = 0;
int g_log_half = 0;
int g_log_file = -1;
bool g_log_at_once = false;
Mutex g_log_lock;       // the half being filled
Mutex g_log_file_lock;  // the file, and the half being written
Thread g_log_thread;

// False when a lock stayed taken for a quarter of a second.
bool take_soon(Mutex *lock) {
    for (int i = 0; i < 50; ++i) {
        if (mutexTryLock(lock)) return true;
        svcSleepThread(5000000ll);
    }
    return false;
}

// `patient` false for a crash and the exit: the thread holding a lock may be
// the one that crashed, or may never run again.
void write_log(bool patient) {
    if (g_log_file < 0) return;
    if (patient) mutexLock(&g_log_file_lock);
    else if (!take_soon(&g_log_file_lock)) return;
    if (patient) mutexLock(&g_log_lock);
    else if (!take_soon(&g_log_lock)) return mutexUnlock(&g_log_file_lock);
    const char *text = g_log_memory[g_log_half];
    const std::size_t used = g_log_used;
    g_log_half ^= 1;
    g_log_used = 0;
    mutexUnlock(&g_log_lock);
    if (used != 0) write(g_log_file, text, used);
    mutexUnlock(&g_log_file_lock);
}

int log_open(struct _reent *, void *, const char *, int, int) { return 0; }
int log_close(struct _reent *, void *) { return 0; }
ssize_t log_write(struct _reent *, void *, const char *text, std::size_t bytes) {
    std::size_t done = 0;
    while (done < bytes) {
        mutexLock(&g_log_lock);
        const std::size_t part = bytes - done < kLogRoom - g_log_used ? bytes - done : kLogRoom - g_log_used;
        std::memcpy(g_log_memory[g_log_half] + g_log_used, text + done, part);
        g_log_used += part;
        mutexUnlock(&g_log_lock);
        done += part;
        if (done < bytes || g_log_at_once) write_log(true);
    }
    return static_cast<ssize_t>(bytes);
}

void write_log_loop(void *) {
    while (!g_stop) {
        svcSleepThread(250000000ll);
        write_log(true);
    }
}

void redirect_log() {
    char path[800];
    path_in_directory(path, sizeof(path), "log.txt");
    read_failed_starts();
    // Emptied first, then both streams append, so neither writes over the other.
    if (g_failed_starts == 0)
        if (std::FILE *empty = std::fopen(path, "w"); empty != nullptr) std::fclose(empty);
    // Unbuffered: what is printed reaches the log's memory at once, for a crash.
    g_log_file = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    static devoptab_t device{};
    device.name = "log";
    device.open_r = log_open;
    device.close_r = log_close;
    device.write_r = log_write;
    const char *target = g_log_file >= 0 && AddDevice(&device) >= 0 ? "log:/" : path;
    if (std::freopen(target, "a", stdout) != nullptr) std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (std::freopen(target, "a", stderr) != nullptr) std::setvbuf(stderr, nullptr, _IONBF, 0);
}

// Threads. libnx starts every C++ thread on the program's first core at the
// lowest priority (59), where it only runs while the game's own thread there
// waits: the display lists, the decoders and the texture loader all shared
// one core and two stood idle. __wrap_threadCreate lets them run on any core
// the program has, and place_thread() raises those a frame waits for.
// SWITCH_ONE_CORE=1 leaves libnx's choice alone.
bool one_core() {
    static const bool on = std::getenv("SWITCH_ONE_CORE") != nullptr;
    return on;
}

u64 allowed_cores() {
    static const u64 mask = [] {
        u64 value = 0;
        if (R_FAILED(svcGetInfo(&value, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) value = 1;
        return value & 7u;  // core 3 is the system's
    }();
    return mask;
}

void spread(Handle thread, int core) {
    const u64 mask = allowed_cores();
    if (one_core() || (mask & (1u << core)) == 0) return;
    const Result result = svcSetThreadCoreMask(thread, core, static_cast<u32>(mask));
    static bool told = false;
    if (R_FAILED(result) && !told) {
        told = true;
        std::printf("[switch] a thread could not be moved to core %d (0x%x)\n", core, static_cast<unsigned>(result));
    }
}

// SWITCH_CPU_MHZ=<n>: the CPU's speed while the program runs, instead of the
// 1020 MHz the system gives a game; 1785 is what the system itself uses while
// games load. SWITCH_CPU_FROM=<s> waits that many seconds first, so that one
// run measures both. Asked for again every second, as docking or waking the
// console sets it back, and given back at exit. Unset, nothing is touched.
u32 g_cpu_hz = 0;
u32 g_cpu_hz_before = 0;
bool g_cpu_open = false;
ClkrstSession g_cpu_clock;

void open_cpu_clock() {
    const Result opened = hosversionBefore(8, 0, 0) ? MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer) : clkrstInitialize();
    const Result session = R_SUCCEEDED(opened) ? clkrstOpenSession(&g_cpu_clock, PcvModuleId_CpuBus, 3) : opened;
    if (R_FAILED(session)) {
        std::printf("[switch] the CPU's speed cannot be read or set (0x%x)\n", static_cast<unsigned>(session));
        if (R_SUCCEEDED(opened)) clkrstExit();
        return;
    }
    g_cpu_open = true;
    clkrstGetClockRate(&g_cpu_clock, &g_cpu_hz_before);
    std::printf("[switch] CPU at %u MHz, cores 0x%x\n", g_cpu_hz_before / 1000000u, static_cast<unsigned>(allowed_cores()));
}

void hold_cpu_clock(u32 wanted_hz) {
    static bool refused = false;
    u32 now = 0;
    if (!g_cpu_open || refused || R_FAILED(clkrstGetClockRate(&g_cpu_clock, &now)) || now == wanted_hz) return;
    g_cpu_hz = wanted_hz;
    const Result result = clkrstSetClockRate(&g_cpu_clock, wanted_hz);
    clkrstGetClockRate(&g_cpu_clock, &now);
    std::printf("[switch] CPU set to %u MHz (0x%x)\n", now / 1000000u, static_cast<unsigned>(result));
    refused = R_FAILED(result);
}

// SWITCH_GPU_MHZ=<n>: the same for the GPU, 307 to 460, the speeds the system
// itself gives games in the hand. SWITCH_GPU_FROM=<s> starts later.
u32 g_gpu_hz = 0;
u32 g_gpu_hz_before = 0;
bool g_gpu_open = false;
ClkrstSession g_gpu_clock;

void open_gpu_clock() {
    if (!g_cpu_open || R_FAILED(clkrstOpenSession(&g_gpu_clock, PcvModuleId_GPU, 3))) return;
    g_gpu_open = true;
    clkrstGetClockRate(&g_gpu_clock, &g_gpu_hz_before);
    std::printf("[switch] GPU at %u MHz\n", g_gpu_hz_before / 1000000u);
}

void hold_gpu_clock(u32 wanted_hz) {
    static bool refused = false;
    u32 now = 0;
    if (!g_gpu_open || refused || R_FAILED(clkrstGetClockRate(&g_gpu_clock, &now)) || now >= wanted_hz) return;
    g_gpu_hz = wanted_hz;
    const Result result = clkrstSetClockRate(&g_gpu_clock, wanted_hz);
    clkrstGetClockRate(&g_gpu_clock, &now);
    std::printf("[switch] GPU set to %u MHz (0x%x)\n", now / 1000000u, static_cast<unsigned>(result));
    refused = R_FAILED(result) || now < wanted_hz;
}

// SWITCH_RAM_MHZ=1600: the memory's speed. A game in the hand gets 1331 MHz;
// 1600 is what the system itself uses in the dock and while games load.
u32 g_ram_hz = 0;
u32 g_ram_hz_before = 0;
bool g_ram_open = false;
ClkrstSession g_ram_clock;

void open_ram_clock() {
    if (!g_cpu_open || R_FAILED(clkrstOpenSession(&g_ram_clock, PcvModuleId_EMC, 3))) return;
    g_ram_open = true;
    clkrstGetClockRate(&g_ram_clock, &g_ram_hz_before);
    std::printf("[switch] RAM at %u MHz\n", g_ram_hz_before / 1000000u);
}

void hold_ram_clock() {
    constexpr u32 kDockedHz = 1600000000u;
    static bool refused = false;
    u32 now = 0;
    if (!g_ram_open || refused || R_FAILED(clkrstGetClockRate(&g_ram_clock, &now)) || now >= kDockedHz) return;
    g_ram_hz = kDockedHz;
    const Result result = clkrstSetClockRate(&g_ram_clock, kDockedHz);
    clkrstGetClockRate(&g_ram_clock, &now);
    std::printf("[switch] RAM set to %u MHz (0x%x)\n", now / 1000000u, static_cast<unsigned>(result));
    refused = R_FAILED(result) || now < kDockedHz;
}

void restore_cpu_clock() {
    if (g_ram_open) {
        g_ram_open = false;
        if (g_ram_hz != 0 && g_ram_hz_before != 0) clkrstSetClockRate(&g_ram_clock, g_ram_hz_before);
        clkrstCloseSession(&g_ram_clock);
    }
    if (g_gpu_open) {
        g_gpu_open = false;
        if (g_gpu_hz != 0 && g_gpu_hz_before != 0) clkrstSetClockRate(&g_gpu_clock, g_gpu_hz_before);
        clkrstCloseSession(&g_gpu_clock);
    }
    if (!g_cpu_open) return;
    g_cpu_open = false;
    if (g_cpu_hz != 0 && g_cpu_hz_before != 0) clkrstSetClockRate(&g_cpu_clock, g_cpu_hz_before);
    clkrstCloseSession(&g_cpu_clock);
    clkrstExit();
}

void watch(void *) {
    open_cpu_clock();
    open_gpu_clock();
    open_ram_clock();
    const char *ram_mhz = std::getenv("SWITCH_RAM_MHZ");
    const bool ram_fast = ram_mhz != nullptr && std::strtoul(ram_mhz, nullptr, 10) >= 1600u;
    const char *gpu_mhz = std::getenv("SWITCH_GPU_MHZ");
    const char *gpu_from = std::getenv("SWITCH_GPU_FROM");
    // 460.8 MHz is the exact speed; whole megahertz are asked for in the file.
    const u32 gpu_wanted = gpu_mhz != nullptr ? static_cast<u32>(std::strtoul(gpu_mhz, nullptr, 10)) : 0u;
    const u32 gpu_hz = gpu_wanted >= 460u ? 460800000u : gpu_wanted >= 384u ? 384000000u : gpu_wanted != 0u ? 307200000u : 0u;
    const u64 gpu_clock_from = armNsToTicks(gpu_from != nullptr ? std::strtoull(gpu_from, nullptr, 10) * 1000000000ull : 0ull);
    const char *mhz = std::getenv("SWITCH_CPU_MHZ");
    const char *from = std::getenv("SWITCH_CPU_FROM");
    const u32 wanted_hz = mhz != nullptr ? static_cast<u32>(std::strtoul(mhz, nullptr, 10)) * 1000000u : 0u;
    const u64 clock_from = armNsToTicks(from != nullptr ? std::strtoull(from, nullptr, 10) * 1000000000ull : 0ull);
    unsigned turn = 0;
    bool proven = std::getenv("SWITCH_SAFE_START") == nullptr;
    const u64 start = armGetSystemTick();
    const u64 limit = g_seconds == 0 ? 0 : armNsToTicks(static_cast<u64>(g_seconds) * 1000000000ull);
    bool asked_to_close = false;
    while (!g_stop) {
        if (!appletMainLoop()) {
            asked_to_close = true;
            break;
        }
        if (limit != 0 && armGetSystemTick() - start >= limit) break;
        if (!proven && armGetSystemTick() - start >= armNsToTicks(60000000000ull)) {
            proven = true;
            end_safe_start();
        }
        if (ram_fast && turn % 20u == 0u) hold_ram_clock();
        if (gpu_hz != 0 && turn % 20u == 0u && armGetSystemTick() - start >= gpu_clock_from) hold_gpu_clock(gpu_hz);
        if (turn++ % 20u == 0u && wanted_hz != 0 && armGetSystemTick() - start >= clock_from) {
            // 612 to 1785 MHz: the range the system itself uses.
            hold_cpu_clock(wanted_hz < 612000000u ? 612000000u : wanted_hz > 1785000000u ? 1785000000u : wanted_hz);
        }
        svcSleepThread(50000000ll);
    }
    if (g_stop) return;
    std::printf("[switch] %s; exiting\n", asked_to_close ? "the system asked the program to close" : "SWITCH_SECONDS reached");
    std::fflush(stdout);
    std::exit(0);
}

} // namespace

extern "C" void userAppInit() {
    find_program_directory();
    open_carried_files();
    // Without a log file nothing else would tell what went wrong, so it comes first.
    socketInitializeDefault();
    if (__nxlink_host.s_addr != 0) nxlinkStdio();
    else redirect_log();
    std::printf("[switch] started from %s\n", g_directory);
    if (g_carries_files) read_environment_file("romfs:/environment.txt");
    char environment[800];
    path_in_directory(environment, sizeof(environment), "environment.txt");
    read_environment_file(environment);
    g_log_at_once = std::getenv("SWITCH_LOG_AT_ONCE") != nullptr;
    // Above the threads a frame waits for: it only hands bytes to the system
    // and sleeps, and at a low priority a busy thread on its core could keep it
    // from ever running while others wait for its locks.
    if (g_log_file >= 0 && R_SUCCEEDED(threadCreate(&g_log_thread, write_log_loop, nullptr, nullptr, 0x4000, 0x2B, 2)) &&
        R_SUCCEEDED(threadStart(&g_log_thread))) {
    } else {
        g_log_at_once = true;
    }
    begin_safe_start();
    if (R_SUCCEEDED(threadCreate(&g_watcher, watch, nullptr, nullptr, 0x10000, 0x2C, -2)) &&
        R_SUCCEEDED(threadStart(&g_watcher)))
        g_watcher_running = true;
    else
        std::printf("[switch] the watcher thread did not start: the Home button may not respond\n");
}

// Every thread started, for freeze_threads().
static Handle g_threads[128];
static u32 g_thread_count = 0;

// The last step of leaving: threads that nobody joins (a decode, the game's
// own when the watcher ends the program) must not run on once the Homebrew
// Menu has taken the program's memory back. A handle closed since is refused.
static void freeze_threads() {
    const Handle self = threadGetCurHandle();
    const u32 count = __atomic_load_n(&g_thread_count, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < count && i < 128u; ++i)
        if (g_threads[i] != 0 && g_threads[i] != self) svcSetThreadActivity(g_threads[i], ThreadActivity_Paused);
}

extern "C" Result __real_threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack, size_t size, int prio, int core);
extern "C" Result __wrap_threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack, size_t size, int prio, int core) {
    const Result result = __real_threadCreate(t, entry, arg, stack, size, prio, core);
    if (R_SUCCEEDED(result)) {
        const u32 slot = __atomic_fetch_add(&g_thread_count, 1u, __ATOMIC_ACQ_REL);
        if (slot < 128u) g_threads[slot] = t->handle;
    }
    if (R_SUCCEEDED(result) && core == -2) spread(t->handle, prio == 0x3B && (allowed_cores() & 4u) != 0 ? 2 : 0);
    return result;
}

namespace portablekit {
enum class ThreadRole;
void place_thread(ThreadRole role) {
    if (one_core()) return;
    // The game's own thread is 0x2C on core 0. In ThreadRole's order.
    static const struct { int core; u32 priority; } kPlaces[] = {{1, 0x2C}, {2, 0x2D}, {2, 0x3B}, {2, 0x2C}};
    const auto &place = kPlaces[static_cast<int>(role)];
    spread(threadGetCurHandle(), place.core);
    svcSetThreadPriority(threadGetCurHandle(), place.priority);
}
} // namespace portablekit

// Called by libnx on the thread that crashed, on a stack of its own.
extern "C" {
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

void __libnx_exception_handler(ThreadExceptionDump *dump) {
    static char text[4096];
    // Where the program was loaded: its code is one piece from its first byte.
    MemoryInfo code{};
    u32 code_page = 0;
    svcQueryMemory(&code, &code_page, reinterpret_cast<u64>(&__libnx_exception_handler));
    const u64 base = code.addr;
    int used = std::snprintf(text, sizeof(text),
                             "\n[crash] kind 0x%x at program+0x%lx from program+0x%lx, address 0x%lx, esr 0x%x, sp 0x%lx\n",
                             dump->error_desc, dump->pc.x - base, dump->lr.x - base, dump->far.x, dump->esr, dump->sp.x);
    for (int i = 0; i < 29; ++i)
        used += std::snprintf(text + used, sizeof(text) - used, "x%d=%lx%c", i, dump->cpu_gprs[i].x, i % 6 == 5 ? '\n' : ' ');
    used += std::snprintf(text + used, sizeof(text) - used, "\n[crash] callers:");
    u64 frame = dump->fp.x;
    for (int i = 0; i < 24 && frame != 0 && (frame & 7u) == 0; ++i) {
        MemoryInfo info{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, frame)) || (info.perm & Perm_R) == 0 || frame + 16 > info.addr + info.size) break;
        const u64 *pair = reinterpret_cast<const u64 *>(frame);
        used += std::snprintf(text + used, sizeof(text) - used, " +0x%lx", pair[1] - base);
        if (pair[0] <= frame) break;
        frame = pair[0];
    }
    used += std::snprintf(text + used, sizeof(text) - used, "\n");
    if (g_log_file >= 0) {
        write_log(false);
        write(g_log_file, text, static_cast<std::size_t>(used));
        fsync(g_log_file);
    } else {
        write(fileno(stdout), text, static_cast<std::size_t>(used));
        fsync(fileno(stdout));
    }
    count_crash();
}
}

extern "C" void userAppExit() {
    end_safe_start();
    g_stop = true;
    if (g_watcher_running && threadGetCurHandle() != g_watcher.handle) {
        threadWaitForExit(&g_watcher);
        threadClose(&g_watcher);
    }
    restore_cpu_clock();
    socketExit();
    write_log(false);
    freeze_threads();
    if (g_log_file >= 0) close(g_log_file);
}

namespace {

struct MainCall {
    int argc;
    char **argv;
    int result;
};

void run_main(void *argument) {
    auto *call = static_cast<MainCall *>(argument);
    call->result = portablekit_main(call->argc, call->argv);
}

} // namespace

int main(int argc, char **argv) {
    constexpr std::size_t kStack = 64u * 1024u * 1024u;
    // An emulator may start the program with no arguments at all; the
    // program's own path is argv[0] everywhere else, so it gets one.
    static char self[800];
    static char *fallback_argv[] = {self, nullptr};
    if (argc < 1 || argv == nullptr || argv[0] == nullptr) {
        std::snprintf(self, sizeof(self), "%s/%s.nro", g_directory, PORTABLEKIT_SWITCH_FOLDER);
        argc = 1;
        argv = fallback_argv;
        // What the rest of the program reads for its own path (app_paths.cpp).
        __system_argc = argc;
        __system_argv = argv;
    }
    if (std::getenv("SWITCH_TEST_CRASH") != nullptr) {
        ThreadExceptionDump dump{};
        dump.pc.x = reinterpret_cast<u64>(&run_main);
        dump.lr.x = reinterpret_cast<u64>(__builtin_return_address(0));
        dump.fp.x = reinterpret_cast<u64>(__builtin_frame_address(0));
        __libnx_exception_handler(&dump);
    }
    if (g_carries_files) {
        std::printf("[switch] the game's files are inside the program\n");
        portablekit::set_bundled_resource_directory("romfs:");
    }
    MainCall call{argc, argv, 1};
    Thread thread;
    if (R_FAILED(threadCreate(&thread, run_main, &call, nullptr, kStack, 0x2C, -2)) || R_FAILED(threadStart(&thread))) {
        std::printf("[switch] no thread with a 64 MiB stack; running on the main thread\n");
        return portablekit_main(argc, argv);
    }
    threadWaitForExit(&thread);
    threadClose(&thread);
    std::printf("[switch] the program ended with exit code %d\n", call.result);
    std::fflush(stdout);
    return call.result;
}
