#include <apology/obfuscation.hpp>
#include <apology/rights.hpp>
#include <apology/licensing.hpp>

extern "C" APOLOGY_OBFUSCATE std::int64_t apology_capture_authorize_until() noexcept
{
    using namespace apology::licensing;
    try {
        const Client client(windows_release_config());
        Rights rights;
        const auto result = client.refresh_for_launch().get();
        rights.publish(result);
        return rights.allows(Feature::capture) ? result.valid_until_tick : 0;
    } catch (...) {
        return 0;
    }
}
