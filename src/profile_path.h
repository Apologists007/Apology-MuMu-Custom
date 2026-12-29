#pragma once

#include <QDir>
#include <QStandardPaths>

inline QString profileFile(const QDir &data =
        QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))) {
    const QDir current(data.filePath("Apology"));
    const QDir legacy(data.filePath("XantaresSettingsLab"));
    return (!current.exists() && legacy.exists() ? legacy : current).filePath("profiles.ini");
}
