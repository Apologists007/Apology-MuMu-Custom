#pragma once

#include "../../licensing/include/apology/licensing.hpp"

namespace reshade::apology_rights {

#if defined(APOLOGY_WINDOWS_LICENSING)
void start() noexcept;
bool allows(::apology::licensing::Feature feature) noexcept;
#else
// Standalone upstream ReShade builds have no Apology entitlements.
inline void start() noexcept {}
inline bool allows(::apology::licensing::Feature) noexcept { return false; }
#endif

} // namespace reshade::apology_rights
