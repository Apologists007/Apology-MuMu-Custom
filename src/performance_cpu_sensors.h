#pragma once

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

namespace performance {

inline bool pawnIoInstalled() {
    const QSettings service(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Services\\PawnIO"),
                            QSettings::NativeFormat);
    return service.contains("ImagePath");
}

inline QString sensorReason() {
    return pawnIoInstalled()
        ? QStringLiteral("LibreHardwareMonitor не получил этот датчик. Он может отсутствовать или быть недоступен в текущем сеансе.")
        : QStringLiteral("Драйвер PawnIO не установлен. Без него датчики CPU могут быть недоступны.");
}

class CpuSensors {
public:
    explicit CpuSensors(const Options &options) {
        for (unsigned i=0;i<fields.size();++i)
            if (options.has(fields[i])) requested|=1u<<i;
    }

    ~CpuSensors() {
        if (process.state()==QProcess::NotRunning) return;
        process.closeWriteChannel();
        if (!process.waitForFinished(300)) {
            process.kill();
            process.waitForFinished(1000);
        }
    }

    void sample(Sample &result) {
        if (!requested) return;
        if (!started) start();
        if (process.state()==QProcess::NotRunning) {
            result.cpuSensorStatus=reason.isEmpty()?sensorReason():reason;
            return;
        }
        if (!awaiting) {
            const auto request=QByteArray::number(requested)+'\n';
            if (process.write(request)!=request.size()) {
                result.cpuSensorStatus=QStringLiteral("Не удалось запросить датчики CPU.");
                return;
            }
            awaiting=true;
            requestAge.start();
        }
        if (!process.canReadLine()) process.waitForReadyRead(275);
        if (!process.canReadLine()) {
            result.cpuSensorStatus=requestAge.elapsed()<4000
                ? QStringLiteral("Ожидание LibreHardwareMonitor…") : sensorReason();
            return;
        }
        const auto bytes=process.readLine(4096);
        awaiting=false;
        if (!bytes.endsWith('\n')) {
            process.kill();
            reason=QStringLiteral("LibreHardwareMonitor вернул некорректный ответ.");
            result.cpuSensorStatus=reason;
            return;
        }
        const auto data=QJsonDocument::fromJson(bytes).object();
        bool any=false;
        for (unsigned i=0;i<fields.size();++i) {
            if (!(requested&(1u<<i))) continue;
            const auto value=data.value(names[i]);
            if (!value.isDouble()) continue;
            any=true;
            const double raw=value.toDouble();
            if (fields[i]==CpuThrottle) result.values[fields[i]]=raw>0?QStringLiteral("да"):QStringLiteral("нет");
            else if (fields[i]==CpuClock) result.values[fields[i]]=number(raw,2)+QStringLiteral(" ГГц");
            else if (fields[i]==CpuWatts) result.values[fields[i]]=number(raw,1)+QStringLiteral(" Вт");
            else result.values[fields[i]]=number(raw)+QStringLiteral(" °C");
        }
        result.cpuSensorStatus=any
            ? QStringLiteral("Доступные значения получены из LibreHardwareMonitor. Остальные датчики не вернули данных.")
            : sensorReason();
    }

private:
    void start() {
        started=true;
        const auto root=QCoreApplication::applicationDirPath()+"/hardware-monitor";
        const auto dll=root+"/ApologySensors.dll";
        const auto dotnet=qEnvironmentVariable("ProgramFiles")+QStringLiteral("/dotnet/dotnet.exe");
        if (!QFileInfo::exists(dll) || !QFileInfo::exists(dotnet)) {
            reason=QStringLiteral("Не найден LibreHardwareMonitor или среда .NET 10.");
            return;
        }
        process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags|=CREATE_NO_WINDOW;
        });
        process.setStandardErrorFile(QProcess::nullDevice());
        process.setProgram(dotnet);
        process.setArguments({dll});
        process.start();
        if (!process.waitForStarted(400))
            reason=QStringLiteral("Не удалось запустить службу датчиков LibreHardwareMonitor.");
    }

    static constexpr std::array<Metric,5> fields{CpuTemp,CpuWatts,CpuClock,CpuHotCore,CpuThrottle};
    static constexpr const char *names[]{"package","watts","ghz","hottest","throttle"};
    QProcess process;
    QElapsedTimer requestAge;
    QString reason;
    unsigned requested=0;
    bool started=false,awaiting=false;
};

} // namespace performance
