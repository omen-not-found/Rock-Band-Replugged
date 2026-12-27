#include "gpu/underlay.hpp"

#include <mutex>

namespace portablekit::gpu {
namespace {
std::mutex mutex;
std::shared_ptr<const UnderlayFrame> current;
std::uint64_t current_serial = 0u;
} // namespace

void set_underlay(std::shared_ptr<const UnderlayFrame> frame) {
    std::lock_guard lock(mutex);
    current = std::move(frame);
    ++current_serial;
}

std::shared_ptr<const UnderlayFrame> underlay(std::uint64_t &serial) {
    std::lock_guard lock(mutex);
    serial = current_serial;
    return current;
}

} // namespace portablekit::gpu
