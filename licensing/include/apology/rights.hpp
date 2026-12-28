#pragma once

#include "licensing.hpp"
#include <atomic>

namespace apology::licensing {

class Rights {
public:
    // Each process starts locked. An unavailable network leaves an admitted session intact.
    void publish(const Result &result) noexcept
    {
        if (!result.online_verified) return;
        const bool allowed = result.status == Status::allowed && (result.features & feature_bit(Feature::core));
        snapshot.store(allowed ? result.features : 0, std::memory_order_release);
    }

    std::uint32_t features() const noexcept
    {
        return snapshot.load(std::memory_order_acquire);
    }

    bool allows(Feature feature) const noexcept { return (features() & feature_bit(feature)) != 0; }

private:
    std::atomic<std::uint32_t> snapshot{0};
};

} // namespace apology::licensing
