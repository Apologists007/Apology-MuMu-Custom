#pragma once

#include "defaults_path.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

namespace performance {

inline bool pawnIoInstalled() {
    const QString uninstall=QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO");
    return !QSettings(uninstall,QSettings::Registry64Format).allKeys().isEmpty() ||
           !QSettings(uninstall,QSettings::Registry32Format).allKeys().isEmpty();
}
inline QString sensorReason() {
    return pawnIoInstalled()
        ? QStringLiteral("LibreHardwareMonitor: датчик отсутствует или недоступен в текущем сеансе.")
        : QStringLiteral("PawnIO не установлен; датчики CPU могут быть недоступны.");
}

// One demand-driven helper for CPU and missing GPU sensors. NVML/PDH remain primary.
class CpuSensors {
public:
    explicit CpuSensors(const Options &options) : options(options) {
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
        unsigned gpu=0;
        if (result.gpuUniqueName) for (unsigned i=0;i<gpuFields.size();++i)
            if (options.has(gpuFields[i]) && result.values[gpuFields[i]].isEmpty()) gpu|=1u<<i;
        if (!requested && !gpu && !awaiting) return;
        if (process.state()==QProcess::NotRunning && (!restart.isValid() || restart.elapsed()>=10000)) {
            awaiting=false;
            start();
        }
        if (process.state()==QProcess::NotRunning) {
            result.cpuSensorStatus=reason.isEmpty()?sensorReason():reason;
            return;
        }
        if (!awaiting) {
            // Keep the original numeric protocol for CPU-only requests (old helper works).
            const auto request=(gpu ? QJsonDocument(QJsonObject{
                {"cpu",int(requested)},{"gpu",int(gpu)},{"vendor",int(result.gpuVendor)},{"name",result.gpuName}
            }).toJson(QJsonDocument::Compact) : QByteArray::number(requested))+'\n';
            if (process.write(request)!=request.size()) {
                fail(QStringLiteral("Не удалось запросить датчики."));
                result.cpuSensorStatus=reason;
                return;
            }
            requestGpuKey=result.gpuKey;
            requestGpu=gpu;
            awaiting=true;
            requestAge.start();
        }
        if (!process.canReadLine()) process.waitForReadyRead(150);
        if (!process.canReadLine()) {
            if (requestAge.elapsed()>=4000 || process.state()==QProcess::NotRunning)
                fail(QStringLiteral("LibreHardwareMonitor: нет ответа от процесса датчиков."));
            result.cpuSensorStatus=reason.isEmpty()?QStringLiteral("Ожидание LibreHardwareMonitor…"):reason;
            return;
        }
        const auto bytes=process.readLine(4096);
        awaiting=false;
        QJsonParseError error{};
        const auto doc=QJsonDocument::fromJson(bytes,&error);
        if (!bytes.endsWith('\n') || error.error!=QJsonParseError::NoError || !doc.isObject()) {
            fail(QStringLiteral("LibreHardwareMonitor вернул некорректный ответ."));
            result.cpuSensorStatus=reason;
            return;
        }
        const auto data=doc.object();
        bool any=false;
        for (unsigned i=0;i<fields.size();++i) {
            if (!(requested&(1u<<i)) || !data.value(names[i]).isDouble()) continue;
            const auto raw=data.value(names[i]).toDouble();
            if (!benchmark::valid(raw) || raw<0) continue;
            any=true;
            if (fields[i]==CpuThrottle) result.set(fields[i],raw>0?1:0,raw>0?QStringLiteral("да"):QStringLiteral("нет"));
            else if (fields[i]==CpuClock) result.set(fields[i],raw,number(raw,2)+QStringLiteral(" ГГц"));
            else if (fields[i]==CpuWatts) result.set(fields[i],raw,number(raw,1)+QStringLiteral(" Вт"));
            else result.set(fields[i],raw,number(raw)+QStringLiteral(" °C"));
        }
        // A delayed response must never be assigned to a different GPU.
        for (unsigned i=0;i<gpuFields.size();++i) {
            if (requestGpuKey!=result.gpuKey || !(requestGpu&(1u<<i)) || !(gpu&(1u<<i)) ||
                !data.value(gpuNames[i]).isDouble()) continue;
            const double raw=data.value(gpuNames[i]).toDouble();
            if (!benchmark::valid(raw) || raw<0) continue;
            any=true;
            result.set(gpuFields[i],raw,number(raw,i==2?1:0)+QString::fromUtf8(gpuUnits[i]));
        }
        result.cpuSensorStatus=any
            ? QStringLiteral("LibreHardwareMonitor: доступны только датчики, вернувшие данные.")
            : sensorReason();
    }

private:
    void fail(const QString &message) {
        reason=message;
        restart.start();
        awaiting=false;
        if (process.state()!=QProcess::NotRunning) process.kill();
    }
    void start() {
        restart.start();
        reason.clear();
        auto root=QCoreApplication::applicationDirPath()+"/hardware-monitor";
        if (!QFileInfo::exists(root+"/ApologySensors.dll") && verifyDefaultFiles("hardware-monitor/"))
            root=defaultAsset("hardware-monitor");
        const auto dll=root+"/ApologySensors.dll";
        auto dotnet=root+QStringLiteral("/dotnet/dotnet.exe");
        if (!QFileInfo(dotnet).isFile()) {
            wchar_t programFiles[MAX_PATH]{};
            if (SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_PROGRAM_FILES,nullptr,SHGFP_TYPE_CURRENT,programFiles)))
                dotnet=QString::fromWCharArray(programFiles)+QStringLiteral("/dotnet/dotnet.exe");
        }
        if (!QFileInfo(dll).isFile() || !QFileInfo(dotnet).isFile()) {
            reason=QStringLiteral("Не найден LibreHardwareMonitor или .NET 10 x64.");
            return;
        }
        process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags|=CREATE_NO_WINDOW;
        });
        process.setStandardErrorFile(QProcess::nullDevice());
        process.setProgram(dotnet);
        process.setArguments({dll});
        process.start();
        if (!process.waitForStarted(400)) fail(QStringLiteral("Не удалось запустить LibreHardwareMonitor."));
    }
    Options options;
    static constexpr std::array<Metric,5> fields{CpuTemp,CpuWatts,CpuClock,CpuHotCore,CpuThrottle};
    static constexpr const char *names[]{"package","watts","ghz","hottest","throttle"};
    static constexpr std::array<Metric,4> gpuFields{GpuTemp,GpuClock,GpuWatts,GpuLoad};
    static constexpr const char *gpuNames[]{"gpuTemp","gpuClock","gpuPower","gpuLoad"};
    static constexpr const char *gpuUnits[]{" °C"," МГц"," Вт","%"};
    QProcess process;
    QElapsedTimer requestAge,restart;
    QString reason,requestGpuKey;
    unsigned requested=0,requestGpu=0;
    bool awaiting=false;
};

} // namespace performance
