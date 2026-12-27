#pragma once

#include <thread>
#include <utility>

namespace portablekit {

// What a thread is for, where the system wants to be told. The Switch starts
// every thread on one CPU core at the lowest priority; elsewhere the system
// spreads them itself and place_thread() does nothing.
enum class ThreadRole {
    Drawing,   // the game waits for it every frame
    Decoding,  // a frame may wait for it
    Loading,   // nothing waits for it
    Rendering  // like Drawing, beside it (see DrawPipe in hle_media.cpp)
};
#if defined(__SWITCH__)
void place_thread(ThreadRole role);  // host/platform/switch_app.cpp
#else
inline void place_thread(ThreadRole) {}
#endif

// Starts a thread that runs on its own and is never joined: what
// std::thread(...).detach() does. libnx (the Switch) has no pthread_detach,
// so detach() throws there and the unjoined thread then ends the program;
// on the Switch the thread object is kept for the rest of the run instead.
template <class Function>
void start_background_thread(Function &&function) {
#if defined(__SWITCH__)
    (void)new std::thread(std::forward<Function>(function));
#else
    std::thread(std::forward<Function>(function)).detach();
#endif
}

} // namespace portablekit
