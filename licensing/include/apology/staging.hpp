#pragma once

#include "licensing.hpp"
#include "windows_build.h"

namespace apology::licensing {

// Public trust parameters for the existing Apology Windows staging service.
inline Config staging_config(bool online)
{
    Config config;
    config.environment = Environment::staging;
    config.build = APOLOGY_WINDOWS_BUILD;
    config.root_kid = "root-staging-01";
    config.root_public_key = "8aTgIiwplkyhVOYUMSgQCGTyWTzxA2R1Aw2hM8Of4EA";
    config.embedded_keyset =
        "eyJhbGciOiJFZDI1NTE5IiwidHlwIjoiYXBvbG9neS1rZXlzZXQtdjEiLCJraWQiOiJyb290LXN0YWdpbmctMDEifQ.eyJ2IjoxLCJhdWQiOiJhcG9sb2d5LmxpY2Vuc2Uuc3RhZ2luZyIsImdlbmVyYXRpb24iOjEsImlhdCI6MTc5ODQ0NjEzMywiZXhwIjoxODA2MTM1NzkzLCJrZXlzIjpbeyJraWQiOiJsaWMtc3RhZ2luZy0wMSIsInB1YmxpY19rZXkiOiJ2RWlJajZyQXQwZmlLd2l4WTNmVG1aYlpaRmktNFk4RUxjRGFSbW9zMVVnIiwibm90X2JlZm9yZSI6MTc5ODQ0NjEzMywibm90X2FmdGVyIjoxODA2MTM1NzkzfV0sInJldm9rZWRfa2lkcyI6W119.W5B2hGcmsPC7XzADk7cN11AfYFBWP2IYrduI1icntNv87ZNGWM1Vt733JAZb0W73JI_--J7b7cv5Hb2vJIGpAA";
    if (online)
        config.transport = make_https_transport(L"https://apology-license-staging.apology-license-lab.workers.dev");
    return config;
}

} // namespace apology::licensing
