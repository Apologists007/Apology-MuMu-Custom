#pragma once
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QWidget>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <windows.h>
#include "profile_path.h"

namespace equalizer {

// AudioPage retains the user's curve separately, even while a built-in preset is active.
// The host resolves preset indices 0..3 to its own gains when building the audio command.
struct State {
    bool enabled;
    int preset;
    std::array<double,10> bands;
    double preamp;

    bool valid() const {
        if (preset<0 || preset>4 || !std::isfinite(preamp) || preamp < -12 || preamp > 6) return false;
        for (double db:bands) if (!std::isfinite(db) || std::abs(db)>12) return false;
        return true;
    }

    QVariantList encode() const {
        QVariantList values{enabled,preset,preamp};
        for (double db:bands) values.append(db);
        return values;
    }

    static std::optional<State> decode(const QVariantList &values) {
        if (values.size()!=13 || (values[0].toString()!="true" && values[0].toString()!="false")) return {};
        bool ok=false;
        State result{};
        result.enabled=values[0].toBool();
        result.preset=values[1].toInt(&ok);
        if (!ok) return {};
        result.preamp=values[2].toDouble(&ok);
        if (!ok) return {};
        for (int i=0;i<10;++i) {
            result.bands[i]=values[i+3].toDouble(&ok);
            if (!ok) return {};
        }
        if (!result.valid()) return {};
        return result;
    }
};
static_assert(sizeof(State)==96 && offsetof(State,bands)==8 && offsetof(State,preamp)==88);

class Controller final : public QObject {
public:
    explicit Controller(const QString &file=profileFile()) : settings(file,QSettings::IniFormat) {
        QFile exe(QCoreApplication::applicationFilePath());
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!exe.open(QIODevice::ReadOnly) || !hash.addData(&exe) ||
            hash.result().toHex()!="88e9aee0fcf33469e4785a7d17e2a58f2aa37e14fc8bebf121e4eb047408b3ef") return;
        base=quintptr(GetModuleHandleW(nullptr));
        saved=State::decode(settings.value(key).toList());
        // Update the host's own preference cache before its Android startup command.
        // Writing HKCU alone would leave an already cached value in place.
        if (saved) publish(*saved);
        debounce.setSingleShot(true);
        connect(&debounce,&QTimer::timeout,this,[this] {capture();});
        connect(qApp,&QCoreApplication::aboutToQuit,this,[this] {capture();});
    }

    void handle(QWidget *widget,QEvent::Type type) {
        if (!base) return;
        if (type==QEvent::Show && isPage(widget)) {
            page=widget;
            if (saved) publish(*saved);
            // Reload the native controls and submit the same command as a live edit.
            reinterpret_cast<void(*)(QWidget *)>(base+0xb99f0)(page);
            reinterpret_cast<void(*)(QWidget *)>(base+0xb9ff0)(page);
            debounce.start(120);
        } else if (page && type==QEvent::Hide && page==widget) {
            debounce.stop();
            capture();
            page.clear();
        } else if (page && (type==QEvent::MouseButtonRelease || type==QEvent::KeyRelease ||
                   type==QEvent::Wheel) && (widget==page || page->isAncestorOf(widget))) {
            debounce.start(120);
        }
    }

private:
    bool isPage(QWidget *widget) const {
        // AudioPage inherits SettingsPage's metaobject. Verify its exact class before
        // touching the embedded model or invoking either private member function.
        quintptr table=0;
        std::memcpy(&table,static_cast<const void *>(widget),sizeof(table));
        return table==base+0x25b578 && widget->findChild<QWidget *>("AudioEqualizerGraph");
    }

    void publish(const State &state) {
        reinterpret_cast<void(*)(const State *,bool)>(base+0xb4bc0)(&state,true);
    }

    void capture() {
        if (!page || !isPage(page)) return;
        State current{};
        std::memcpy(&current,reinterpret_cast<const char *>(page.data())+0x60,sizeof(current));
        if (!current.valid() || (saved && current.encode()==saved->encode())) return;
        settings.setValue(key,current.encode());
        settings.sync();
        if (settings.status()==QSettings::NoError) saved=current;
        else saved.reset(); // Let the host keep its edit if the backup could not be written.
    }

    const QString key=QStringLiteral("audio/equalizerV1");
    QSettings settings;
    QPointer<QWidget> page;
    QTimer debounce;
    std::optional<State> saved;
    quintptr base=0;
};
} // namespace equalizer
