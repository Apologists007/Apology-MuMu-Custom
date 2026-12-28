#include <apology/obfuscation.hpp>
#include <apology/rights.hpp>
#include <apology/staging.hpp>

extern "C" APOLOGY_OBFUSCATE int apology_capture_authorized() noexcept
{
    using namespace apology::licensing;
    try {
        const Client client(staging_config(true));
        Rights rights;
        rights.publish(client.refresh_for_launch().get());
        return rights.allows(Feature::capture);
    } catch (...) {
        return 0;
    }
}
