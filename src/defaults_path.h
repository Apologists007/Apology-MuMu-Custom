#pragma once

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#if __has_include("apology_defaults_digest.h")
#include "apology_defaults_digest.h"
#else
inline constexpr char apologyDefaultsSha256[] = "";
#endif

inline QString defaultAsset(const QString &relative)
{
    return QCoreApplication::applicationDirPath() + "/ApologyDefaults/" + relative;
}

inline bool verifyDefaultFiles(const QString &prefix)
{
    QFile inventory(defaultAsset("inventory.json"));
    if (!inventory.open(QIODevice::ReadOnly) || inventory.size() > 1024 * 1024) return false;
    const auto bytes = inventory.readAll();
    if (QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != apologyDefaultsSha256)
        return false;
    const auto files = QJsonDocument::fromJson(bytes).object();
    QSet<QString> expected;
    const auto root = QDir(defaultAsset(""));
    for (auto item = files.begin(); item != files.end(); ++item) {
        if (!item.key().startsWith(prefix)) continue;
        QFile file(root.filePath(item.key()));
        const QFileInfo info(file);
        if (info.isSymLink() || info.isJunction() ||
            !info.canonicalFilePath().startsWith(root.canonicalPath() + '/', Qt::CaseInsensitive) ||
            !file.open(QIODevice::ReadOnly)) return false;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&file) || hash.result().toHex() != item.value().toString().toLatin1()) return false;
        expected.insert(item.key());
    }
    if (expected.isEmpty()) return false;
    if (!prefix.endsWith('/')) return expected.size() == 1 && expected.contains(prefix);
    QDirIterator installed(root.filePath(prefix), QDir::Files | QDir::System | QDir::Hidden, QDirIterator::Subdirectories);
    while (installed.hasNext())
        if (!expected.remove(root.relativeFilePath(installed.next()))) return false;
    return expected.isEmpty();
}
