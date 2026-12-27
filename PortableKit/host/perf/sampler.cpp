#include "../profile.hpp"
#include "perf/sampler.hpp"

#if defined(_WIN32) && defined(_M_X64)

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "winmm.lib")

namespace portablekit::perf {
namespace {

// The frame the thread is in and its callers; <prefix>_TRACE_SAMPLE_DEPTH
// (2 to 16) walks further, for a call reached through layers of library code.
constexpr int kMaxDepth = 16;
int sample_depth() {
    static const int depth = [] {
        const char *text = portablekit::env("TRACE_SAMPLE_DEPTH");
        return text != nullptr ? std::clamp(std::atoi(text), 2, kMaxDepth) : 3;
    }();
    return depth;
}
using Stack = std::array<DWORD64, kMaxDepth>;

// Walks up to kDepth frames of a stopped thread with the unwind tables every
// x64 Windows function has. Only reads memory: the thread is suspended, and a
// heap lock it may hold must not be taken here.
Stack walk(CONTEXT context) {
    Stack stack{};
    for (int depth = 0; depth < sample_depth(); ++depth) {
        const DWORD64 pc = context.Rip;
        if (pc == 0u) break;
        stack[depth] = pc;
        DWORD64 image_base = 0u;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(pc, &image_base, nullptr);
        if (function == nullptr) {
            // A leaf function without unwind data: its return address is on top.
            context.Rip = *reinterpret_cast<const DWORD64 *>(context.Rsp);
            context.Rsp += 8u;
            continue;
        }
        void *handler_data = nullptr;
        DWORD64 establisher = 0u;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, pc, function, &context, &handler_data, &establisher, nullptr);
    }
    return stack;
}

class Sampler {
public:
    explicit Sampler(HANDLE target) : target_(target) {
        thread_ = std::thread([this] { run(); });
        thread_.detach();
    }

private:
    void run() {
        timeBeginPeriod(1u);
        HANDLE process = GetCurrentProcess();
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(process, nullptr, TRUE);
        DWORD last_report = GetTickCount();
        std::vector<Stack> samples;
        samples.reserve(6000u);
        for (;;) {
            Sleep(1u);
            if (SuspendThread(target_) == static_cast<DWORD>(-1)) return;
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            const bool got = GetThreadContext(target_, &context) != 0;
            Stack stack{};
            if (got) stack = walk(context);
            ResumeThread(target_);
            if (got) samples.push_back(stack);
            const DWORD now = GetTickCount();
            if (now - last_report >= 5000u) {
                report(process, samples);
                samples.clear();
                last_report = now;
            }
        }
    }

    const std::string &name(HANDLE process, DWORD64 address) {
        auto found = names_.find(address);
        if (found != names_.end()) return found->second;
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256] = {};
        auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 displacement = 0u;
        std::string text;
        if (SymFromAddr(process, address, &displacement, symbol)) {
            text = symbol->Name;
        } else {
            char hex[32];
            std::snprintf(hex, sizeof(hex), "0x%llx", static_cast<unsigned long long>(address));
            text = hex;
        }
        return names_.emplace(address, std::move(text)).first->second;
    }

    void report(HANDLE process, const std::vector<Stack> &samples) {
        if (samples.empty()) return;
        std::unordered_map<std::string, int> self;
        std::unordered_map<std::string, int> caller;
        for (const Stack &stack : samples) {
            const std::string &leaf = name(process, stack[0]);
            ++self[leaf];
            for (int depth = 1; depth < sample_depth(); ++depth) {
                if (stack[depth] == 0u) break;
                const std::string &above = name(process, stack[depth]);
                if (above != leaf) ++caller[above];
            }
        }
        print("self", self, samples.size());
        print("caller", caller, samples.size());
        // <prefix>_TRACE_SAMPLE_LINES: where inside generated code the thread
        // was, as source file and line (with /Zi line information), so a hot
        // spot inside one large generated unit can be traced to the guest
        // code (the nearest L_<address> label above the line).
        static const bool lines = portablekit::env("TRACE_SAMPLE_LINES") != nullptr;
        if (lines) {
            std::unordered_map<std::string, int> at;
            for (const Stack &stack : samples) {
                if (!name(process, stack[0]).starts_with("psprecomp::recomp_unit_")) continue;
                ++at[line(process, stack[0])];
            }
            print("line", at, samples.size(), 40u);
            // The same for the host's own code, wherever the thread was.
            std::unordered_map<std::string, int> host;
            for (const Stack &stack : samples)
                if (!name(process, stack[0]).starts_with("psprecomp::recomp_unit_")) ++host[line(process, stack[0])];
            print("host line", host, samples.size(), 400u);
        }
        std::fflush(stdout);
    }

    const std::string &line(HANDLE process, DWORD64 address) {
        auto found = lines_.find(address);
        if (found != lines_.end()) return found->second;
        IMAGEHLP_LINE64 info{};
        info.SizeOfStruct = sizeof(info);
        DWORD displacement = 0u;
        std::string text = "?";
        if (SymGetLineFromAddr64(process, address, &displacement, &info) && info.FileName != nullptr) {
            std::string file = info.FileName;
            const std::size_t slash = file.find_last_of("\\/");
            if (slash != std::string::npos) file = file.substr(slash + 1u);
            text = file + ":" + std::to_string(info.LineNumber);
        }
        return lines_.emplace(address, std::move(text)).first->second;
    }

    static void print(const char *kind, const std::unordered_map<std::string, int> &counts, std::size_t total,
                      std::size_t limit = 20u) {
        std::vector<std::pair<std::string, int>> order(counts.begin(), counts.end());
        std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
        std::printf("[sample] %s of %zu samples:", kind, total);
        for (std::size_t i = 0; i < std::min<std::size_t>(order.size(), limit); ++i)
            std::printf(" %s %.1f%%", order[i].first.c_str(), 100.0 * order[i].second / static_cast<double>(total));
        std::printf("\n");
    }

    HANDLE target_;
    std::thread thread_;
    std::unordered_map<DWORD64, std::string> names_;
    std::unordered_map<DWORD64, std::string> lines_;
};

} // namespace

void start_sampler_for_this_thread(const char *which) {
    static std::atomic<bool> started{false};
    const char *wanted = portablekit::env("TRACE_SAMPLE");
    if (wanted == nullptr || (*which != 0 ? std::strcmp(wanted, which) != 0 : std::strcmp(wanted, "ge") == 0 || std::strcmp(wanted, "draw") == 0) || started.exchange(true)) return;
    HANDLE target = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &target,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0u)) {
        std::printf("[sample] cannot open the thread to sample\n");
        return;
    }
    static Sampler sampler(target);
    std::printf("[sample] sampling the %s thread every millisecond\n", *which == 0 ? "emulation" : which);
}

} // namespace portablekit::perf

#elif defined(__SWITCH__)

// On the Switch <prefix>_TRACE_SAMPLE=1 looks at all three threads a frame
// needs, one after another, every five milliseconds: once a second a [pc] line
// for each gives the places as offsets into the program, function and caller
// ("1a2b3c<4d5e6f"), to be named afterwards from the .elf (addr2line).
#include <switch.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

namespace portablekit::perf {
namespace {

struct Sampled {
    std::atomic<Handle> handle{0};
    const char *name;
    std::string line;
};
Sampled g_sampled[3] = {{0, "game", {}}, {0, "ge", {}}, {0, "draw", {}}};

void sample_loop(void *) {
    MemoryInfo code{};
    u32 page = 0;
    svcQueryMemory(&code, &page, reinterpret_cast<u64>(&sample_loop));
    const u64 base = code.addr, end = code.addr + code.size;
    for (unsigned turn = 0;; ++turn) {
        svcSleepThread(5000000ll);
        Sampled &one = g_sampled[turn % 3u];
        if (const Handle thread = one.handle.load(); thread != 0) {
            // Nothing between the two calls may need a lock: the thread that
            // stands still may hold it.
            ThreadContext context;
            Result got = 1;
            if (R_SUCCEEDED(svcSetThreadActivity(thread, ThreadActivity_Paused))) {
                got = svcGetThreadContext3(&context, thread);
                svcSetThreadActivity(thread, ThreadActivity_Runnable);
            }
            if (R_SUCCEEDED(got)) {
                const auto place = [&](u64 at) { return at >= base && at < end ? at - base : 0ull; };
                char text[40];
                std::snprintf(text, sizeof(text), " %llx<%llx", static_cast<unsigned long long>(place(context.pc.x)),
                              static_cast<unsigned long long>(place(context.lr)));
                one.line += text;
            }
        }
        if (turn % 200u >= 197u && !one.line.empty()) {
            std::printf("[pc] %s%s\n", one.name, one.line.c_str());
            one.line.clear();
        }
    }
}

} // namespace

void start_sampler_for_this_thread(const char *which) {
    static const bool on = portablekit::env("TRACE_SAMPLE") != nullptr;
    if (!on) return;
    Sampled &mine = g_sampled[std::strcmp(which, "ge") == 0 ? 1 : std::strcmp(which, "draw") == 0 ? 2 : 0];
    if (mine.handle.load() != 0) return;
    mine.handle = threadGetCurHandle();
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    static Thread thread;
    if (R_FAILED(threadCreate(&thread, sample_loop, nullptr, nullptr, 0x8000, 0x2B, 2)) || R_FAILED(threadStart(&thread)))
        std::printf("[pc] the sampler did not start\n");
}

} // namespace portablekit::perf

#else

namespace portablekit::perf {
void start_sampler_for_this_thread(const char *) {}
} // namespace portablekit::perf

#endif
