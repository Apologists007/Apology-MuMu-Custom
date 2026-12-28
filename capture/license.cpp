#include <apology/staging.hpp>

extern "C" int apology_capture_authorized() noexcept
{
    using namespace apology::licensing;
    try {
        const Client client(staging_config(false));
        return client.check(Feature::capture).status == Status::allowed;
    } catch (...) {
        return 0;
    }
}
