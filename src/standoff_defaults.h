#pragma once

#include <QFile>

#include "../release/standoff-defaults.hpp"
#include "defaults_path.h"

inline void initializeStandoffControls()
{
    QByteArray controls;
    if (verifyDefaultFiles("standoff-controls.json")) {
        QFile file(defaultAsset("standoff-controls.json"));
        if (file.open(QIODevice::ReadOnly)) controls = file.readAll();
    }
    seed_standoff_controls({controls.constData(), static_cast<size_t>(controls.size())});
}
