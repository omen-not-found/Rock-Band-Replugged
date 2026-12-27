// sceDisplay, sceCtrl, sceGe_user, sceAudio and sceSasCore. These keep guest
// timing and callbacks behaving like hardware (vblank-paced input reads, GE
// list completion callbacks, blocking audio output); the drawing and the
// mixing themselves live under gpu/ and audio/.
#include "../profile.hpp"
#include "../background_thread.hpp"
#include "hle_common.hpp"
#include "kernel/stall_watchdog.hpp"
#include "kernel/fast_loading.hpp"
#include "kernel/load_trace.hpp"

#include "overlays.hpp"

#include "audio/audio_sink.hpp"
#include "audio/sas_core.hpp"

#include "psprecomp/common.hpp"

#include "camera_probe.hpp"
#include "camera/camera_input.hpp"
#include "camera/camera_driver.hpp"
#include "input/bindings.hpp"
#include "settings/settings.hpp"
#include "gpu/ge_state.hpp"
#include "gpu/movie_screen.hpp"
#include "perf/frame_stats.hpp"
#include "perf/sampler.hpp"
#if defined(PORTABLEKIT_HAS_RENDERER)
#include "gpu/vulkan_renderer.hpp"
#include <SDL3/SDL.h>
#include "ui/ui.hpp"
#include "ui/layer.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace portablekit {
namespace {

// <prefix>_TRACE_PACING=N prints the calls that pace a game's frames -- the
// flip, the vblank waits, the controller reads and the vcount -- with the
// emulated time, the vblank count, how far into the vblank period the call
// came and the calling thread, N lines of them (3000 when N is not a
// number), from vblank <prefix>_TRACE_PACING_FROM on (0 by default). It is
// what a question like "how many vblanks does this game's frame take, and
// which call waits them" is answered with.
void trace_pacing(const char *call, std::int64_t value = -1) {
    static const long limit = [] {
        const char *text = portablekit::env("TRACE_PACING");
        if (text == nullptr) return 0L;
        const long n = std::strtol(text, nullptr, 10);
        return n > 1 ? n : 3000L;
    }();
    static const std::uint64_t from = [] {
        const char *text = portablekit::env("TRACE_PACING_FROM");
        return text != nullptr ? std::strtoull(text, nullptr, 10) : 0ull;
    }();
    static long lines = 0;
    if (lines >= limit || kernel().vblank_count() < from) return;
    ++lines;
    const std::uint64_t now = kernel().now_us();
    const Thread *thread = kernel().current_thread();
    std::printf("[pacing] %12.3f ms v%-7llu +%5llu us %-20s %s", static_cast<double>(now) / 1000.0,
                static_cast<unsigned long long>(kernel().vblank_count()),
                static_cast<unsigned long long>(now - kernel().last_vblank_us()),
                thread != nullptr ? thread->name.c_str() : "?", call);
    if (value >= 0) std::printf(" %lld", static_cast<long long>(value));
    std::printf("\n");
    if (lines == limit) std::fflush(stdout);
}

constexpr std::uint32_t kEdramBase = 0x04000000u;
constexpr std::uint32_t kEdramSize = 0x00200000u;
constexpr std::uint32_t kAudioSampleRate = 44'100u;

struct DisplayState {
    std::uint32_t mode{};
    std::uint32_t width{480u};
    std::uint32_t height{272u};
    std::uint32_t framebuffer{};
    std::uint32_t buffer_width{};
    std::uint32_t pixel_format{};
};

struct GeCallback {
    std::uint32_t signal_function{};
    std::uint32_t signal_argument{};
    std::uint32_t finish_function{};
    std::uint32_t finish_argument{};
};

struct GeList {
    std::uint32_t pc{};
    std::uint32_t stall{};
    std::int32_t callback{-1};
    bool done{};
};

struct AudioChannel {
    bool reserved{};
    std::uint32_t samples{};
    std::uint32_t format{};
    // Virtual time at which everything handed to this channel has finished
    // playing, and the host ring position its next frames are mixed at.
    std::uint64_t queued_until_us{};
    std::uint64_t cursor{};
};

struct MediaState {
    DisplayState display;
    std::uint32_t ctrl_cycle{};
    std::uint32_t ctrl_mode{};
    std::map<std::int32_t, GeCallback> ge_callbacks;
    std::int32_t next_ge_callback{};
    std::map<std::uint32_t, GeList> ge_lists;
    std::uint32_t next_ge_list{1u};
    // With <prefix>_GE_DEFER_LISTS, lists queued or advanced but not yet run,
    // in the order the GE would take them.
    std::vector<std::uint32_t> ge_pending;
    std::array<AudioChannel, 8> audio{};
    // The Output2 channel, reserved through sceAudioOutput2Reserve rather than
    // chosen by the guest. -1 when it has not been reserved.
    std::int32_t output2_channel{-1};
    gpu::GeState ge;
#if defined(PORTABLEKIT_HAS_RENDERER)
    std::unique_ptr<gpu::VulkanRenderer> renderer;
#endif
};

MediaState &media() {
    static MediaState state;
    return state;
}

// Runs a display list: the GE state machine produces draw calls for the
// renderer and raises the guest's signal/finish callbacks in interrupt context.
// A GE block transfer, row by row. A source in a framebuffer the renderer drew
// is written back to guest memory first: the game copies the last frame of a
// hunt this way and textures the quest reward screen's background from it.
void block_transfer(Runtime &rt, const gpu::BlockTransfer &transfer) {
    psprecomp::GuestMemory &memory = rt.memory();
#if defined(PORTABLEKIT_HAS_RENDERER)
    if (media().renderer && media().renderer->available())
        media().renderer->read_back_framebuffer(transfer.source, memory);
#endif
    const std::size_t row_bytes = static_cast<std::size_t>(transfer.width) * transfer.bytes_per_pixel;
    for (std::uint32_t row = 0; row < transfer.height; ++row) {
        const std::uint32_t from =
            transfer.source +
            ((transfer.source_y + row) * transfer.source_stride + transfer.source_x) * transfer.bytes_per_pixel;
        const std::uint32_t to = transfer.destination + ((transfer.destination_y + row) * transfer.destination_stride +
                                                          transfer.destination_x) *
                                                             transfer.bytes_per_pixel;
        const std::uint8_t *source = memory.raw_pointer(from, row_bytes);
        std::uint8_t *destination = memory.raw_pointer(to, row_bytes);
        if (source == nullptr || destination == nullptr) {
            log_once("ge-transfer-range", "[ge] block transfer outside guest memory skipped");
            return;
        }
        std::memmove(destination, source, row_bytes);
    }
#if defined(PORTABLEKIT_HAS_RENDERER)
    // Textures already looked up in this list may have changed.
    if (media().renderer && media().renderer->available()) media().renderer->begin_display_list();
#endif
}

void ge_overlap_ran(double ms);

#if defined(PORTABLEKIT_HAS_RENDERER)
// <prefix>_GE_PIPELINE=1 (the default on the Switch, whose cores are slow;
// 0 turns it off): the display list thread reads the lists and decodes the
// vertices, and a second thread carries out the draws, one after another in
// the lists' order. The first waits for the second (drain()) wherever what
// has been drawn can be seen: a block transfer, a signal or finish callback,
// the end of a list. So nothing outside a list can tell them apart.
class DrawPipe {
public:
    DrawPipe() : slots_(std::make_unique<gpu::DrawCall[]>(kSlots)), thread_([this] { loop(); }) {}
    ~DrawPipe() {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    DrawPipe(const DrawPipe &) = delete;
    DrawPipe &operator=(const DrawPipe &) = delete;

    static bool enabled() {
        static const bool on = [] {
            if (const char *text = portablekit::env("GE_PIPELINE"); text != nullptr) return std::strcmp(text, "0") != 0;
#if defined(__SWITCH__)
            return std::getenv("SWITCH_PLAIN_DRAWING") == nullptr;
#else
            return false;
#endif
        }();
        return on;
    }

    // Who draws; only while nothing is in the pipe.
    void begin(gpu::VulkanRenderer &renderer, psprecomp::GuestMemory &memory) {
        renderer_ = &renderer;
        memory_ = &memory;
    }
    // A free draw to fill, the same one until push().
    gpu::DrawCall &slot() {
        if (in_pipe() >= kSlots) wait_until(kSlots / 2u);
        return slots_[written_.load(std::memory_order_relaxed) % kSlots];
    }
    void push() {
        written_.store(written_.load(std::memory_order_relaxed) + 1u);
        if (worker_asleep_.load()) {
            { const std::lock_guard lock(mutex_); }
            wake_.notify_one();
        }
    }
    void drain() {
        if (in_pipe() != 0u) wait_until(0u);
    }

private:
    static constexpr std::uint64_t kSlots = 512u;
    // Looks this often before a thread sleeps: a sleep and a wake cost more
    // than the short waits between two draws.
    static constexpr int kLooks = 4000;

    [[nodiscard]] std::uint64_t in_pipe() const { return written_.load() - drawn_.load(); }
    static void pause() {
#if defined(__aarch64__) && !defined(_MSC_VER)
        asm volatile("yield");
#else
        std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
    }
    void wait_until(std::uint64_t left) {
        const perf::SplitScope split(perf::Split::PipeWait);
        for (int i = 0; i < kLooks; ++i) {
            if (in_pipe() <= left) return;
            pause();
        }
        std::unique_lock lock(mutex_);
        wanted_.store(left);
        lister_asleep_.store(true);
        room_.wait(lock, [&] { return in_pipe() <= left; });
        lister_asleep_.store(false);
    }
    void loop() {
        place_thread(ThreadRole::Rendering);
        perf::mark_ge_thread();
        perf::start_sampler_for_this_thread("draw");
        for (;;) {
            for (int i = 0; i < kLooks && in_pipe() == 0u; ++i) pause();
            if (in_pipe() == 0u) {
                std::unique_lock lock(mutex_);
                worker_asleep_.store(true);
                wake_.wait(lock, [&] { return stop_ || in_pipe() != 0u; });
                worker_asleep_.store(false);
                if (in_pipe() == 0u) return;
            }
            const gpu::DrawCall &call = slots_[drawn_.load(std::memory_order_relaxed) % kSlots];
            try {
                renderer_->prepare_draw(call, *memory_);
                renderer_->submit(call, *memory_);
            } catch (const std::exception &error) {
                log_once("ge-pipe-error", std::string("[ge] a draw failed: ") + error.what());
            }
            drawn_.store(drawn_.load(std::memory_order_relaxed) + 1u);
            if (lister_asleep_.load() && in_pipe() <= wanted_.load()) {
                { const std::lock_guard lock(mutex_); }
                room_.notify_one();
            }
        }
    }

    std::unique_ptr<gpu::DrawCall[]> slots_;
    gpu::VulkanRenderer *renderer_{};
    psprecomp::GuestMemory *memory_{};
    alignas(64) std::atomic<std::uint64_t> written_{0u};  // by the list thread
    alignas(64) std::atomic<std::uint64_t> drawn_{0u};    // by the drawing thread
    alignas(64) std::atomic<bool> worker_asleep_{false};
    std::atomic<bool> lister_asleep_{false};
    std::atomic<std::uint64_t> wanted_{0u};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable room_;
    bool stop_{};
    std::thread thread_;  // last: starts once the members above exist
};

// The list thread's, while display lists run on their own thread.
thread_local DrawPipe *draw_pipe = nullptr;
#endif

// The display lists and GE callbacks the game set up. With display lists on
// their own thread (GameProfile::ge_thread), the game's HLE calls and the
// list thread both reach them, always under this lock and never for long.
std::mutex &ge_lists_mutex() {
    static std::mutex mutex;
    return mutex;
}

// A GE signal or finish callback for the kernel to run. Raised on the list
// thread, it waits for the game's thread (ge_deliver_interrupts()): the
// kernel is the game's alone.
thread_local bool on_ge_thread = false;
std::mutex ge_interrupts_mutex;
std::vector<InterruptCall> ge_interrupts;
void raise_ge_interrupt(InterruptCall call) {
    if (!on_ge_thread) {
        kernel().queue_interrupt(std::move(call));
        return;
    }
    const std::lock_guard lock(ge_interrupts_mutex);
    ge_interrupts.push_back(std::move(call));
}
std::size_t ge_deliver_interrupts() {
    std::vector<InterruptCall> calls;
    {
        const std::lock_guard lock(ge_interrupts_mutex);
        calls.swap(ge_interrupts);
    }
    for (InterruptCall &call : calls) kernel().queue_interrupt(std::move(call));
    return calls.size();
}

// <prefix>_TRACE_FRAME_TIMELINE: what the game's thread and the display list
// thread do in two frames out of every 120, in milliseconds since the first
// one began: who waits for whom. queue: the game hands over a list; list and
// done: it is drawn; starved: every game thread waits, so the game waits for
// the lists; flip and flipped: the game shows a frame, first waiting for them.
struct FrameTimeline {
    bool on = portablekit::env("TRACE_FRAME_TIMELINE") != nullptr;
    std::mutex mutex;
    perf::Clock::time_point start{};
    std::string line;
    std::uint64_t flips{};
    void note(const char *what, int number = -1) {
        if (!on) return;
        const std::lock_guard lock(mutex);
        if (flips % 120u >= 2u) return;
        char text[64];
        const double at = std::chrono::duration<double, std::milli>(perf::Clock::now() - start).count();
        if (number >= 0) std::snprintf(text, sizeof(text), " %s%d %.1f", what, number, at);
        else std::snprintf(text, sizeof(text), " %s %.1f", what, at);
        line += text;
    }
    void end_frame() {
        if (!on) return;
        const std::lock_guard lock(mutex);
        ++flips;
        if (flips % 120u == 0u) start = perf::Clock::now();
        if (flips % 120u == 1u) line += " |";
        if (flips % 120u == 2u) {
            std::printf("[timeline] flip %llu:%s\n", static_cast<unsigned long long>(flips), line.c_str());
            std::fflush(stdout);
            line.clear();
        }
    }
};
FrameTimeline &timeline() {
    static FrameTimeline value;
    return value;
}

void run_ge_list(Runtime &rt, std::uint32_t id) {
    // A copy to run from: the game may queue more, or move a stall address,
    // while this one draws.
    GeList list;
    GeCallback callback{};
    bool has_callback = false;
    {
        const std::lock_guard lock(ge_lists_mutex());
        const auto found = media().ge_lists.find(id);
        if (found == media().ge_lists.end()) return;
        list = found->second;
        if (const auto cb = media().ge_callbacks.find(list.callback); cb != media().ge_callbacks.end()) {
            callback = cb->second;
            has_callback = true;
        }
    }
    const perf::Clock::time_point start = perf::Clock::now();
    timeline().note("list", static_cast<int>(id));

    media().ge.set_signal_sink([callback, has_callback](std::uint32_t signal, std::uint32_t pc) {
        if (!has_callback) return;
#if defined(PORTABLEKIT_HAS_RENDERER)
        if (draw_pipe != nullptr) draw_pipe->drain();
#endif
        const bool finish = (signal & 0x10000u) != 0u;
        const std::uint32_t function = finish ? callback.finish_function : callback.signal_function;
        if (function == 0u) return;
        InterruptCall call{};
        call.function = function;
        call.arguments = {signal & 0xFFFFu, finish ? callback.finish_argument : callback.signal_argument, pc, 0u};
        raise_ge_interrupt(std::move(call));
    });
#if defined(PORTABLEKIT_HAS_RENDERER)
    if (media().renderer && media().renderer->available()) {
        gpu::VulkanRenderer &renderer = *media().renderer;
        psprecomp::GuestMemory &memory = rt.memory();
        renderer.begin_display_list();
        media().ge.set_raw_vertices(renderer.gpu_decode(), renderer.check_gpu_decode());
        if (DrawPipe *pipe = draw_pipe; pipe != nullptr && !renderer.gpu_decode() && !renderer.check_gpu_decode()) {
            pipe->begin(renderer, memory);
            media().ge.set_draw_source([pipe]() -> gpu::DrawCall & { return pipe->slot(); });
            media().ge.set_draw_sink([pipe](const gpu::DrawCall &) { pipe->push(); });
        } else {
            media().ge.set_draw_sink([&renderer, &memory](const gpu::DrawCall &call) {
                renderer.prepare_draw(call, memory);
                renderer.submit(call, memory);
            });
        }
    }
#endif
    media().ge.set_transfer_sink([&rt](const gpu::BlockTransfer &transfer) {
#if defined(PORTABLEKIT_HAS_RENDERER)
        if (draw_pipe != nullptr) draw_pipe->drain();
#endif
        block_transfer(rt, transfer);
    });

    bool finished = false;
    try {
        const perf::SplitScope split(perf::Split::Lists);
        list.pc = media().ge.execute(rt.memory(), list.pc, list.stall, finished);
    } catch (const psprecomp::Error &error) {
        // A malformed list must not take the whole run down: drop it and carry on.
        log_once("ge-list-error", std::string("[ge] display list aborted: ") + error.what());
        finished = true;
    }
#if defined(PORTABLEKIT_HAS_RENDERER)
    if (draw_pipe != nullptr) draw_pipe->drain();
    media().ge.set_draw_source(nullptr);
#endif
    timeline().note("done", static_cast<int>(id));
    {
        const std::lock_guard lock(ge_lists_mutex());
        if (const auto found = media().ge_lists.find(id); found != media().ge_lists.end()) {
            found->second.pc = list.pc;
            found->second.done = finished;
        }
    }
    media().ge.set_draw_sink(nullptr);
    media().ge.set_transfer_sink(nullptr);
    const perf::Clock::duration spent = perf::Clock::now() - start;
    perf::add_render_time(spent);
    if (!on_ge_thread) ge_overlap_ran(std::chrono::duration<double, std::milli>(spent).count());
}

// GameProfile::ge_thread: one thread that runs the display lists the game
// queues, in order, while the game's code goes on. The game's thread waits
// for it (wait()) where a PSP game waits for its GE, and before it uses the
// renderer itself.
class GeWorker {
public:
    explicit GeWorker(Runtime &rt) : rt_(rt), thread_([this] { loop(); }) {}
    ~GeWorker() {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
        }
        work_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    GeWorker(const GeWorker &) = delete;
    GeWorker &operator=(const GeWorker &) = delete;

    void queue(std::uint32_t id, bool head) {
        {
            const std::lock_guard lock(mutex_);
            if (std::find(queue_.begin(), queue_.end(), id) == queue_.end()) {
                if (head) queue_.push_front(id);
                else queue_.push_back(id);
            }
        }
        work_.notify_one();
        // Callbacks of lists already drawn reach the game without a wait.
        (void)ge_deliver_interrupts();
    }
    // Until every list handed over has been drawn; true when there was work
    // or a callback for the game.
    bool wait() {
        bool had_work = false;
        {
            std::unique_lock lock(mutex_);
            had_work = busy_ || !queue_.empty();
            idle_.wait(lock, [this] { return !busy_ && queue_.empty(); });
        }
        return ge_deliver_interrupts() != 0u || had_work;
    }
    // Nothing queued or drawing: the renderer is the caller's until it queues.
    [[nodiscard]] bool idle() {
        const std::lock_guard lock(mutex_);
        return !busy_ && queue_.empty();
    }

private:
    void loop() {
        on_ge_thread = true;
        place_thread(ThreadRole::Drawing);
        perf::mark_ge_thread();
        perf::start_sampler_for_this_thread("ge");
#if defined(PORTABLEKIT_HAS_RENDERER)
        std::unique_ptr<DrawPipe> pipe;
        if (DrawPipe::enabled()) {
            pipe = std::make_unique<DrawPipe>();
            draw_pipe = pipe.get();
            std::cout << "[ge] draws run on a second thread\n";
        }
#endif
        std::unique_lock lock(mutex_);
        for (;;) {
            work_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            const std::uint32_t id = queue_.front();
            queue_.pop_front();
            busy_ = true;
            lock.unlock();
            try {
                run_ge_list(rt_, id);
            } catch (const std::exception &error) {
                log_once("ge-thread-error", std::string("[ge] display list thread: ") + error.what());
            } catch (...) {
                log_once("ge-thread-error", "[ge] display list thread: unknown error");
            }
            lock.lock();
            busy_ = false;
            if (queue_.empty()) idle_.notify_all();
        }
    }

    Runtime &rt_;
    std::mutex mutex_;
    std::condition_variable work_;
    std::condition_variable idle_;
    std::deque<std::uint32_t> queue_;
    bool busy_{};
    bool stop_{};
    std::thread thread_;  // last: starts once the members above exist
};

bool ge_thread_enabled() {
    static const bool on = [] {
        if (const char *text = portablekit::env("GE_THREAD"); text != nullptr) return std::strcmp(text, "0") != 0;
        return portablekit::game().ge_thread;
    }();
    return on;
}

GeWorker *ge_worker(Runtime *rt = nullptr);

// The renderer is the game thread's: no display list is drawing, and none will
// start before the game queues one.
void ge_wait_for_worker() {
    if (GeWorker *worker = ge_worker()) (void)worker->wait();
}

// <prefix>_GE_DEFER_LISTS: a list the game queues, or whose stall address it
// moves, runs when the game next waits for the GE (sceGeListSync,
// sceGeDrawSync) or flips, instead of at once. The real GE runs lists
// alongside the CPU, so a game may write the matrices and vertices a queued
// list points at after queuing it; run at once, the list draws what was there
// before.
bool defer_ge_lists() {
    static const bool on = portablekit::env("GE_DEFER_LISTS") != nullptr;
    return on;
}

bool flush_ge_lists(Runtime &rt);

// <prefix>_TRACE_GE_OVERLAP: how much game time passes between handing the
// GE work and waiting for it, which is what running lists on another thread
// could overlap. One [ge-overlap] line every 60 flips, per flip.
struct GeOverlap {
    bool on = portablekit::env("TRACE_GE_OVERLAP") != nullptr;
    perf::Clock::time_point since{};
    perf::Clock::duration pacing_since{};
    bool waiting{};
    double render_since_ms{};  // list time inside the open window, not game time
    double overlap_ms{}, render_ms{};
    int lists{}, stalls{}, list_syncs{}, draw_syncs{}, flip_syncs{}, flips{};
    void work(bool stall_update) {
        if (!on) return;
        ++(stall_update ? stalls : lists);
        if (!waiting) {
            since = perf::Clock::now();
            pacing_since = perf::pacing_total();
            render_since_ms = 0.0;
            waiting = true;
        }
    }
    void ran(double ms) {
        if (!on) return;
        render_ms += ms;
        if (waiting) render_since_ms += ms;
    }
    void sync(int kind) {
        if (!on) return;
        ++(kind == 0 ? list_syncs : kind == 1 ? draw_syncs : flip_syncs);
        if (waiting) {
            const perf::Clock::duration idle = perf::pacing_total() - pacing_since;
            overlap_ms += std::max(0.0, std::chrono::duration<double, std::milli>(perf::Clock::now() - since - idle)
                                                .count() -
                                            render_since_ms);
            waiting = false;
        }
        if (kind != 2 || ++flips < 60) return;
        std::printf("[ge-overlap] per flip: lists %.1f stall updates %.1f syncs list %.1f draw %.1f; list time %.2f ms, "
                    "game time between work and wait %.2f ms\n",
                    lists / 60.0, stalls / 60.0, list_syncs / 60.0, draw_syncs / 60.0, render_ms / 60.0,
                    overlap_ms / 60.0);
        std::fflush(stdout);
        *this = GeOverlap{};
    }
};
GeOverlap &ge_overlap() {
    static GeOverlap value;
    return value;
}
void ge_overlap_ran(double ms) { ge_overlap().ran(ms); }

GeWorker *ge_worker(Runtime *rt) {
    // Made on the first list, after media(): static objects go in the reverse
    // order, so the thread stops before the renderer it draws with.
    static std::unique_ptr<GeWorker> worker;
    if (!worker && rt != nullptr && ge_thread_enabled()) {
        worker = std::make_unique<GeWorker>(*rt);
        std::cout << "[ge] display lists run on their own thread\n";
    }
    return worker.get();
}

void queue_ge_list(Runtime &rt, std::uint32_t id, bool head, bool stall_update = false) {
    timeline().note(stall_update ? "stall" : "queue", static_cast<int>(id));
    ge_overlap().work(stall_update);
    if (ge_thread_enabled()) {
        // With every thread waiting, the GE would have finished: its finish
        // and signal callbacks are often what the game waits for.
        static const bool hooked = [&rt] {
            kernel().set_starved_hook([&rt] {
                timeline().note("starved");
                const bool had = flush_ge_lists(rt);
                timeline().note(had ? "got" : "idle");
                return had;
            });
            return true;
        }();
        (void)hooked;
        ge_worker(&rt)->queue(id, head);
        return;
    }
    if (!defer_ge_lists()) {
        run_ge_list(rt, id);
        return;
    }
    // With every thread waiting, the GE would have finished: its finish and
    // signal callbacks are often what the game waits for.
    static const bool hooked = [&rt] {
        kernel().set_starved_hook([&rt] { return flush_ge_lists(rt); });
        return true;
    }();
    (void)hooked;
    auto &pending = media().ge_pending;
    if (std::find(pending.begin(), pending.end(), id) != pending.end()) return;
    if (head) pending.insert(pending.begin(), id);
    else pending.push_back(id);
}

bool flush_ge_lists(Runtime &rt) {
    if (GeWorker *worker = ge_worker()) return worker->wait();
    bool ran = false;
    while (!media().ge_pending.empty()) {
        std::vector<std::uint32_t> pending;
        pending.swap(media().ge_pending);
        for (const std::uint32_t id : pending) run_ge_list(rt, id);
        ran = true;
    }
    return ran;
}

#if defined(PORTABLEKIT_HAS_RENDERER)
// The mouse's motion since the previous pump, as degrees for the camera
// layer. Added after the flip, so whoever drives the camera takes it in the
// update this frame leads to.
void feed_mouse(gpu::VulkanRenderer &renderer) {
    const settings::Settings &s = settings::current();
    // A drag on the touch screen: Touch camera speed degrees for the screen's
    // height, slowed while aiming as the mouse is.
    const gpu::MouseMotion drag = renderer.take_touch_motion();
    if (drag.x != 0.0f || drag.y != 0.0f) {
        const float scale = camera::game_camera_degrees_per_second() / std::max(s.camera_speed, 1.0f);
        const float degrees = s.touch_camera_speed * scale;
        camera::add_motion(camera::Source::Touch, drag.x * degrees, drag.y * degrees);
    }
    const gpu::MouseMotion motion = renderer.take_mouse_motion();
    if (motion.x == 0.0f && motion.y == 0.0f) return;
    // While a bow or a bowgun aims, Aim speed's share of Camera speed, as
    // for the stick.
    const float scale = camera::game_camera_degrees_per_second() / std::max(s.camera_speed, 1.0f);
    const input::MouseTurn turn =
        input::mouse_turn(motion.x, motion.y, s.mouse_sensitivity, s.invert_mouse_x, s.invert_mouse_y, scale);
    camera::add_motion(camera::Source::Mouse, turn.yaw, turn.pitch);
    static const bool trace = portablekit::env("TRACE_PAD") != nullptr;
    if (trace)
        std::cout << "[pad] mouse " << motion.x << "," << motion.y << " -> " << turn.yaw << "," << turn.pitch
                  << " degrees" << std::endl;
}
#endif

// The emulated time of the vblank the frame being flipped started from. A
// game at 30 frames a second starts a frame every other vblank, when its
// vblank handler has counted two since the last one; the flip comes when the
// frame's code has run, and on a slower machine that is often after the
// vblank between, so the latest vblank is not the frame's own. Frames are
// kept on a grid of the game's frame (GameProfile::frame_vblanks) from the
// one before: the latest start on that grid not after the latest vblank. A
// flip that comes before a whole step, or two steps late, starts the grid
// again at its latest vblank.
std::uint64_t frame_start_us(std::uint64_t latest_vblank_us) {
    static std::uint64_t previous = 0u;
    static bool known = false;
    static const std::uint64_t kStep = std::max<std::uint64_t>(portablekit::game().frame_vblanks, 1u) * kVBlankPeriodUs;
    std::uint64_t start = latest_vblank_us;
    if (known && latest_vblank_us >= previous + kStep && latest_vblank_us < previous + 3u * kStep)
        start = previous + kStep * ((latest_vblank_us - previous) / kStep);
    previous = start;
    known = true;
    return start;
}

// <prefix>_TRACE_PRESENT_PARTS: where present_frame's host time goes, as a
// [present-parts] line every 60 flips in milliseconds per flip.
struct PresentParts {
    static constexpr int kCount = 7;
    static constexpr const char *kNames[kCount] = {"overlays", "upload", "ui", "writeback", "present", "probe", "camera"};
    double ms[kCount]{};
    int flips{};
    perf::Clock::time_point mark{};
    bool on = portablekit::env("TRACE_PRESENT_PARTS") != nullptr;
    void begin() {
        if (on) mark = perf::Clock::now();
    }
    void lap(int part) {
        if (!on) return;
        const perf::Clock::time_point now = perf::Clock::now();
        ms[part] += std::chrono::duration<double, std::milli>(now - mark).count();
        mark = now;
    }
    void flip() {
        if (!on || ++flips < 60) return;
        std::printf("[present-parts] ms per flip:");
        for (int i = 0; i < kCount; ++i) {
            std::printf(" %s %.2f", kNames[i], ms[i] / flips);
            ms[i] = 0.0;
        }
        std::printf("\n");
        std::fflush(stdout);
        flips = 0;
    }
};
PresentParts &present_parts() {
    static PresentParts parts;
    return parts;
}

void present_frame(Runtime &rt) {
    perf::start_sampler_for_this_thread();
    // The frame is shown after everything the GE was given has been drawn.
    ge_overlap().sync(2);
    timeline().note("flip");
    flush_ge_lists(rt);
    timeline().note("flush");
    load_trace::note_flip();
    PresentParts &parts = present_parts();
    parts.begin();
    // Overlays are swapped between frames; re-check before drawing the next one.
    revalidate_overlays(rt);
    parts.lap(0);
#if defined(PORTABLEKIT_HAS_RENDERER)
    if (!media().renderer || !media().renderer->available()) {
        perf::end_frame(kernel().now_us());
        return;
    }
    gpu::VulkanRenderer &renderer = *media().renderer;
    static const bool pump_set = [&rt] {
        // A stalled game still answers closing the window and SIGTERM.
        stall_watchdog::set_stalled_pump([&rt] {
            if (media().renderer && !media().renderer->pump_events()) {
                std::cerr << "[stall] the window was closed while the game stalled; stopping" << std::endl;
                rt.stop("window closed");
            }
        });
        return true;
    }();
    (void)pump_set;
    // The guest passes a VRAM offset when the high byte is zero.
    const std::uint32_t address = (media().display.framebuffer & 0xFF000000u) == 0u
                                      ? (media().display.framebuffer | 0x04000000u)
                                      : media().display.framebuffer;
    // <prefix>_TRACE_PRESENTED: the framebuffer each present shows.
    static const bool trace_presented = portablekit::env("TRACE_PRESENTED") != nullptr;
    if (trace_presented) std::cout << "[present] 0x" << std::hex << address << std::dec << "\n";
    const perf::Clock::time_point present_start = perf::Clock::now();
    // The GE only draws into VRAM, so a framebuffer in main memory was
    // written by the CPU (the movie player's sceJpegCsc) and has to be shown
    // from memory.
    constexpr std::uint32_t kPixelFormat8888 = 3u;
    const DisplayState &display = media().display;
    if ((address & 0x1F000000u) != kEdramBase && display.pixel_format == kPixelFormat8888) {
        const std::size_t bytes = static_cast<std::size_t>(display.buffer_width) * display.height * 4u;
        const std::uint8_t *picture = rt.memory().raw_pointer(address, bytes);
        // On the release's movie screen (gpu/movie_screen.hpp), if it has one.
        static std::vector<std::uint8_t> composed;
        std::uint32_t composed_width = 0, composed_height = 0;
        if (gpu::compose_movie_screen(picture, display.width, display.height, display.buffer_width, composed,
                                      composed_width, composed_height))
            renderer.upload_frame(address, composed.data(), composed_width, composed_height, composed_width);
        else
            renderer.upload_frame(address, picture, display.width, display.height, display.buffer_width);
    }
    parts.lap(1);
    ui::draw_over_game();
    parts.lap(2);
    renderer.write_back_frame(rt.memory());
    parts.lap(3);
    // A load running fast flips far more often than the display refreshes.
    renderer.set_fast_forward(fast_loading::active());
    // The real time the frame stands for, which frame interpolation spaces
    // its presents by: that of the vblank the game's frame started from.
    const bool presented = renderer.present(address, kernel().real_time_of(frame_start_us(kernel().last_vblank_us())));
    parts.lap(4);
    // The frame's camera has been measured by now, so the hunt for the guest
    // variables behind it can compare RAM against it.
    probe::camera_frame(rt, media().ge.view_matrix_source());
    parts.lap(5);
    // The game's flip is the camera's frame: the camera update runs once
    // between two flips, however many presents interpolation adds. The stick is
    // already shaped and inverted by the input layer; its rate becomes degrees
    // over the real time since the previous flip.
    {
        static perf::Clock::time_point previous_flip = present_start;
        const float seconds = std::chrono::duration<float>(present_start - previous_flip).count();
        previous_flip = present_start;
        camera::set_rate(camera::Source::Stick, (static_cast<int>(renderer.pad().right_x) - 0x80) / 127.0f,
                         (static_cast<int>(renderer.pad().right_y) - 0x80) / 127.0f);
        camera::game_camera_frame(rt);
        // The view's shape follows the picture's: the game builds its next
        // projection with the aspect ratio of the target it will draw into.
        camera::game_aspect_frame(rt, renderer.game_aspect());
        camera::advance(seconds, camera::game_camera_degrees_per_second());
    }
    parts.lap(6);
    parts.flip();
    perf::add_render_time(perf::Clock::now() - present_start);
    // A frame ends when its image has been handed to the swapchain, or with
    // frame interpolation when the presents after it are scheduled.
    perf::end_frame(kernel().now_us(), presented);
    timeline().note("flipped");
    timeline().end_frame();

    // <prefix>_INTERNAL_SCALE_AT=<seconds>:<scale>: another internal
    // resolution from then on, so that one run measures two. The scale may be
    // between two steps (2.5: 1200x680).
    static const std::pair<double, double> scale_at = [] {
        std::pair<double, double> value{};
        if (const char *text = portablekit::env("INTERNAL_SCALE_AT"); text != nullptr) {
            char *end = nullptr;
            value.first = std::strtod(text, &end);
            if (end != nullptr && *end == ':') value.second = std::strtod(end + 1, nullptr);
        }
        return value;
    }();
    if (scale_at.second > 0.0) {
        static const perf::Clock::time_point started = perf::Clock::now();
        static bool changed = false;
        if (!changed && std::chrono::duration<double>(perf::Clock::now() - started).count() >= scale_at.first) {
            changed = true;
            std::cout << "[render] internal resolution x" << scale_at.second << " from here on" << std::endl;
            renderer.set_exact_internal_scale(scale_at.second);
        }
    }

    // Optional frame capture, independent of the window.
    static const char *screenshot_dir = portablekit::env("SCREENSHOT_DIR");
    static const std::uint64_t screenshot_every = [] {
        const char *text = portablekit::env("SCREENSHOT_EVERY");
        return text != nullptr ? std::strtoull(text, nullptr, 10) : 60ull;
    }();
    if (screenshot_dir != nullptr && screenshot_every != 0u &&
        renderer.frames_presented() % screenshot_every == 0u) {
        const std::string path = std::string(screenshot_dir) + "/frame_" +
                                 std::to_string(renderer.frames_presented()) + ".bmp";
        if (renderer.capture_frame(path)) {
            std::cout << "[render] frame " << renderer.frames_presented() << " (" << renderer.draws_submitted()
                      << " draws) -> " << path << "\n";
        } else {
            // A capture that fails silently reads as "the game drew nothing",
            // which is a different problem entirely and sends you looking in
            // the wrong place.
            log_once("capture-failed", "[render] cannot capture the frame to " + path +
                                           "; no further capture is reported");
        }
    }
    const bool window_open = renderer.pump_events();
    feed_mouse(renderer);
    if (!window_open) {
        rt.stop("window closed");
    } else if (ui::take_quit_request()) {
        rt.stop("quit from the menu");
    } else if (!ui::menu_over_game() && ui::menu_requested()) {
        if (ui::menu_pauses()) {
            // The menu pauses the game: guest code and emulated time stand
            // still while it runs in here, and the device stops playing.
            renderer.pause_interpolation();
            audio::AudioSink::instance().set_paused(true);
            stall_watchdog::note_menu(true);
            const bool keep_playing = ui::run_menu();
            stall_watchdog::note_menu(false);
            audio::AudioSink::instance().set_paused(false);
            // Resume at normal speed rather than racing to make up the pause,
            // and keep the pause out of the frame statistics.
            kernel().resync_real_time();
            perf::restart_measurement();
            if (!keep_playing) rt.stop("quit from the menu");
        } else {
            // The game keeps running, sound and pacing included; the menu is
            // drawn over each frame and takes all input until it closes.
            ui::open_menu_over_game();
        }
    }
#else
    (void)rt;
    perf::end_frame(kernel().now_us());
#endif
}

} // namespace

bool run_network_stand_in() {
#if defined(PORTABLEKIT_HAS_RENDERER)
    const GameProfile &profile = portablekit::game();
    gpu::VulkanRenderer *renderer = media().renderer.get();
    if (profile.network_stand_in == nullptr || renderer == nullptr || !renderer->available() ||
        !ui::Layer::get().attached())
        return false;
    // As run_menu: guest code and emulated time stand still, the device stops
    // playing, and the game gets no input while the screen is up.
    renderer->pause_interpolation();
    audio::AudioSink::instance().set_paused(true);
    stall_watchdog::note_menu(true);
    renderer->set_game_input(false);
    profile.network_stand_in();
    renderer->set_game_input(true);
    stall_watchdog::note_menu(false);
    audio::AudioSink::instance().set_paused(false);
    kernel().resync_real_time();
    perf::restart_measurement();
    if (profile.network_stand_in_confirm_after != 0u) {
        renderer->press_confirm_for_game(profile.network_stand_in_confirm_after, 6u);
        // The player never sees the message that press closes.
        ui::cover_game(profile.network_stand_in_confirm_after + 20u);
    }
    return true;
#else
    return false;
#endif
}

namespace {

// One sample of the pad, as the game reads it.
struct CtrlSample {
    std::uint32_t buttons = 0u;
    std::uint8_t analog_x = 0x80u;
    std::uint8_t analog_y = 0x80u;
    std::uint8_t right_x = 0x80u;
    std::uint8_t right_y = 0x80u;
};

// <prefix>_HEADLESS_PAD: buttons pressed at set moments of the game's own
// clock, with or without a renderer, so a run with no window (a headless
// build, the Switch's bring-up) can walk into the game. Steps are
// `SECONDS:BUTTON[+BUTTON...][:HOLD]` separated by semicolons, SECONDS of
// game time after its first read of the pad; HOLD is in
// seconds, 0.1 by default. Buttons: cross circle square triangle start select
// up down left right l r. For example "20:start;24:cross;26.5:down+cross:0.2".
struct HeadlessPadStep {
    std::uint64_t at_us = 0u;
    std::uint64_t hold_us = 100000u;
    std::uint32_t buttons = 0u;
};

const std::vector<HeadlessPadStep> &headless_pad_steps() {
    static const std::vector<HeadlessPadStep> steps = [] {
        std::vector<HeadlessPadStep> result;
        const char *text = portablekit::env("HEADLESS_PAD");
        if (text == nullptr) return result;
        static const std::pair<const char *, std::uint32_t> kNames[] = {
            {"select", 0x0001u}, {"start", 0x0008u}, {"up", 0x0010u}, {"right", 0x0020u},
            {"down", 0x0040u}, {"left", 0x0080u}, {"l", 0x0100u}, {"r", 0x0200u},
            {"triangle", 0x1000u}, {"circle", 0x2000u}, {"cross", 0x4000u}, {"square", 0x8000u}};
        std::string all = text;
        std::size_t at = 0u;
        while (at < all.size()) {
            const std::size_t end = std::min(all.find(';', at), all.size());
            const std::string step = all.substr(at, end - at);
            at = end + 1u;
            const std::size_t colon = step.find(':');
            if (colon == std::string::npos) continue;
            HeadlessPadStep parsed;
            parsed.at_us = static_cast<std::uint64_t>(std::atof(step.c_str()) * 1e6);
            std::string names = step.substr(colon + 1u);
            if (const std::size_t hold = names.find(':'); hold != std::string::npos) {
                parsed.hold_us = static_cast<std::uint64_t>(std::atof(names.c_str() + hold + 1u) * 1e6);
                names.resize(hold);
            }
            std::size_t name_at = 0u;
            while (name_at <= names.size()) {
                const std::size_t plus = std::min(names.find('+', name_at), names.size());
                const std::string name = names.substr(name_at, plus - name_at);
                bool known = false;
                for (const auto &[label, bit] : kNames)
                    if (name == label) parsed.buttons |= bit, known = true;
                if (!known) std::cerr << "[pad] HEADLESS_PAD: unknown button '" << name << "'\n";
                name_at = plus + 1u;
            }
            result.push_back(parsed);
        }
        std::cout << "[pad] headless pad: " << result.size() << " steps\n";
        return result;
    }();
    return steps;
}

std::uint32_t headless_pad_buttons() {
    const auto &steps = headless_pad_steps();
    if (steps.empty()) return 0u;
    // Counted from the game's first read of the pad: its clock itself may
    // start from the time of day.
    static const std::uint64_t origin = kernel().now_us();
    // <prefix>_HEADLESS_PAD_READS counts the game's pad reads instead, a
    // sixtieth of a second each: the same moments in the game however fast
    // the machine runs it (an emulator, a debugger).
    static const bool by_reads = portablekit::env("HEADLESS_PAD_READS") != nullptr;
    static std::uint64_t reads = 0u;
    const std::uint64_t now = by_reads ? (reads++ * 1000000u) / 60u : kernel().now_us() - origin;
    std::uint32_t buttons = 0u;
    for (const auto &step : steps)
        if (now >= step.at_us && now < step.at_us + step.hold_us) buttons |= step.buttons;
    return buttons;
}

CtrlSample sample_ctrl() {
    CtrlSample sample;
#if defined(PORTABLEKIT_HAS_RENDERER)
    if (media().renderer && media().renderer->available()) {
        // The pad as it is now, not as it was at the last flip (#8).
        // <prefix>_PAD_AT_FLIP keeps the state of the flip, as before.
        static const bool at_flip = portablekit::env("PAD_AT_FLIP") != nullptr;
        if (!at_flip) media().renderer->sample_pad();
        const gpu::PadState pad = media().renderer->pad();
        sample.buttons = pad.buttons;
        stall_watchdog::note_pad(sample.buttons);
        fast_loading::note_buttons(sample.buttons != 0u);
        sample.analog_x = pad.analog_x;
        sample.analog_y = pad.analog_y;
        sample.right_x = pad.right_x;
        sample.right_y = pad.right_y;
        // Keep the game's digital commands neutral while the analog
        // camera consumes these axes: otherwise the game's one-shot
        // vertical command fires from the same push and glides the camera
        // against what the port is doing. The physical D-pad stays available.
        if (camera::game_camera_driving()) {
            sample.right_x = 0x80u;
            sample.right_y = 0x80u;
        } else if (camera::game_camera_aim_boost()) {
            // Past the dead zone, any push reaches the game at full
            // length in the same direction, so its aim steps and the
            // driver decides how far. With the stick idle, the mouse's
            // direction stands in for it.
            int dx = static_cast<int>(sample.right_x) - 0x80;
            int dy = static_cast<int>(sample.right_y) - 0x80;
            if (dx == 0 && dy == 0) {
                if (const auto mouse = camera::game_camera_mouse_aim()) {
                    dx = static_cast<int>(std::lround(mouse->x * 127.0f));
                    dy = static_cast<int>(std::lround(mouse->y * 127.0f));
                }
            }
            const float length = std::sqrt(static_cast<float>(dx * dx + dy * dy));
            if (length > 0.0f) {
                sample.right_x = static_cast<std::uint8_t>(std::clamp(0x80 + static_cast<int>(std::lround(dx * 127.0f / length)), 0, 255));
                sample.right_y = static_cast<std::uint8_t>(std::clamp(0x80 + static_cast<int>(std::lround(dy * 127.0f / length)), 0, 255));
            }
        } else if (sample.right_x == 0x80u && sample.right_y == 0x80u &&
                   settings::current().right_stick == settings::RightStick::Camera) {
            // The game's own camera: the mouse switches its turn on while
            // it moves sideways. Not in the D-pad mode, where the same
            // bits move cursors in the game's menus.
            if (const int turn = camera::game_camera_mouse_stock_turn()) sample.right_x = turn > 0 ? 0xFFu : 0x01u;
        }
    }
#endif
    sample.buttons |= headless_pad_buttons();
    return sample;
}

// Writes `count` SceCtrlData entries of the same sample.
void write_ctrl_buffer(psprecomp::GuestMemory &memory, std::uint32_t address, std::uint32_t count,
                       const CtrlSample &sample) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t entry = address + i * 16u;
        memory.store32(entry, static_cast<std::uint32_t>(kernel().now_us()));
        memory.store32(entry + 4u, sample.buttons);
        memory.store8(entry + 8u, sample.analog_x);
        memory.store8(entry + 9u, sample.analog_y);
        // Bytes 10 and 11 are the HD release's second stick, not padding.
        // Leaving them zero reads as a full diagonal deflection and turns
        // the camera every frame; 0x80 is the centre the guest tests for.
        memory.store8(entry + 10u, sample.right_x);
        memory.store8(entry + 11u, sample.right_y);
        for (std::uint32_t j = 12u; j < 16u; ++j) memory.store8(entry + j, 0u);
    }
}

// The latch: which buttons went down and which came up since the game last
// read it. The PSP samples the pad once a vblank and accumulates the edges
// between reads, so a press shorter than the game's frame is still seen.
struct CtrlLatch {
    bool sampling = false;
    std::uint32_t previous = 0u;
    std::uint32_t make = 0u;
    std::uint32_t release = 0u;
    std::uint32_t samples = 0u;
};

CtrlLatch &ctrl_latch() {
    static CtrlLatch latch;
    return latch;
}

void sample_latch() {
    CtrlLatch &latch = ctrl_latch();
    const std::uint32_t now = sample_ctrl().buttons;
    latch.make |= now & ~latch.previous;
    latch.release |= latch.previous & ~now;
    latch.previous = now;
    ++latch.samples;
}

// SceCtrlLatch: make, break, press, release. Reading it starts the next
// accumulation. Returns the number of samples since the last read.
std::uint32_t read_latch(psprecomp::GuestMemory &memory, std::uint32_t address) {
    CtrlLatch &latch = ctrl_latch();
    if (!latch.sampling) {
        // Start sampling the first time a game asks; until then there were
        // no edges to see.
        latch.sampling = true;
        latch.previous = sample_ctrl().buttons;
        kernel().add_vblank_hook(sample_latch);
    }
    if (address != 0u) {
        memory.store32(address, latch.make);
        memory.store32(address + 4u, latch.release);
        memory.store32(address + 8u, latch.previous);
        memory.store32(address + 12u, ~latch.previous);
    }
    const std::uint32_t samples = latch.samples;
    latch.make = 0u;
    latch.release = 0u;
    latch.samples = 0u;
    return samples;
}

bool ctrl_reads_wait() {
    static const bool value = portablekit::env("CTRL_READ_WAITS") != nullptr;
    return value;
}

// Samples the pad has taken since the game last read the buffer: one a
// vblank, at most the 64 the PSP's ring holds.
std::uint32_t &ctrl_unread() {
    static std::uint32_t unread = 0u;
    return unread;
}

// Set while a read waits for the next sample: that sample is the read's.
bool &ctrl_read_waiting() {
    static bool waiting = false;
    return waiting;
}

// Takes up to `count` of the samples not read yet, and returns how many.
// Counting starts at the first read, as sampling does on the PSP once a game
// asks for it; until then a read waits for the next vblank.
std::uint32_t take_ctrl_samples(std::uint32_t count) {
    static bool counting = false;
    if (!counting) {
        counting = true;
        kernel().add_vblank_hook([] {
            if (std::exchange(ctrl_read_waiting(), false)) return;
            ctrl_unread() = std::min<std::uint32_t>(ctrl_unread() + 1u, 64u);
        });
    }
    if (ctrl_reads_wait()) return 0u;
    const std::uint32_t taken = std::min(ctrl_unread(), count);
    ctrl_unread() = 0u;
    return taken;
}

void register_display_ctrl(HleRegistrar &hle) {
    hle.add("sceDisplay", "sceDisplaySetMode", [](Runtime &, AllegrexContext &ctx) {
        media().display.mode = arg(ctx, 0);
        media().display.width = arg(ctx, 1);
        media().display.height = arg(ctx, 2);
        kernel().finish(ctx, 0u);
    });
    // The guest flipping the framebuffer is the end of a frame.
    hle.add("sceDisplay", "sceDisplaySetFrameBuf", [](Runtime &rt, AllegrexContext &ctx) {
        media().display.framebuffer = arg(ctx, 0);
        media().display.buffer_width = arg(ctx, 1);
        media().display.pixel_format = arg(ctx, 2);
        trace_pacing("sceDisplaySetFrameBuf");
        stall_watchdog::note_frame();
        present_frame(rt);
        kernel().finish(ctx, 0u);
    });

    // When pad input cancels the console's idle timer: there is none here.
    hle.add("sceCtrl", "sceCtrlSetIdleCancelThreshold", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, 0u);
    });
    hle.add("sceCtrl", "sceCtrlSetSamplingCycle", [](Runtime &, AllegrexContext &ctx) {
        const std::uint32_t previous = media().ctrl_cycle;
        media().ctrl_cycle = arg(ctx, 0);
        kernel().finish(ctx, previous);
    });
    hle.add("sceCtrl", "sceCtrlSetSamplingMode", [](Runtime &, AllegrexContext &ctx) {
        const std::uint32_t previous = media().ctrl_mode;
        media().ctrl_mode = arg(ctx, 0);
        // The mode is recorded but not acted on: the game subtracts 128 from Lx
        // unconditionally, so reporting the neutral 0x80 is right in both modes.
        if (portablekit::env("TRACE_PAD") != nullptr && media().ctrl_mode != previous)
            std::cout << "[pad] sceCtrlSetSamplingMode " << media().ctrl_mode << "\n";
        kernel().finish(ctx, previous);
    });
    // Reading the controller buffer returns the samples taken since the last
    // read, and waits for the next one only when there are none. The PSP
    // samples the pad once a vblank into a ring the read drains, so a game
    // that reads once a frame, after a vblank has passed, is not held up by
    // it: Purun's main loop reads it straight after the flip, and waiting
    // there cost it a vblank a frame. <prefix>_CTRL_READ_WAITS=1 always
    // waits for the next vblank, as the framework did before.
    hle.add("sceCtrl", "sceCtrlReadBufferPositive", [](Runtime &rt, AllegrexContext &ctx) {
        const std::uint32_t count = std::clamp<std::uint32_t>(arg(ctx, 1), 1u, 64u);
        const std::uint32_t unread = take_ctrl_samples(count);
        trace_pacing("sceCtrlReadBufferPositive", unread);
        if (unread != 0u) {
            write_ctrl_buffer(rt.memory(), arg(ctx, 0), unread, sample_ctrl());
            kernel().finish(ctx, unread);
            return;
        }
        write_ctrl_buffer(rt.memory(), arg(ctx, 0), count, sample_ctrl());
        ctrl_read_waiting() = true;
        WaitState wait{};
        wait.type = WaitType::VBlank;
        kernel().block(ctx, wait, count);
    });
    // Peeking returns the latest sample at once.
    hle.add("sceCtrl", "sceCtrlPeekBufferPositive", [](Runtime &rt, AllegrexContext &ctx) {
        const std::uint32_t count = std::clamp<std::uint32_t>(arg(ctx, 1), 1u, 64u);
        write_ctrl_buffer(rt.memory(), arg(ctx, 0), count, sample_ctrl());
        kernel().finish(ctx, count);
    });
    hle.add("sceCtrl", "sceCtrlPeekLatch", [](Runtime &rt, AllegrexContext &ctx) {
        kernel().finish(ctx, read_latch(rt.memory(), arg(ctx, 0)));
    });
    // Reading the latch returns the edges gathered since the last read and
    // starts gathering again; unlike reading the buffer it never waits.
    // Waiting here cost Purun, which reads the latch once a frame after the
    // buffer, a second vblank a frame (20 frames a second where its loop
    // allows 60). <prefix>_CTRL_READ_WAITS=1 waits for the next vblank, as
    // the framework did before.
    hle.add("sceCtrl", "sceCtrlReadLatch", [](Runtime &rt, AllegrexContext &ctx) {
        const std::uint32_t samples = read_latch(rt.memory(), arg(ctx, 0));
        trace_pacing("sceCtrlReadLatch", samples);
        if (!ctrl_reads_wait()) {
            kernel().finish(ctx, samples);
            return;
        }
        WaitState wait{};
        wait.type = WaitType::VBlank;
        kernel().block(ctx, wait, std::max(samples, 1u));
    });
}

// How long the display's vertical blank lasts at the start of each 16.683 ms
// period: 14 of its 286 lines.
constexpr std::uint64_t kVBlankDurationUs = kVBlankPeriodUs * 14u / 286u;

// Waiting for the display to start its vertical blank, which is how a game
// paces its frame loop. Without these the loop spins: a stub returns at once,
// the game draws again, and nothing else ever gets the processor.
void register_vblank_waits(HleRegistrar &hle) {
    const auto wait_for_vblank = [](Runtime &, AllegrexContext &ctx) {
        trace_pacing("sceDisplayWaitVblankStart");
        timeline().note("vblank-wait");
        WaitState wait{};
        wait.type = WaitType::VBlank;
        kernel().block(ctx, wait, 0u);
    };
    hle.add("sceDisplay", "sceDisplayWaitVblankStart", wait_for_vblank);
    // The CB forms also run the thread's pending callbacks. The kernel runs
    // them at the next scheduling point either way, so they wait the same.
    hle.add("sceDisplay", "sceDisplayWaitVblankStartCB", wait_for_vblank);
    // MultiCB waits for that many vblanks: the wait's object counts them
    // down (Kernel::on_vblank). Tenkawa waits two at a time while it loads a
    // fight.
    hle.add("sceDisplay", "sceDisplayWaitVblankStartMultiCB", [](Runtime &, AllegrexContext &ctx) {
        trace_pacing("sceDisplayWaitVblankStartMultiCB", arg(ctx, 0));
        WaitState wait{};
        wait.type = WaitType::VBlank;
        wait.object = static_cast<SceUID>(std::max<std::uint32_t>(arg(ctx, 0), 1u));
        kernel().block(ctx, wait, 0u);
    });
    hle.add("sceDisplay", "sceDisplayWaitVblank", [](Runtime &, AllegrexContext &ctx) {
        trace_pacing("sceDisplayWaitVblank");
        static const bool returns = portablekit::env("VBLANK_WAIT_RETURNS") != nullptr;
        if (returns || kernel().now_us() - kernel().last_vblank_us() < kVBlankDurationUs) {
            kernel().finish(ctx, 1u);
            return;
        }
        WaitState wait{};
        wait.type = WaitType::VBlank;
        kernel().block(ctx, wait, 0u);
    });
    // sceDisplayGetFramePerSec() -> float in $f0: the refresh rate, 60000/1001
    // (59.94) on a PSP. God of War (UCES00842) and Patapon (UCES00995) ask.
    hle.add("sceDisplay", "sceDisplayGetFramePerSec", [](Runtime &, AllegrexContext &ctx) {
        ctx.fpr[0] = 60000.0f / 1001.0f;
        kernel().finish(ctx, 0u);
    });
    // sceDisplayGetFrameBuf(void **top, int *width, int *format, sync): what
    // sceDisplaySetFrameBuf was last given.
    hle.add("sceDisplay", "sceDisplayGetFrameBuf", [](Runtime &rt, AllegrexContext &ctx) {
        auto &memory = rt.memory();
        if (arg(ctx, 0) != 0u) memory.store32(arg(ctx, 0), media().display.framebuffer);
        if (arg(ctx, 1) != 0u) memory.store32(arg(ctx, 1), media().display.buffer_width);
        if (arg(ctx, 2) != 0u) memory.store32(arg(ctx, 2), media().display.pixel_format);
        kernel().finish(ctx, 0u);
    });
    // The display's position in its frame, from emulated time since the last
    // vblank: 286 lines a frame, the last 14 of them the vertical blank.
    // Chinatown Wars and Vice City Stories import these; no game has been
    // seen calling them yet.
    hle.add("sceDisplay", "sceDisplayGetCurrentHcount", [](Runtime &, AllegrexContext &ctx) {
        log_once("display-hcount", "[display] sceDisplayGetCurrentHcount (UNVERIFIED: no game traced yet)");
        const std::uint64_t since = kernel().now_us() - kernel().last_vblank_us();
        kernel().finish(ctx, static_cast<std::uint32_t>(since * 286u / 16683u % 286u));
    });
    hle.add("sceDisplay", "sceDisplayIsVblank", [](Runtime &, AllegrexContext &ctx) {
        log_once("display-isvblank", "[display] sceDisplayIsVblank (UNVERIFIED: no game traced yet)");
        const std::uint64_t since = kernel().now_us() - kernel().last_vblank_us();
        kernel().finish(ctx, since * 286u / 16683u % 286u >= 272u ? 1u : 0u);
    });
    hle.add("sceDisplay", "sceDisplayGetVcount", [](Runtime &, AllegrexContext &ctx) {
        trace_pacing("sceDisplayGetVcount", static_cast<std::int64_t>(kernel().vblank_count()));
        kernel().finish(ctx, static_cast<std::uint32_t>(kernel().vblank_count()));
    });
}

void register_ge(HleRegistrar &hle) {
    hle.add("sceGe_user", "sceGeEdramGetAddr", [](Runtime &, AllegrexContext &ctx) { kernel().finish(ctx, kEdramBase); });
    hle.add("sceGe_user", "sceGeEdramGetSize", [](Runtime &, AllegrexContext &ctx) { kernel().finish(ctx, kEdramSize); });
    hle.add("sceGe_user", "sceGeEdramSetAddrTranslation", [](Runtime &, AllegrexContext &ctx) { kernel().finish(ctx, 0u); });
    hle.add("sceGe_user", "sceGeSetCallback", [](Runtime &rt, AllegrexContext &ctx) {
        const std::uint32_t data = arg(ctx, 0);
        auto &memory = rt.memory();
        const std::lock_guard lock(ge_lists_mutex());
        const std::int32_t id = media().next_ge_callback++;
        media().ge_callbacks[id] = GeCallback{memory.load32(data), memory.load32(data + 4u), memory.load32(data + 8u),
                                              memory.load32(data + 12u)};
        kernel().finish(ctx, static_cast<std::uint32_t>(id));
    });
    hle.add("sceGe_user", "sceGeUnsetCallback", [](Runtime &, AllegrexContext &ctx) {
        const std::lock_guard lock(ge_lists_mutex());
        media().ge_callbacks.erase(static_cast<std::int32_t>(arg(ctx, 0)));
        kernel().finish(ctx, 0u);
    });
    const auto enqueue = [](Runtime &rt, AllegrexContext &ctx, bool head) {
        GeList list{};
        list.pc = arg(ctx, 0) & 0x0FFFFFFFu;
        list.stall = arg(ctx, 1) & 0x0FFFFFFFu;
        list.callback = static_cast<std::int32_t>(arg(ctx, 2));
        std::uint32_t id = 0u;
        {
            const std::lock_guard lock(ge_lists_mutex());
            id = media().next_ge_list++;
            media().ge_lists[id] = std::move(list);
        }
        perf::count_display_list();
        queue_ge_list(rt, id, head);
        kernel().finish(ctx, id);
    };
    hle.add("sceGe_user", "sceGeListEnQueue",
            [enqueue](Runtime &rt, AllegrexContext &ctx) { enqueue(rt, ctx, false); });
    hle.add("sceGe_user", "sceGeListEnQueueHead",
            [enqueue](Runtime &rt, AllegrexContext &ctx) { enqueue(rt, ctx, true); });
    hle.add("sceGe_user", "sceGeListUpdateStallAddr", [](Runtime &rt, AllegrexContext &ctx) {
        {
            const std::lock_guard lock(ge_lists_mutex());
            auto found = media().ge_lists.find(arg(ctx, 0));
            if (found == media().ge_lists.end()) {
                kernel().finish(ctx, error::kIllegalArgument);
                return;
            }
            found->second.stall = arg(ctx, 1) & 0x0FFFFFFFu;
        }
        queue_ge_list(rt, arg(ctx, 0), false, true);
        kernel().finish(ctx, 0u);
    });
    hle.add("sceGe_user", "sceGeListSync", [](Runtime &rt, AllegrexContext &ctx) {
        ge_overlap().sync(0);
        flush_ge_lists(rt);
        const std::lock_guard lock(ge_lists_mutex());
        auto found = media().ge_lists.find(arg(ctx, 0));
        // 0 = completed, 2 = still stalled (drawing).
        const std::uint32_t state = found == media().ge_lists.end() || found->second.done ? 0u : 2u;
        kernel().finish(ctx, state);
    });
    hle.add("sceGe_user", "sceGeDrawSync", [](Runtime &rt, AllegrexContext &ctx) {
        ge_overlap().sync(1);
        flush_ge_lists(rt);
        const std::lock_guard lock(ge_lists_mutex());
        std::erase_if(media().ge_lists, [](const auto &item) { return item.second.done; });
        kernel().finish(ctx, 0u);
    });
    hle.add("sceGe_user", "sceGeBreak", [](Runtime &, AllegrexContext &ctx) { kernel().finish(ctx, 0u); });
    hle.add("sceGe_user", "sceGeContinue", [](Runtime &, AllegrexContext &ctx) { kernel().finish(ctx, 0u); });
}

// sceAudioOutput*Blocking returns once the previously submitted buffer has
// drained, which is what paces the guest's audio thread: the channel's queue
// is tracked in virtual time and the thread waits on the kernel clock, never
// on the host. The samples themselves go straight to the sink.
void audio_output(Runtime &rt, AllegrexContext &ctx) {
    const std::uint32_t channel = arg(ctx, 0);
    if (channel >= media().audio.size()) {
        kernel().finish(ctx, 0x80260002u);
        return;
    }
    AudioChannel &state = media().audio[channel];
    const std::uint32_t left = arg(ctx, 1);
    const std::uint32_t right = arg(ctx, 2);
    const std::uint32_t buffer = arg(ctx, 3);
    const std::uint32_t frames = state.samples;
    // Format 0x10 is mono: one sample per frame instead of a stereo pair.
    const bool mono = (state.format & 0x10u) != 0u;
    const std::size_t words = frames * (mono ? 1u : 2u);

    if (buffer != 0u && frames != 0u) {
        static std::vector<std::int16_t> staging;
        staging.resize(frames * 2u);
        if (const std::uint8_t *source = rt.memory().raw_pointer(buffer, words * 2u)) {
            for (std::uint32_t frame = 0; frame < frames; ++frame) {
                const std::size_t index = mono ? frame : frame * 2u;
                const auto sample = static_cast<std::int16_t>(source[index * 2u] | (source[index * 2u + 1u] << 8));
                staging[frame * 2u] = sample;
                staging[frame * 2u + 1u] = mono ? sample
                                                : static_cast<std::int16_t>(source[(index + 1u) * 2u] |
                                                                            (source[(index + 1u) * 2u + 1u] << 8));
            }
            if (const auto muted = portablekit::game().sound_muted; muted != nullptr && muted())
                std::fill(staging.begin(), staging.end(), std::int16_t{0});
            // How loud the buffer is after the channel's volume, worked out
            // as the sink mixes it (0x8000 is full volume): 0 means the sink
            // would add nothing but zeros.
            const std::int32_t gains[2] = {static_cast<std::int32_t>(std::min<std::uint32_t>(left, 0x8000u)),
                                           static_cast<std::int32_t>(std::min<std::uint32_t>(right, 0x8000u))};
            int peak = 0;
            for (std::size_t i = 0; i < frames * 2u; ++i)
                peak = std::max(peak, std::abs((static_cast<std::int32_t>(staging[i]) * gains[i & 1u]) >> 15));
            load_trace::note_audio_peak(peak);
            // While a load runs faster than real time its silence is dropped:
            // played, it would pile up faster than the device plays it. The
            // channel's cursor stays where it was and catches up with the
            // device when sound comes back.
            if (!fast_loading::note_audio(peak))
                audio::AudioSink::instance().mix(state.cursor, staging.data(), frames, left, right);
        } else {
            log_once("audio-buffer", "[audio] output buffer is not a single mapped range; dropping it");
        }
    }

    const std::uint64_t now = kernel().now_us();
    if (state.queued_until_us < now) state.queued_until_us = now;
    const std::uint64_t previous_end = state.queued_until_us;
    state.queued_until_us += static_cast<std::uint64_t>(frames) * 1'000'000u / kAudioSampleRate;
    if (previous_end > now)
        kernel().delay_current(ctx, previous_end - now, frames);
    else
        kernel().finish(ctx, frames);
}

// __sceSasCore renders one grain into a guest buffer; the guest then hands that
// buffer to a sceAudio channel itself, so nothing here reaches the sink.
void sas_render(Runtime &rt, std::uint32_t core, std::uint32_t output, bool mix,
                std::uint32_t left_volume, std::uint32_t right_volume) {
    audio::SasCore &sas = audio::sas_core(core);
    const std::size_t frames = sas.grain();
    static std::vector<std::int16_t> staging;
    staging.resize(frames * 2u);
    sas.render(rt.memory(), staging.data(), frames);

    std::uint8_t *destination = rt.memory().raw_pointer(output, frames * 4u);
    if (destination == nullptr) {
        log_once("sas-output", "[sas] output buffer is not a single mapped range; dropping the grain");
        return;
    }
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t side = 0; side < 2u; ++side) {
            const std::size_t index = frame * 2u + side;
            std::int32_t value = staging[index];
            if (mix) {
                const std::uint32_t gain = side == 0u ? left_volume : right_volume;
                value = (value * static_cast<std::int32_t>(std::min(gain, 0x1000u))) >> 12;
                value += static_cast<std::int16_t>(destination[index * 2u] | (destination[index * 2u + 1u] << 8));
                value = std::clamp(value, -32768, 32767);
            }
            destination[index * 2u] = static_cast<std::uint8_t>(value);
            destination[index * 2u + 1u] = static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) >> 8u);
        }
    }
}

// <prefix>_TRACE_SAS: voices set, keyed on and off, and each change of the
// end flags the game polls.
bool trace_sas() {
    static const bool enabled = portablekit::env("TRACE_SAS") != nullptr;
    return enabled;
}

void register_audio(HleRegistrar &hle) {
    audio::AudioSink::instance().initialize();

    hle.add("sceAudio", "sceAudioChReserve", [](Runtime &, AllegrexContext &ctx) {
        auto channel = static_cast<std::int32_t>(arg(ctx, 0));
        auto &channels = media().audio;
        if (channel < 0) {
            channel = -1;
            for (std::size_t i = 0; i < channels.size(); ++i) {
                if (!channels[i].reserved) {
                    channel = static_cast<std::int32_t>(i);
                    break;
                }
            }
        }
        if (channel < 0 || channel >= static_cast<std::int32_t>(channels.size()) || channels[static_cast<std::size_t>(channel)].reserved) {
            kernel().finish(ctx, 0x80260002u);
            return;
        }
        channels[static_cast<std::size_t>(channel)] = AudioChannel{true, arg(ctx, 1), arg(ctx, 2), 0u, 0u};
        kernel().finish(ctx, static_cast<std::uint32_t>(channel));
    });
    hle.add("sceAudio", "sceAudioChRelease", [](Runtime &, AllegrexContext &ctx) {
        if (arg(ctx, 0) < media().audio.size()) media().audio[arg(ctx, 0)].reserved = false;
        kernel().finish(ctx, 0u);
    });
    hle.add("sceAudio", "sceAudioSetChannelDataLen", [](Runtime &, AllegrexContext &ctx) {
        if (arg(ctx, 0) < media().audio.size()) media().audio[arg(ctx, 0)].samples = arg(ctx, 1);
        kernel().finish(ctx, 0u);
    });
    hle.add("sceAudio", "sceAudioChangeChannelConfig", [](Runtime &, AllegrexContext &ctx) {
        if (arg(ctx, 0) < media().audio.size()) media().audio[arg(ctx, 0)].format = arg(ctx, 1);
        kernel().finish(ctx, 0u);
    });
    hle.add("sceAudio", "sceAudioChangeChannelVolume", [](Runtime &, AllegrexContext &ctx) { kernel().finish(ctx, 0u); });
    // How much of what the channel was given is still to play, in samples.
    hle.add("sceAudio", "sceAudioGetChannelRestLength", [](Runtime &, AllegrexContext &ctx) {
        const std::uint32_t channel = arg(ctx, 0);
        if (channel >= media().audio.size()) {
            kernel().finish(ctx, 0x80260002u);
            return;
        }
        const std::uint64_t now = kernel().now_us();
        const AudioChannel &state = media().audio[channel];
        const std::uint64_t remaining = state.queued_until_us > now ? state.queued_until_us - now : 0u;
        kernel().finish(ctx, static_cast<std::uint32_t>(remaining * kAudioSampleRate / 1'000'000u));
    });
    hle.add("sceAudio", "sceAudioOutputPannedBlocking", audio_output);
    hle.try_add("sceAudio", "sceAudioOutputPanned", audio_output);
    // sceAudioOutputBlocking(channel, volume, buffer): the same output with one
    // volume for both sides.
    hle.add("sceAudio", "sceAudioOutputBlocking", [](Runtime &rt, AllegrexContext &ctx) {
        const std::uint32_t channel = arg(ctx, 0);
        const std::uint32_t volume = arg(ctx, 1);
        const std::uint32_t buffer = arg(ctx, 2);
        ctx.set_gpr(4, channel);
        ctx.set_gpr(5, volume);
        ctx.set_gpr(6, volume);
        ctx.set_gpr(7, buffer);
        audio_output(rt, ctx);
    });

    // Output2 is a single stereo channel a game reserves once and then feeds,
    // instead of picking a channel of its own. It is the same output
    // underneath, and the same pacing: the blocking form returns once the
    // previous buffer has drained, which is what stops a game's audio thread
    // from spinning at a priority above everything else.
    hle.add("sceAudio", "sceAudioOutput2Reserve", [](Runtime &, AllegrexContext &ctx) {
        auto &channels = media().audio;
        std::int32_t channel = media().output2_channel;
        if (channel < 0) {
            for (std::size_t i = 0; i < channels.size(); ++i) {
                if (!channels[i].reserved) {
                    channel = static_cast<std::int32_t>(i);
                    break;
                }
            }
        }
        if (channel < 0) {
            kernel().finish(ctx, 0x80260002u);
            return;
        }
        // Output2 is always stereo 16-bit; format 0 is the stereo pair.
        channels[static_cast<std::size_t>(channel)] = AudioChannel{true, arg(ctx, 0), 0u, 0u, 0u};
        media().output2_channel = channel;
        kernel().finish(ctx, 0u);
    });
    // sceAudioOutput2ChangeLength(samples): the output's block size.
    hle.add("sceAudio", "sceAudioOutput2ChangeLength", [](Runtime &, AllegrexContext &ctx) {
        if (media().output2_channel < 0) {
            kernel().finish(ctx, 0x80260002u);
            return;
        }
        log_once("audio-output2-length", "[audio] sceAudioOutput2ChangeLength (UNVERIFIED: no game traced yet)");
        media().audio[static_cast<std::size_t>(media().output2_channel)].samples = arg(ctx, 0);
        kernel().finish(ctx, 0u);
    });
    hle.add("sceAudio", "sceAudioOutput2Release", [](Runtime &, AllegrexContext &ctx) {
        if (media().output2_channel >= 0) {
            media().audio[static_cast<std::size_t>(media().output2_channel)].reserved = false;
            media().output2_channel = -1;
        }
        kernel().finish(ctx, 0u);
    });
    // sceAudioOutput2OutputBlocking(volume, buffer).
    hle.add("sceAudio", "sceAudioOutput2OutputBlocking", [](Runtime &rt, AllegrexContext &ctx) {
        if (media().output2_channel < 0) {
            kernel().finish(ctx, 0x80260002u);
            return;
        }
        const std::uint32_t volume = arg(ctx, 0);
        const std::uint32_t buffer = arg(ctx, 1);
        ctx.set_gpr(4, static_cast<std::uint32_t>(media().output2_channel));
        ctx.set_gpr(5, volume);
        ctx.set_gpr(6, volume);
        ctx.set_gpr(7, buffer);
        audio_output(rt, ctx);
    });

    hle.add("sceSasCore", "__sceSasInit", [](Runtime &, AllegrexContext &ctx) {
        audio::sas_core(arg(ctx, 0)).init(arg(ctx, 1), arg(ctx, 2), arg(ctx, 3));
        kernel().finish(ctx, 0u);
    });
    hle.add("sceSasCore", "__sceSasSetVoice", [](Runtime &, AllegrexContext &ctx) {
        if (trace_sas())
            std::cerr << "[sas] voice " << arg(ctx, 1) << " vag=" << psprecomp::hex32(arg(ctx, 2)) << " size=" << arg(ctx, 3)
                      << " loop=" << arg(ctx, 4) << "\n";
        audio::sas_core(arg(ctx, 0)).set_voice(arg(ctx, 1), arg(ctx, 2), arg(ctx, 3), arg(ctx, 4) != 0u);
        kernel().finish(ctx, 0u);
    });
    hle.try_add("sceSasCore", "__sceSasSetVoicePCM", [](Runtime &, AllegrexContext &ctx) {
        audio::sas_core(arg(ctx, 0)).set_voice_pcm(arg(ctx, 1), arg(ctx, 2), arg(ctx, 3),
                                                   static_cast<std::int32_t>(arg(ctx, 4)));
        kernel().finish(ctx, 0u);
    });
    // __sceSasSetNoise(core, voice, clock): the voice plays the noise
    // generator at that clock instead of a sample, from its next key on.
    hle.try_add("sceSasCore", "__sceSasSetNoise", [](Runtime &, AllegrexContext &ctx) {
        audio::sas_core(arg(ctx, 0)).set_noise(arg(ctx, 1), arg(ctx, 2));
        if (portablekit::env("TRACE_AUDIO") != nullptr)
            std::cout << "[sas] noise voice " << arg(ctx, 1) << " clock " << arg(ctx, 2) << "\n";
        kernel().finish(ctx, 0u);
    });
    hle.add("sceSasCore", "__sceSasSetPitch", [](Runtime &, AllegrexContext &ctx) {
        audio::sas_core(arg(ctx, 0)).set_pitch(arg(ctx, 1), arg(ctx, 2));
        kernel().finish(ctx, 0u);
    });
    hle.add("sceSasCore", "__sceSasSetVolume", [](Runtime &, AllegrexContext &ctx) {
        audio::sas_core(arg(ctx, 0)).set_volume(arg(ctx, 1), static_cast<std::int32_t>(arg(ctx, 2)),
                                                static_cast<std::int32_t>(arg(ctx, 3)));
        kernel().finish(ctx, 0u);
    });
    hle.add("sceSasCore", "__sceSasSetSimpleADSR", [](Runtime &, AllegrexContext &ctx) {
        audio::sas_core(arg(ctx, 0)).set_simple_adsr(arg(ctx, 1), arg(ctx, 2), arg(ctx, 3));
        kernel().finish(ctx, 0u);
    });
    hle.add("sceSasCore", "__sceSasSetKeyOn", [](Runtime &, AllegrexContext &ctx) {
        if (trace_sas()) std::cerr << "[sas] key on " << arg(ctx, 1) << "\n";
        audio::sas_core(arg(ctx, 0)).key_on(arg(ctx, 1));
        kernel().finish(ctx, 0u);
    });
    hle.add("sceSasCore", "__sceSasSetKeyOff", [](Runtime &, AllegrexContext &ctx) {
        if (trace_sas()) std::cerr << "[sas] key off " << arg(ctx, 1) << "\n";
        audio::sas_core(arg(ctx, 0)).key_off(arg(ctx, 1));
        kernel().finish(ctx, 0u);
    });
    hle.try_add("sceSasCore", "__sceSasSetPause", [](Runtime &, AllegrexContext &ctx) {
        audio::sas_core(arg(ctx, 0)).set_pause(arg(ctx, 1), arg(ctx, 2) != 0u);
        kernel().finish(ctx, 0u);
    });
    // __sceSasSetADSR(core, voice, flag, attack, decay, sustain, release) and
    // __sceSasSetADSRmode with the same arguments: the explicit envelope's
    // rates and curves, the stages `flag` names. __sceSasSetSL(core, voice,
    // level): its sustain level.
    hle.try_add("sceSasCore", "__sceSasSetADSR", [](Runtime &, AllegrexContext &ctx) {
        const std::array<std::int32_t, 4> rates{static_cast<std::int32_t>(arg(ctx, 3)), static_cast<std::int32_t>(arg(ctx, 4)),
                                                static_cast<std::int32_t>(arg(ctx, 5)), static_cast<std::int32_t>(arg(ctx, 6))};
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).set_adsr_rates(arg(ctx, 1), arg(ctx, 2), rates));
    });
    hle.try_add("sceSasCore", "__sceSasSetADSRmode", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).set_adsr_curves(
                                 arg(ctx, 1), arg(ctx, 2), {arg(ctx, 3), arg(ctx, 4), arg(ctx, 5), arg(ctx, 6)}));
    });
    hle.try_add("sceSasCore", "__sceSasSetSL", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).set_sustain_level(arg(ctx, 1), static_cast<std::int32_t>(arg(ctx, 2))));
    });
    // __sceSasGetAllEnvelopeHeights(core, heights): 32 words, one per voice.
    hle.try_add("sceSasCore", "__sceSasGetAllEnvelopeHeights", [](Runtime &rt, AllegrexContext &ctx) {
        auto &core = audio::sas_core(arg(ctx, 0));
        for (std::uint32_t voice = 0; voice < audio::kSasMaxVoices; ++voice)
            rt.memory().store32(arg(ctx, 1) + voice * 4u, static_cast<std::uint32_t>(core.envelope_height(voice)));
        kernel().finish(ctx, 0u);
    });
    hle.try_add("sceSasCore", "__sceSasGetGrain", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).grain());
    });
    hle.try_add("sceSasCore", "__sceSasSetGrain", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).set_grain(arg(ctx, 1)));
    });
    hle.try_add("sceSasCore", "__sceSasSetOutputmode", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).set_output_mode(arg(ctx, 1)));
    });
    hle.try_add("sceSasCore", "__sceSasGetPauseFlag", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).pause_flag());
    });
    hle.try_add("sceSasCore", "__sceSasGetEnvelopeHeight", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, static_cast<std::uint32_t>(audio::sas_core(arg(ctx, 0)).envelope_height(arg(ctx, 1))));
    });
    // __sceSasGetAllEnvelopeHeights(core, heights): every voice's envelope
    // height, 32 words. Stubbed, the game read back whatever the buffer held.
    hle.try_add("sceSasCore", "__sceSasGetAllEnvelopeHeights", [](Runtime &rt, AllegrexContext &ctx) {
        const audio::SasCore &sas = audio::sas_core(arg(ctx, 0));
        const std::uint32_t heights = arg(ctx, 1);
        auto &memory = rt.memory();
        if (memory.contains(heights, audio::kSasMaxVoices * 4u))
            for (std::uint32_t voice = 0; voice < audio::kSasMaxVoices; ++voice)
                memory.store32(heights + voice * 4u, static_cast<std::uint32_t>(sas.envelope_height(voice)));
        kernel().finish(ctx, 0u);
    });
    hle.try_add("sceSasCore", "__sceSasGetPauseFlag", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).pause_flags());
    });
    // Reverb is not modelled, so the sends are accepted and dropped.
    for (const char *name : {"__sceSasRevType", "__sceSasRevParam", "__sceSasRevEVOL", "__sceSasRevVON"})
        hle.add("sceSasCore", name, [](Runtime &, AllegrexContext &ctx) { kernel().finish(ctx, 0u); });
    hle.add("sceSasCore", "__sceSasGetOutputmode", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, audio::sas_core(arg(ctx, 0)).output_mode());
    });
    hle.add("sceSasCore", "__sceSasGetEndFlag", [](Runtime &, AllegrexContext &ctx) {
        const std::uint32_t flags = audio::sas_core(arg(ctx, 0)).end_flag();
        static std::uint32_t last = 0u;
        if (trace_sas() && flags != last) std::cerr << "[sas] end flags " << psprecomp::hex32(flags) << "\n";
        last = flags;
        kernel().finish(ctx, flags);
    });
    hle.add("sceSasCore", "__sceSasCore", [](Runtime &rt, AllegrexContext &ctx) {
        sas_render(rt, arg(ctx, 0), arg(ctx, 1), false, 0u, 0u);
        kernel().finish(ctx, 0u);
    });
    hle.try_add("sceSasCore", "__sceSasCoreWithMix", [](Runtime &rt, AllegrexContext &ctx) {
        sas_render(rt, arg(ctx, 0), arg(ctx, 1), true, arg(ctx, 2), arg(ctx, 3));
        kernel().finish(ctx, 0u);
    });
}

} // namespace

void initialize_renderer() {
#if defined(PORTABLEKIT_HAS_RENDERER)
    (void)ensure_renderer();
#else
    std::cout << "Renderer: not built\n";
#endif
}

// A picture the CPU wrote straight into a VRAM framebuffer (the movie
// player decoding into the display buffers, as God of War's does): the
// renderer keeps each framebuffer on the GPU, so the pixels go to that
// framebuffer's target, and what the GE draws afterwards (subtitles) lands
// on top. 32-bit pixels only. <prefix>_NO_VRAM_UPLOAD turns it off.
void show_cpu_picture_in_vram(Runtime &rt, std::uint32_t address, std::uint32_t width, std::uint32_t height,
                              std::uint32_t stride, std::uint32_t pixel_mode) {
#if defined(PORTABLEKIT_HAS_RENDERER)
    static const bool off = portablekit::env("NO_VRAM_UPLOAD") != nullptr;
    if (off || (address & 0x1F000000u) != kEdramBase || !media().renderer || !media().renderer->available()) return;
    if (pixel_mode != 3u) {
        log_once("vram-upload-format", "[mpeg] a picture decoded into VRAM in a 16-bit format is not shown");
        return;
    }
    const std::size_t bytes = static_cast<std::size_t>(stride) * height * 4u;
    // On a PSP the movie's picture lands after what the GE was given before.
    ge_wait_for_worker();
    media().renderer->upload_frame(address | kEdramBase, rt.memory().raw_pointer(address, bytes), width, height, stride);
#else
    (void)rt, (void)address, (void)width, (void)height, (void)stride, (void)pixel_mode;
#endif
}

void register_media(HleRegistrar &hle) {
    initialize_renderer();
    register_display_ctrl(hle);
    register_vblank_waits(hle);
    register_ge(hle);
    register_audio(hle);
}

#if defined(PORTABLEKIT_HAS_RENDERER)
gpu::VulkanRenderer *active_renderer() {
    return media().renderer && media().renderer->available() ? media().renderer.get() : nullptr;
}

gpu::VulkanRenderer *ensure_renderer() {
    static bool tried = false;
    if (tried) return active_renderer();
    tried = true;
    if (portablekit::env("NO_RENDER") != nullptr) {
        std::cout << "Renderer: disabled by " << portablekit::env_name("NO_RENDER") << "\n";
        return nullptr;
    }
    auto renderer = std::make_unique<gpu::VulkanRenderer>();
    std::string error;
    gpu::RendererConfig config;
    // Tells windows apart when several instances run side by side, e.g. two
    // players testing ad hoc play on one machine.
    if (const char *title = portablekit::env("WINDOW_TITLE"); title != nullptr && *title != '\0')
        config.title = title;
    if (!renderer->initialize(config, error)) {
        std::cerr << "Renderer: unavailable (" << error << ")\n";
        // Running on without a window looks to a player like the game never
        // started (and keeps playing sound with nothing on screen), so say
        // what failed and stop. <prefix>_HEADLESS_OK keeps running headless.
        if (portablekit::env("HEADLESS_OK") != nullptr) return nullptr;
        const std::string message =
            std::string(portablekit::game().project_name) + " could not start its graphics.\n\n" + error +
            "\n\nThe game draws with Vulkan. Update the graphics driver (from the GPU maker: NVIDIA, AMD or "
            "Intel). On a laptop with two GPUs, make sure the dedicated one is enabled and its driver is "
            "installed.\n\nDetails are in log.txt next to the game's settings.";
        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, portablekit::game().project_name, message.c_str(),
                                       nullptr);
        std::fflush(nullptr);
        std::_Exit(5);
    }
    media().renderer = std::move(renderer);
    ui::attach(*media().renderer);
    // Frame interpolation presents between flips: while the kernel waits for
    // real time, and while the game's code runs.
    // While a display list draws on its own thread the renderer is that
    // thread's; the presents wait for the next idle moment or the flip.
    kernel().set_idle_hook([](std::chrono::steady_clock::time_point wake) {
        if (GeWorker *worker = ge_worker(); worker != nullptr && !worker->idle()) return;
        if (gpu::VulkanRenderer *active = active_renderer()) active->present_until(wake);
    });
    kernel().set_poll_hook([] {
        if (GeWorker *worker = ge_worker(); worker != nullptr && !worker->idle()) return;
        if (gpu::VulkanRenderer *active = active_renderer()) active->present_due();
    });
    return media().renderer.get();
}
#endif

} // namespace portablekit
