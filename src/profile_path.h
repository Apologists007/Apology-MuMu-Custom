#pragma once

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

inline QString profileFile(const QDir &data =
        QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))) {
    const QDir current(data.filePath("Apology"));
    const QDir legacy(data.filePath("XantaresSettingsLab"));
    return (!QFileInfo::exists(current.filePath("profiles.ini")) &&
        QFileInfo::exists(legacy.filePath("profiles.ini")) ? legacy : current).filePath("profiles.ini");
}
