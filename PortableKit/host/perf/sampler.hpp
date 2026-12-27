#pragma once

namespace portablekit::perf {

// <prefix>_TRACE_SAMPLE: a sampling profiler for the thread that calls this.
// Every millisecond it stops that thread, notes where it is and a few of its
// callers, and every five seconds prints the most frequent functions as
// [sample] lines: "self" counts the function the thread was in, "caller" the
// first and second frames above it. Names come from the executable's debug
// information, so build with it (/Zi and /DEBUG on Windows) or the lines show
// bare addresses. Windows x64 only; elsewhere it does nothing. Starting it
// twice does nothing. The value 1 samples the emulation thread, "ge" the
// display list thread and "draw" the drawing thread beside it (`which` names
// the caller).
void start_sampler_for_this_thread(const char *which = "");

} // namespace portablekit::perf
