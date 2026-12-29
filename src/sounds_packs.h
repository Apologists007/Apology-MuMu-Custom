#pragma once

#include "sounds_core.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUuid>
#include <QStringList>
#include <memory>

namespace apology_sounds {
inline QString deviceDirectory(Device d) {return d==Device::Keyboard ? "keyboard" : "mouse";}
inline QString defaultPack(Device d) {return d==Device::Keyboard ? "creamy" : "soft-click";}
struct PackEntry {QString id,name;};
inline QList<PackEntry> builtinPacks(Device d) {
    if (d==Device::Keyboard) return {{"creamy","Creamy"},{"thocky","Thocky"},{"clacky","Clacky"},{"silent","Silent"}};
    return {{"soft-click","Soft Click"},{"crisp-click","Crisp Click"},{"deep-click","Deep Click"},{"silent-click","Silent Click"}};
}
inline bool validPackId(const QString &id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[a-z0-9][a-z0-9-]{0,63}\\z"));
    return pattern.match(id).hasMatch();
}
inline QString sampleFile(Category c,Edge e,unsigned variant) {
    return QStringLiteral("%1-%2-%3.wav").arg(QString::fromLatin1(categoryName(c)),
        e==Edge::Down ? QStringLiteral("down") : QStringLiteral("up")).arg(variant,2,10,QLatin1Char('0'));
}
struct Pack {
    using Variants=std::vector<Sample>;
    std::array<std::array<Variants,2>,categoryCount> samples;
    QString name;
    QStringList files;
};
inline bool isLinked(const QFileInfo &info) {
    return info.isSymLink() || info.isJunction();
}
inline QByteArray readPackFile(const QFileInfo &info,qint64 limit) {
    QFile file(info.filePath());
    if (isLinked(info) || !info.isFile() || !file.open(QIODevice::ReadOnly) || file.size()>limit) return {};
    const auto bytes=file.read(limit+1);
    return bytes.size()<=limit && file.atEnd() && file.error()==QFileDevice::NoError ? bytes : QByteArray{};
}
inline bool savePackFile(const QString &stage,const QString &name,const QByteArray &bytes,QString &error) {
    if (stage.isEmpty()) return true;
    QFile file(QDir(stage).filePath(name));
    if (file.open(QIODevice::WriteOnly|QIODevice::NewOnly) && file.write(bytes)==bytes.size() && file.flush())
        return true;
    error=QStringLiteral("Не удалось сохранить %1").arg(name);
    return false;
}
inline bool parseManifest(const QString &directory,Device d,QString &name,QString &error,const QString &stage={}) {
    const auto bytes=readPackFile(QFileInfo(QDir(directory).filePath("pack.json")),4096);
    if (bytes.isEmpty()) {
        error=QStringLiteral("Отсутствует корректный pack.json."); return false;
    }
    QJsonParseError parse;
    const auto doc=QJsonDocument::fromJson(bytes,&parse);
    const auto object=doc.object();
    name=object.value("name").toString().trimmed();
    if (parse.error!=QJsonParseError::NoError || !doc.isObject() ||
        object.value("schema").toInt()!=1 || object.value("device").toString()!=deviceDirectory(d) ||
        name.isEmpty() || name.size()>64 || name.contains(QRegularExpression("[\\x00-\\x1f]"))) {
        error=QStringLiteral("Некорректная схема, тип устройства или имя набора."); return false;
    }
    return savePackFile(stage,"pack.json",bytes,error);
}
inline std::unique_ptr<Pack> loadPack(const QString &directory,Device d,QString &error,const QString &stage={}) {
    auto pack=std::make_unique<Pack>();
    if (isLinked(QFileInfo(directory))) {error=QStringLiteral("Символические ссылки не поддерживаются."); return {};}
    if (!parseManifest(directory,d,pack->name,error,stage)) return {};
    for (unsigned index=firstCategory(d);index<firstCategory(d)+5;++index) {
        for (unsigned e=0;e<2;++e) {
            auto &variants=pack->samples[index][e];
            bool gap=false;
            for (unsigned v=1;v<=variantLimit;++v) {
                const QString filename=sampleFile(Category(index),Edge(e),v);
                const QFileInfo info(QDir(directory).filePath(filename));
                if (!info.exists() && !isLinked(info)) {gap=true; continue;}
                if (gap) {
                    error=QStringLiteral("Нарушен порядок вариантов: %1").arg(filename); return {};
                }
                const auto bytes=readPackFile(info,maxSamples*2+4096);
                Sample sample;
                if (!decodeWave(reinterpret_cast<const std::uint8_t *>(bytes.constData()),std::size_t(bytes.size()),sample)) {
                    error=QStringLiteral("Неверный WAV: %1 (PCM16, mono, 48 kHz, 5–350 ms)").arg(filename); return {};
                }
                if (!savePackFile(stage,filename,bytes,error)) return {};
                variants.push_back(std::move(sample));
                pack->files.append(filename);
            }
            if (variants.size()<2) {
                error=QStringLiteral("Нужны минимум две вариации: %1").arg(sampleFile(Category(index),Edge(e),1));
                return {};
            }
        }
    }
    return pack;
}
inline QList<PackEntry> listPacks(const QString &root,Device d) {
    auto result=builtinPacks(d);
    const QDir directory(QDir(root).filePath(deviceDirectory(d)));
    if (isLinked(QFileInfo(root)) || isLinked(QFileInfo(directory.path()))) return result;
    for (const auto &info:directory.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Name)) {
        const auto id=info.fileName();
        if (isLinked(info) || !validPackId(id)) continue;
        bool known=false;
        for (const auto &entry:result) if (entry.id==id) {known=true; break;}
        if (known) continue;
        QString name,error;
        if (parseManifest(info.filePath(),d,name,error)) result.append({id,name});
    }
    return result;
}
// Import an explicit local directory, never extract an archive or follow a
// path from the manifest. Validate before atomically publishing a new ID.
inline QString importPack(const QString &root,const QString &source,Device d,QString &error) {
    const auto parent=QDir(root).filePath(deviceDirectory(d));
    if (isLinked(QFileInfo(root)) || isLinked(QFileInfo(parent)) || !QDir().mkpath(parent)) {error=QStringLiteral("Не удалось создать каталог наборов."); return {};}
    QTemporaryDir stage(QDir(parent).filePath(".import-XXXXXX"));
    if (!stage.isValid()) {error=QStringLiteral("Не удалось создать временный каталог."); return {};}
    const auto id="user-"+QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    // Publish only the exact bounded bytes already validated in memory.
    if (!loadPack(source,d,error,stage.path())) return {};
    if (!QDir(parent).rename(QFileInfo(stage.path()).fileName(),id)) {
        error=QStringLiteral("Не удалось сохранить набор."); return {};
    }
    stage.setAutoRemove(false);
    return id;
}
} // namespace apology_sounds
