#pragma once

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QXmlStreamReader>

#include "defaults_path.h"

struct AndroidConnection
{
    QString adb, serial;

    static AndroidConnection current()
    {
        const auto client = QCoreApplication::applicationDirPath();
        QFile native(client + "/Xantares.Native.json");
        QJsonObject settings;
        if (native.open(QIODevice::ReadOnly) && native.size() <= 64 * 1024)
            settings = QJsonDocument::fromJson(native.readAll()).object();

        const auto runtime = settings.value("RuntimeRoot").toString(
            qEnvironmentVariable("ProgramFiles") + "/XANTARES/XANTARESRuntime");
        const auto adb = QDir(runtime).filePath("nx_main/adb.exe");
        if (!QFileInfo(adb).isFile()) return {};

        const auto engine = settings.value("EngineData").toString(
            qEnvironmentVariable("ProgramData") + "/XANTARES/Engine/XANTARES15");
        const QDir machines(QDir(engine).filePath("vms"));
        QString serial;
        for (const auto &instance : machines.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile descriptor(machines.filePath(instance + '/' + instance + ".nemu"));
            if (!descriptor.open(QIODevice::ReadOnly) || descriptor.size() > 1024 * 1024) continue;
            QXmlStreamReader xml(&descriptor);
            while (!xml.atEnd()) {
                xml.readNext();
                if (!xml.isStartElement() || xml.name() != u"Forwarding") continue;
                const auto item = xml.attributes();
                if (item.value(u"name") != u"XANTARES_MANAGEMENT_ADB" ||
                    item.value(u"hostip") != u"127.0.0.1" || item.value(u"guestport") != u"5555") continue;
                bool valid = false;
                const auto port = item.value(u"hostport").toInt(&valid);
                if (!valid || port < 1 || port > 65535 || !serial.isEmpty()) return {};
                serial = QStringLiteral("127.0.0.1:%1").arg(port);
            }
            if (xml.hasError()) return {};
        }
        return {adb, serial};
    }
};

class TrainingInstall final : public QObject
{
public:
    explicit TrainingInstall(QObject *parent) : QObject(parent)
    {
        process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags |= CREATE_NO_WINDOW;
        });
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, &process, &QProcess::kill);
        connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) retry();
        });
        connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            timeout.stop();
            const auto output = process.readAllStandardOutput().trimmed();
            const bool ok = code == 0 && status == QProcess::NormalExit;
            switch (step) {
            case Step::connect: shell(Step::boot, {"shell", "getprop", "sys.boot_completed"}); break;
            case Step::boot:
                if (ok && output == "1") shell(Step::check, {"shell", "pm", "path", "com.apology.training"});
                else retry();
                break;
            case Step::check:
                if (ok && output.startsWith("package:")) {
                    if (desiredVersion) shell(Step::version, {"shell", "dumpsys", "package", "com.apology.training"});
                    else done = true;
                    break;
                }
                if (output.isEmpty() && verifyDefaultFiles("android/ApologyTraining.apk"))
                    shell(Step::install, {"install", defaultAsset("android/ApologyTraining.apk")});
                else retry();
                break;
            case Step::version: {
                const auto version = QRegularExpression(QStringLiteral(R"((?m)^\s*versionCode=([0-9]+)\b)"))
                    .match(QString::fromUtf8(output)).captured(1).toULongLong();
                if (!ok || !version) { retry(); break; }
                if (version >= desiredVersion) { done = true; break; }
                if (verifyDefaultFiles("android/"))
                    shell(Step::install, {"install", "-r", defaultAsset("android/ApologyTraining.apk")});
                else retry();
                break;
            }
            case Step::install:
                if (ok && output.endsWith("Success")) done = true;
                else {
                    const auto error = output + process.readAllStandardError();
                    if (error.contains("INSTALL_FAILED_UPDATE_INCOMPATIBLE") ||
                        error.contains("INSTALL_FAILED_VERSION_DOWNGRADE")) done = true;
                    else retry();
                }
                break;
            }
        });
    }

    void start()
    {
        if (!QFileInfo::exists(defaultAsset("android/ApologyTraining.apk"))) return;
        QFile version(defaultAsset("android/training-version.txt"));
        if (version.exists()) {
            if (!verifyDefaultFiles("android/") || !version.open(QIODevice::ReadOnly) || version.size() > 16) return;
            desiredVersion = version.readAll().trimmed().toULongLong();
            if (!desiredVersion) return;
        }
        QTimer::singleShot(2000, this, [this] { attempt(); });
    }

private:
    enum class Step { connect, boot, check, version, install };

    void attempt()
    {
        if (done) return;
        connection = AndroidConnection::current();
        if (connection.serial.isEmpty()) { retry(); return; }
        step = Step::connect;
        timeout.start(5000);
        process.start(connection.adb, {"connect", connection.serial});
    }

    void shell(Step next, QStringList args)
    {
        step = next;
        args.prepend(connection.serial);
        args.prepend("-s");
        timeout.start(next == Step::install ? 90000 : 5000);
        process.start(connection.adb, args);
    }

    void retry()
    {
        timeout.stop();
        if (++attempts < 45) QTimer::singleShot(5000, this, [this] { attempt(); });
    }

    AndroidConnection connection;
    QProcess process;
    QTimer timeout;
    Step step = Step::connect;
    int attempts = 0;
    qulonglong desiredVersion = 0;
    bool done = false;
};
