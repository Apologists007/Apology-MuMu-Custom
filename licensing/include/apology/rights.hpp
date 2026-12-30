#pragma once

#include "licensing.hpp"
#include <atomic>

namespace apology::licensing {

std::int64_t session_tick() noexcept;

class Rights {
public:
    // Each process starts locked. An unavailable network leaves an admitted session intact.
    void publish(const Result &result) noexcept
    {
        if (!result.online_verified) return;
        const bool allowed = result.status == Status::allowed && (result.features & feature_bit(Feature::core));
        deadline.store(allowed ? result.valid_until_tick : 0, std::memory_order_relaxed);
        snapshot.store(allowed ? result.features : 0, std::memory_order_release);
    }

    std::uint32_t features() const noexcept
    {
        const auto mask = snapshot.load(std::memory_order_acquire);
        return mask && session_tick() < deadline.load(std::memory_order_relaxed) ? mask : 0;
    }

    bool allows(Feature feature) const noexcept { return (features() & feature_bit(feature)) != 0; }

private:
    std::atomic<std::uint32_t> snapshot{0};
    std::atomic<std::int64_t> deadline{0};
};

} // namespace apology::licensing
