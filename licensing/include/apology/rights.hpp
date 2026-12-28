#pragma once

#include "licensing.hpp"
#include <Windows.h>
#include <atomic>
#include <algorithm>

namespace apology::licensing {

class Rights {
public:
    // Store the complete snapshot in one word, so a reader observes one decision.
    void publish(const Result &result) noexcept
    {
        const auto deadline = (std::min)(result.valid_until_tick, std::int64_t(GetTickCount64()) + 30000);
        const auto value = result.status == Status::allowed
            ? (std::uint64_t(deadline) << 8) | result.features : 0;
        snapshot.store(value, std::memory_order_release);
    }

    std::uint32_t features() const noexcept
    {
        const auto value = snapshot.load(std::memory_order_acquire);
        return value && GetTickCount64() < (value >> 8) ? std::uint32_t(value & 255u) : 0;
    }

    bool allows(Feature feature) const noexcept { return (features() & feature_bit(feature)) != 0; }

private:
    std::atomic<std::uint64_t> snapshot{0};
};

} // namespace apology::licensing
