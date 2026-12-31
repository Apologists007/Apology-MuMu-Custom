#pragma once

#include "defaults_path.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>
#include <QProcess>
#include <QMap>

namespace performance {
namespace benchmark {

inline constexpr int maxSeconds=3600;
inline constexpr qint64 maxTraceBytes=128ll*1024*1024;
inline constexpr int maxFrames=2000000;
inline constexpr quint32 benchmarkMask=(1u<<Fps)|(1u<<FrameTime)|(1u<<CpuLoad)|(1u<<GpuLoad)|
    (1u<<CpuTemp)|(1u<<GpuTemp)|(1u<<CpuClock)|(1u<<GpuClock)|(1u<<GpuWatts)|(1u<<Ram)|(1u<<Vram);
inline constexpr std::array<Metric,9> hardwareMetrics{CpuTemp,GpuTemp,CpuLoad,GpuLoad,Ram,Vram,CpuClock,GpuClock,GpuWatts};
inline constexpr std::array<const char *,9> units{"°C","°C","%","%","ГиБ","ГиБ","ГГц","МГц","Вт"};
inline QJsonValue jsonNumber(double v) {return valid(v)?QJsonValue(v):QJsonValue(QJsonValue::Null);}
inline double fromJson(const QJsonValue &v) {return v.isDouble()?v.toDouble():missing;}
inline QString fmt(double v,int digits=2) {return valid(v)?number(v,digits):QStringLiteral("н/д");}

struct Point {
    double time=0;
    std::array<double,Count> values;
    Point() {values.fill(missing);}
};
struct FramePoint {double time,ms;};
struct FrameTrace {
    FrameStats submitted,displayed;
    QList<Point> graph;
    QString status,chain;
};
inline QJsonObject frameJson(const FrameStats &f) {
    return {{"count",jsonNumber(f.count?double(f.count):missing)},{"fps",jsonNumber(f.fps)},{"p95",jsonNumber(f.p95)},
        {"p99",jsonNumber(f.p99)},{"low1",jsonNumber(f.low1)},{"low01",jsonNumber(f.low01)},
        {"freezes",jsonNumber(f.freezes)}};
}
struct Report {
    QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString name=QStringLiteral("Тест ")+QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
    QString started=QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    QJsonObject config;
    QList<Point> samples;
    std::array<Aggregate,Count> stats;
    double duration=0,rendererSeconds=0;
    quint64 rendererFrames=0;
    QString gpuKey,gpuName,gpuMemoryType;
    bool gpuChanged=false,gpuMemoryChanged=false;
    FrameTrace trace;

    void add(double time,const Sample &sample) {
        if (!sample.gpuKey.isEmpty()) {
            if (!gpuKey.isEmpty() && gpuKey!=sample.gpuKey) gpuChanged=true;
            gpuKey=sample.gpuKey;
            gpuName=sample.gpuName;
            if (valid(sample.raw[Vram]) && !sample.gpuMemoryType.isEmpty()) {
                if (!gpuMemoryType.isEmpty() && gpuMemoryType!=sample.gpuMemoryType) gpuMemoryChanged=true;
                gpuMemoryType=sample.gpuMemoryType;
            }
        }
        Point p;
        p.time=time;
        p.values=sample.raw;
        samples.append(p);
        for (int i=0;i<Count;++i) stats[i].add(p.values[i]);
        rendererSeconds+=sample.rendererSeconds;
        rendererFrames+=sample.rendererFrames;
    }
    QJsonObject json() const {
        QJsonArray points,frames;
        auto encode=[](const QList<Point> &source,QJsonArray &dest) {
            for (const auto &p:source) {
                QJsonArray row;
                row.append(p.time);
                for (double value:p.values) row.append(jsonNumber(value));
                dest.append(row);
            }
        };
        encode(samples,points);
        encode(trace.graph,frames);
        QJsonObject hardware;
        for (const auto metric:hardwareMetrics) {
            const auto &a=stats[metric];
            const bool mixed=(metric==Vram && gpuMemoryChanged) ||
                (gpuChanged && (metric==GpuTemp || metric==GpuLoad || metric==GpuClock || metric==GpuWatts || metric==Vram));
            hardware.insert(QString::number(metric),QJsonObject{
                {"avg",jsonNumber(mixed?missing:a.mean())},{"max",jsonNumber(mixed?missing:a.peak)},{"count",double(a.count)}});
        }
        return {{"version",1},{"id",id},{"name",name},{"started",started},{"duration",duration},
            {"config",config},{"gpu",gpuChanged?QStringLiteral("Адаптер менялся"):gpuName},
            {"rendererFps",jsonNumber(rendererSeconds>0?rendererFrames/rendererSeconds:missing)},
            {"rendererSeconds",rendererSeconds},{"memoryType",gpuMemoryChanged?QStringLiteral("Источник менялся"):gpuMemoryType},
            {"hardware",hardware},{"samples",points},
            {"trace",trace.status},{"chain",trace.chain},{"present",frameJson(trace.submitted)},
            {"display",frameJson(trace.displayed)},{"frameGraph",frames}};
    }
};

// PresentMon 2.x legacy CSV, exact PID, no DLL hooks. Never merge unrelated swapchains.
inline FrameTrace readTrace(const QString &path,DWORD pid,double duration,qint64 startQpc=0) {
    FrameTrace out;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size()>maxTraceBytes) {
        out.status=QStringLiteral("PresentMon: CSV отсутствует или превышает лимит.");return out;
    }
    auto headerBytes=file.readLine(65536).trimmed();
    if (headerBytes.startsWith("\xef\xbb\xbf")) headerBytes.remove(0,3);
    const auto header=csv(headerBytes.toStdString());
    auto column=[&](const char *name) {
        for (int i=0;i<int(header.size());++i)
            if (QString::fromStdString(header[std::size_t(i)]).compare(QString::fromLatin1(name),Qt::CaseInsensitive)==0) return i;
        return -1;
    };
    const int proc=column("ProcessID"),chain=column("SwapChainAddress"),time=column("TimeInSeconds"),
        present=column("MsBetweenPresents"),display=column("MsBetweenDisplayChange"),dropped=column("Dropped"),
        displayDelay=column("MsUntilDisplayed"),qpc=column("QPCTime");
    LARGE_INTEGER frequency{};
    if (proc<0 || chain<0 || time<0 || present<0 ||
        (startQpc && (qpc<0 || !QueryPerformanceFrequency(&frequency)))) {
        out.status=QStringLiteral("PresentMon: неизвестная схема CSV (нужен --v1_metrics).");return out;
    }
    struct Chain {
        std::vector<FramePoint> present,display;
        double last=-1,lastDisplay=-1;
        int rows=0;
        bool invalid=false;
    };
    QMap<QString,Chain> chains;
    int total=0;
    while (!file.atEnd()) {
        const auto bytes=file.readLine(65536);
        if (!bytes.endsWith('\n') && !file.atEnd()) {out.status=QStringLiteral("PresentMon: повреждённая строка.");return out;}
        const auto row=csv(bytes.trimmed().toStdString());
        if (row.size()!=header.size()) {out.status=QStringLiteral("PresentMon: неполная строка CSV.");return out;}
        auto at=[&](int index) {return index>=0?QString::fromStdString(row[std::size_t(index)]):QString();};
        bool ok=false;
        if (at(proc).toUInt(&ok)!=pid || !ok) continue;
        double t;
        if (startQpc) {
            const auto stamp=at(qpc).toLongLong(&ok);
            t=(double(stamp)-double(startQpc))/double(frequency.QuadPart);
        } else {
            t=at(time).toDouble(&ok);
        }
        if (!ok || !valid(t) || t<0 || t>duration) continue;
        const auto key=at(chain);
        if (key.isEmpty()) continue;
        if (++total>maxFrames || (chains.size()>=32 && !chains.contains(key))) {
            out.status=QStringLiteral("PresentMon: превышен лимит покадровых данных.");return out;
        }
        auto &c=chains[key];
        ++c.rows;
        if (c.last>=t) {c.invalid=true;continue;}
        const bool first=c.last<0;
        const double previous=c.last;
        c.last=t;
        if (!first) {
            const double ms=at(present).toDouble(&ok);
            if (!ok || !interval(ms) || std::abs((t-previous)*1000-ms)>qMax(.05,ms*.01)) {
                c.invalid=true;
            } else {
                c.present.push_back({t,ms});
            }
        }
        if (dropped>=0 && displayDelay>=0 && at(dropped)=="0") {
            const double delay=at(displayDelay).toDouble(&ok);
            if (!ok || !valid(delay) || delay<0) {c.lastDisplay=-1;continue;}
            const double displayedAt=t+delay/1000.;
            if (displayedAt>duration) continue;
            const double d=at(display).toDouble(&ok);
            if (ok && interval(d) && c.lastDisplay>=0 &&
                std::abs((displayedAt-c.lastDisplay)*1000-d)<=qMax(.05,d*.01)) {
                c.display.push_back({displayedAt,d});
            }
            c.lastDisplay=displayedAt;
        }
    }
    auto best=chains.cend();
    for (auto it=chains.cbegin();it!=chains.cend();++it) {
        if (best==chains.cend() || it->rows>best->rows) best=it;
    }
    if (best==chains.cend() || best->invalid || best->present.size()<100 ||
        best->rows<.8*total ||
        best->present.back().time-(best->present.front().time-best->present.front().ms/1000.)<duration*.8) {
        out.status=QStringLiteral("PresentMon: недостаточное покрытие или неоднозначный игровой swapchain.");return out;
    }
    out.chain=best.key();
    auto stats=[](const std::vector<FramePoint> &points) {
        std::vector<double> intervals;
        intervals.reserve(points.size());
        for (const auto &p:points) intervals.push_back(p.ms);
        return summarize(std::move(intervals));
    };
    out.submitted=stats(best->present);
    // Display cadence is only exposed if intervals cover at least 80% of the capture.
    double displaySeconds=0;
    for (const auto &p:best->display) displaySeconds+=p.ms/1000.;
    if (best->display.size()>=100 && displaySeconds>=duration*.8 && displaySeconds<=duration*1.05)
        out.displayed=stats(best->display);
    // Keep bounded one-second buckets for drawing; exact percentiles above use all frames.
    QMap<int,Aggregate> buckets;
    for (const auto &p:best->present) buckets[int(p.time)].add(p.ms);
    for (auto it=buckets.cbegin();it!=buckets.cend();++it) {
        Point p;p.time=(it.key()+qMin(it.key()+1.,duration))/2.;
        p.values[FrameTime]=it->mean();p.values[Fps]=1000./it->mean();
        out.graph.append(p);
    }
    out.status=QStringLiteral("PresentMon: интервалы Present; выбран доминирующий swapchain (≥80%).");
    return out;
}

class PresentCapture {
public:
    PresentCapture() : session("ApologyPerformance-"+QUuid::createUuid().toString(QUuid::WithoutBraces)) {}
    ~PresentCapture() {stop();}
    void start(DWORD pid,int seconds) {
        target=pid;
        if (!pid) {status=QStringLiteral("PresentMon: PID игрового окна не найден.");return;}
        exe=QCoreApplication::applicationDirPath()+"/performance/PresentMon.exe";
        if (!QFileInfo(exe).isFile() && verifyDefaultFiles("performance/"))
            exe=defaultAsset("performance/PresentMon.exe");
        if (!QFileInfo(exe).isFile() || !temp.isValid()) {
            status=QStringLiteral("PresentMon не установлен; доступны только интервальные метрики.");return;
        }
        path=temp.filePath("frames.csv");
        configure(process);
        LARGE_INTEGER start{};
        QueryPerformanceCounter(&start);
        startQpc=start.QuadPart;
        process.start(exe,{"--process_id",QString::number(pid),"--v1_metrics","--qpc_time","--no_console_stats",
            "--no_track_input","--no_track_gpu","--terminate_on_proc_exit","--output_file",path,"--session_name",session,"--timed",
            QString::number(seconds?seconds:maxSeconds),"--terminate_after_timed"});
        launched=process.waitForStarted(500);
        if (!launched) status=QStringLiteral("PresentMon: не удалось запустить CLI.");
    }
    void checkLimit() {
        if (launched && QFileInfo(path).size()>maxTraceBytes) {
            status=QStringLiteral("PresentMon: достигнут лимит CSV.");
            failedStop=true;stop();
        }
    }
    FrameTrace finish(double duration) {
        stop();
        if (!launched || process.exitStatus()!=QProcess::NormalExit || process.exitCode()!=0 || failedStop) {
            FrameTrace f;f.status=status.isEmpty()?QStringLiteral("PresentMon: ошибка ETW/остановки (проверь права)."):status;return f;
        }
        return readTrace(path,target,duration,startQpc);
    }
private:
    static void configure(QProcess &p) {
        p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args){args->flags|=CREATE_NO_WINDOW;});
        p.setStandardOutputFile(QProcess::nullDevice());
        p.setStandardErrorFile(QProcess::nullDevice());
    }
    void stop() {
        if (process.state()==QProcess::NotRunning) return;
        if (process.waitForFinished(200)) return;
        // Only stop the unique ETW session owned by this instance.
        QProcess stopper;
        configure(stopper);
        stopper.start(exe,{"--session_name",session,"--terminate_existing_session"});
        if (!stopper.waitForFinished(2000)) {stopper.kill();stopper.waitForFinished(500);}
        if (!process.waitForFinished(2500)) {
            failedStop=true;
            process.kill();process.waitForFinished(1000);
        }
    }
    QTemporaryDir temp;
    QProcess process;
    QString exe,path,session,status;
    qint64 startQpc=0;
    DWORD target=0;
    bool launched=false,failedStop=false;
};

inline QString historyDir() {return QFileInfo(profileFile()).absolutePath()+"/performance-history";}
inline bool storeReport(const QJsonObject &report) {
    const auto id=report.value("id").toString();
    if (QUuid(id).isNull() || !QDir().mkpath(historyDir())) return false;
    QSaveFile file(historyDir()+"/"+id+".json");
    const auto data=QJsonDocument(report).toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly) && file.write(data)==data.size() && file.commit();
}
inline QJsonObject loadReport(const QString &id) {
    if (QUuid(id).isNull()) return {};
    const QFileInfo info(historyDir()+"/"+id+".json");
    if (!info.isFile() || info.isSymLink() || info.size()>16*1024*1024) return {};
    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto report=QJsonDocument::fromJson(file.readAll()).object();
    return report.value("version").toInt()==1 && report.value("id").toString()==id ? report : QJsonObject{};
}
inline QList<QJsonObject> history() {
    QList<QJsonObject> result;
    const QDir dir(historyDir());
    for (const auto &info:dir.entryInfoList({"*.json"},QDir::Files|QDir::NoSymLinks,QDir::Time)) {
        auto report=loadReport(info.completeBaseName());
        if (report.isEmpty()) continue;
        result.append(QJsonObject{{"id",report.value("id")},{"name",report.value("name")}});
    }
    return result;
}

} // namespace benchmark
} // namespace performance
