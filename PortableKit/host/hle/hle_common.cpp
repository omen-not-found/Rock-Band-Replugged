#include "../profile.hpp"
#include "hle_common.hpp"

#include "psprecomp/common.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace portablekit {

std::string read_cstring(const psprecomp::GuestMemory &memory, std::uint32_t address, std::size_t max_length) {
    std::string text;
    if (address == 0u) return text;
    for (std::size_t i = 0; i < max_length; ++i) {
        const auto c = static_cast<char>(memory.load8(address + static_cast<std::uint32_t>(i)));
        if (c == '\0') break;
        text.push_back(c);
    }
    return text;
}

void write_cstring(psprecomp::GuestMemory &memory, std::uint32_t address, std::string_view text,
                   std::size_t capacity) {
    if (address == 0u || capacity == 0u) return;
    const std::size_t count = std::min(text.size(), capacity - 1u);
    for (std::size_t i = 0; i < count; ++i)
        memory.store8(address + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(text[i]));
    memory.store8(address + static_cast<std::uint32_t>(count), 0u);
}

void store64(psprecomp::GuestMemory &memory, std::uint32_t address, std::uint64_t value) {
    memory.store32(address, static_cast<std::uint32_t>(value));
    memory.store32(address + 4u, static_cast<std::uint32_t>(value >> 32u));
}

HleRegistrar::HleRegistrar(Runtime &runtime) : runtime_(runtime) {
    for (const auto &symbol : runtime.nids().all()) nids_by_name_[{symbol.library, symbol.name}] = symbol.nid;
}

namespace {

// <prefix>_TRACE_HLE_TIME: host time spent inside each HLE function, as an
// [hle-time] line once a second listing the costliest, in milliseconds per
// second of wall time and calls per second. A function that switches guest
// threads counts only its own work up to the switch.
struct HleTimer {
    struct Entry {
        std::string name;
        std::chrono::steady_clock::duration total{};
        std::uint64_t calls{};
    };
    std::vector<Entry> entries;
    std::chrono::steady_clock::time_point window_start = std::chrono::steady_clock::now();

    void report_if_due() {
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = now - window_start;
        if (elapsed < std::chrono::seconds(1)) return;
        const double seconds = std::chrono::duration<double>(elapsed).count();
        std::vector<const Entry *> order;
        double sum = 0.0;
        for (const Entry &entry : entries) {
            if (entry.calls == 0u) continue;
            order.push_back(&entry);
            sum += std::chrono::duration<double, std::milli>(entry.total).count();
        }
        std::sort(order.begin(), order.end(), [](const Entry *a, const Entry *b) { return a->total > b->total; });
        std::printf("[hle-time] %.1f ms/s total:", sum / seconds);
        for (std::size_t i = 0; i < std::min<std::size_t>(order.size(), 10u); ++i)
            std::printf(" %s %.2f (%.0f/s)", order[i]->name.c_str(),
                        std::chrono::duration<double, std::milli>(order[i]->total).count() / seconds,
                        static_cast<double>(order[i]->calls) / seconds);
        std::printf("\n");
        std::fflush(stdout);
        for (Entry &entry : entries) {
            entry.total = {};
            entry.calls = 0u;
        }
        window_start = now;
    }
};

bool trace_hle_time() {
    static const bool enabled = portablekit::env("TRACE_HLE_TIME") != nullptr;
    return enabled;
}

HleTimer &hle_timer() {
    static HleTimer timer;
    return timer;
}

HleFunction timed(std::string name, HleFunction function) {
    HleTimer &timer = hle_timer();
    const std::size_t index = timer.entries.size();
    timer.entries.push_back({std::move(name)});
    return [index, function = std::move(function)](Runtime &rt, AllegrexContext &ctx) {
        HleTimer &timer = hle_timer();
        const auto start = std::chrono::steady_clock::now();
        function(rt, ctx);
        HleTimer::Entry &entry = timer.entries[index];
        entry.total += std::chrono::steady_clock::now() - start;
        ++entry.calls;
        timer.report_if_due();
    };
}

} // namespace

bool HleRegistrar::try_add(std::string_view library, std::string_view name, HleFunction function) {
    const auto found = nids_by_name_.find({std::string(library), std::string(name)});
    if (found == nids_by_name_.end()) return false;
    if (trace_hle_time()) function = timed(std::string(name), std::move(function));
    bind(std::string(library), found->second, std::move(function));
    return true;
}

void HleRegistrar::bind(const std::string &library, std::uint32_t nid, HleFunction function) {
    bound_[{library, nid}] = function;
    runtime_.register_hle(library, nid, std::move(function));
}

void HleRegistrar::add(std::string_view library, std::string_view name, HleFunction function) {
    if (!try_add(library, name, std::move(function)))
        throw psprecomp::Error("Unknown HLE function " + std::string(library) + "::" + std::string(name) +
                               " (missing from configs/nids.csv)");
}

bool HleRegistrar::bound(const std::string &library, std::uint32_t nid) const {
    return bound_.contains({library, nid});
}

HleFunction HleRegistrar::bound_function(const std::string &library, std::uint32_t nid) const {
    const auto found = bound_.find({library, nid});
    return found != bound_.end() ? found->second : HleFunction{};
}

bool trace_sync() {
    static const bool enabled = portablekit::env("TRACE_SYNC") != nullptr;
    return enabled;
}

void log_sync(const std::string &message) {
    static std::uint64_t remaining = [] {
        const char *limit = portablekit::env("TRACE_SYNC_LIMIT");
        return limit != nullptr ? std::strtoull(limit, nullptr, 10) : 4000ull;
    }();
    if (remaining == 0u) return;
    --remaining;
    const Thread *thread = kernel().current_thread();
    std::cerr << "[sync] " << (thread != nullptr ? thread->name : "interrupt") << " " << message << "\n";
}

void log_once(const std::string &key, const std::string &message) {
    // Display lists can run on their own thread (GameProfile::ge_thread).
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    static std::unordered_set<std::string> seen;
    if (seen.insert(key).second) std::cerr << message << "\n";
}

} // namespace portablekit
