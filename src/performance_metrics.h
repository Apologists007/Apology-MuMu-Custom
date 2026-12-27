#pragma once

#include "performance_benchmark_core.h"
#include "frame_generation.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <shlobj.h>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QLocale>
#include <QScreen>
#include <QStringList>
#include <QThread>
#include <array>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <windows.h>
#include <tlhelp32.h>
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>

namespace performance {

enum Metric {
    Fps, CpuLoad, GpuLoad, CpuTemp, GpuTemp, CpuClock, GpuClock, CpuWatts, GpuWatts,
    Ram, Vram, FrameTime, ReservedMetric, BusiestCore, RefreshRate, CpuThrottle, GpuThrottle, CpuHotCore, Count
};
inline constexpr quint32 metricMask=((1u<<Count)-1)&~(1u<<ReservedMetric);
inline constexpr const char *labels[]{
    "FPS рендера", "CPU", "GPU", "CPU Package", "GPU °C", "CPU ГГц", "GPU МГц",
    "CPU Вт", "GPU Вт", "RAM", "VRAM", "Кадр", "", "Пик CPU", "Экран",
    "Троттлинг CPU", "Троттлинг GPU", "Горячее ядро"
};
inline constexpr const char *settingsLabels[]{
    "FPS рендера", "Загрузка CPU", "Загрузка GPU", "Температура CPU Package", "Температура GPU",
    "Динамическая частота CPU", "Частота GPU", "Мощность CPU", "Мощность GPU",
    "RAM", "VRAM", "Средний интервал кадров", "", "Самый загруженный поток CPU",
    "Частота экрана", "Термотроттлинг CPU", "Термотроттлинг GPU", "Температура самого горячего ядра"
};

struct Sample {
    std::array<QString,Count> values;
    std::array<double,Count> raw;
    Sample() { raw.fill(benchmark::missing); }
    QString cpuSensorStatus, gpuName, gpuKey, gpuMemoryType;
    UINT gpuVendor=0;
    bool gpuUniqueName=false;
    quint64 rendererFrames=0;
    double rendererSeconds=0;
    apology_fg::rates frameGeneration;
    void set(Metric metric,double value,const QString &formatted) {
        if (!benchmark::valid(value)) return;
        raw[metric]=value;
        values[metric]=formatted;
    }
    bool stockHudEnabled=false;
};

struct Options {
    quint32 mask=(1u<<Fps)|(1u<<CpuLoad)|(1u<<GpuLoad)|(1u<<Ram)|(1u<<Vram);
    bool enabled=false,rgb=true;
    QKeySequence shortcut;
    int corner=0,size=13,opacity=85,interval=1000;
    QColor color=Qt::white;

    bool has(Metric metric) const { return mask & (1u<<metric); }

    static Options read() {
        const QSettings settings(profileFile(),QSettings::IniFormat);
        const auto saved=settings.value("performance/options").toMap();
        Options options;
        options.mask=saved.value("metrics",options.mask).toUInt() & metricMask;
        options.enabled=saved.value("enabled",false).toBool();
        options.rgb=saved.value("rgb",true).toBool();
        options.shortcut=QKeySequence::fromString(saved.value("shortcut").toString(),QKeySequence::PortableText);
        options.corner=qBound(0,saved.value("corner",0).toInt(),3);
        options.size=qBound(9,saved.value("size",13).toInt(),28);
        options.opacity=qBound(0,saved.value("opacity",85).toInt(),100);
        options.interval=qBound(500,saved.value("interval",1000).toInt(),5000);
        const QColor color(saved.value("color","#ffffff").toString());
        if (color.isValid()) options.color=color;
        return options;
    }

    bool save() const {
        QSettings settings(profileFile(),QSettings::IniFormat);
        settings.setValue("performance/options",QVariantMap{
            {"metrics",mask & metricMask},{"enabled",enabled},{"rgb",rgb},{"shortcut",shortcut.toString(QKeySequence::PortableText)},
            {"corner",corner},{"size",size},{"opacity",opacity},{"interval",interval},{"color",color.name()}});
        settings.sync();
        return settings.status()==QSettings::NoError;
    }
};

inline QString number(double value,int decimals=0) {
    return QLocale().toString(value,'f',decimals);
}

class EngineFrames {
public:
    explicit EngineFrames(DWORD preferredPid) : preferredPid(preferredPid) {}
    ~EngineFrames() { if (process) CloseHandle(process); }

    void locate(bool readFrames=true) {
        if (!base && (!discovery.isValid() || discovery.elapsed()>=4000)) {
            discovery.start();
            discover(readFrames);
        }
    }

    void sample(Sample &result,const Options &options) {
        locate();
        if (!base) return;
        quintptr root=0,renderer=0,surface=0;
        quint64 frame=0;
        quint32 stock=0;
        if (load(base+0x6d64c8,stock) && stock<=1) {
            result.stockHudEnabled=stock==1;
        }
        if (!load(base+0x6d5c68,root) || !load(root+0x68,renderer) ||
            !load(renderer+0x48,surface) || !load(surface+0x20,frame)) {
            previousSurface=0;
            if (WaitForSingleObject(process,0)==WAIT_OBJECT_0) {
                CloseHandle(process);
                process=nullptr;
                base=0;
                pid=0;
                clock.invalidate();
            }
            return;
        }

        const qint64 elapsed=clock.isValid() ? clock.nsecsElapsed() : 0;
        if (surface==previousSurface && previousFrame<=frame && elapsed>0) {
            const double rate=double(frame-previousFrame)*1e9/double(elapsed);
            if (rate<=5000 && rate>=0) {
                result.rendererFrames=frame-previousFrame;
                result.rendererSeconds=double(elapsed)/1e9;
                if (options.has(Fps)) result.set(Fps,rate,number(rate)+QStringLiteral(" FPS"));
                if (options.has(FrameTime) && rate>0) result.set(FrameTime,1000.0/rate,number(1000.0/rate,2)+QStringLiteral(" мс"));
            }
        }
        previousSurface=surface;
        previousFrame=frame;
        clock.start();
    }

    DWORD gamePid() const { return pid ? pid : preferredPid; }

private:
    template<class T> bool load(quintptr address,T &out) const {
        SIZE_T size=0;
        return address>0x10000 && ReadProcessMemory(process,reinterpret_cast<const void *>(address),&out,sizeof(T),&size) &&
            size==sizeof(T);
    }

    bool attach(DWORD candidate) {
        const auto modules=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,candidate);
        if (modules==INVALID_HANDLE_VALUE) return false;
        MODULEENTRY32W module{};
        module.dwSize=sizeof(module);
        quintptr candidateBase=0;
        if (Module32FirstW(modules,&module)) do {
            if (_wcsicmp(module.szModule,L"libRenderer.dll")) continue;
            const QFileInfo info(QString::fromWCharArray(module.szExePath));
            if (info.filePath()!=checkedImage || info.size()!=checkedSize || info.lastModified()!=checkedMtime) {
                QFile image(info.filePath());
                QCryptographicHash hash(QCryptographicHash::Sha256);
                if (!image.open(QIODevice::ReadOnly) || !hash.addData(&image)) break;
                checkedImage=info.filePath();
                checkedSize=info.size();
                checkedMtime=info.lastModified();
                knownRenderer=hash.result().toHex()=="50d47f45c6d1c675f23501b3e0052f6054348595e937aabb7db65ea39ddbcce8";
            }
            if (knownRenderer) candidateBase=reinterpret_cast<quintptr>(module.modBaseAddr);
            break;
        } while (Module32NextW(modules,&module));
        CloseHandle(modules);
        if (!candidateBase) return false;
        process=OpenProcess(PROCESS_VM_READ|SYNCHRONIZE,FALSE,candidate);
        if (!process) return false;
        base=candidateBase;
        pid=candidate;
        return true;
    }

    void discover(bool readFrames) {
        if (preferredPid) { if (readFrames) attach(preferredPid); return; }
        const auto processes=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
        if (processes==INVALID_HANDLE_VALUE) return;
        DWORD session=0,candidate=0;
        ProcessIdToSessionId(GetCurrentProcessId(),&session);
        PROCESSENTRY32W entry{};
        entry.dwSize=sizeof(entry);
        if (Process32FirstW(processes,&entry)) do {
            DWORD candidateSession=0;
            if (_wcsicmp(entry.szExeFile,L"HD-Player.exe") ||
                !ProcessIdToSessionId(entry.th32ProcessID,&candidateSession) || candidateSession!=session)
                continue;
            if (candidate) {candidate=0;break;}
            candidate=entry.th32ProcessID;
        } while (Process32NextW(processes,&entry));
        pid=candidate;
        CloseHandle(processes);
        if (pid && readFrames) attach(pid);
    }

    HANDLE process=nullptr;
    DWORD preferredPid=0,pid=0;
    quintptr base=0,previousSurface=0;
    quint64 previousFrame=0;
    QElapsedTimer discovery,clock;
    QString checkedImage;
    QDateTime checkedMtime;
    qint64 checkedSize=0;
    bool knownRenderer=false;
};

inline quint64 ticks(FILETIME time) { return (quint64(time.dwHighDateTime)<<32)|time.dwLowDateTime; }
inline QString gib(quint64 bytes) { return number(double(bytes)/(1024*1024*1024),1); }


class NvidiaSensors {
public:
    ~NvidiaSensors() {
        if (initialized && shutdown) shutdown();
        if (library) FreeLibrary(library);
    }

    void sample(const QString &adapter,UINT deviceId,UINT subsystem,Sample &result,const Options &options) {
        if (adapter!=lastAdapter || (!device && (!retry.isValid() || retry.elapsed()>=10000))) {retry.start();select(adapter,deviceId,subsystem);}
        if (!device) return;
        unsigned value=0;
        Utilization load{};
        if (options.has(GpuLoad) && result.values[GpuLoad].isEmpty() && utilization &&
            utilization(device,&load)==0 && load.gpu<=100) {
            result.set(GpuLoad,load.gpu,number(load.gpu)+"%");
        }
        if (options.has(GpuTemp) && temperature && temperature(device,0,&value)==0 && value<=150)
            result.set(GpuTemp,value,number(value)+QStringLiteral(" °C"));
        if (options.has(GpuClock) && clock && clock(device,0,&value)==0)
            result.set(GpuClock,value,number(value)+QStringLiteral(" МГц"));
        if (options.has(GpuWatts) && power && power(device,&value)==0)
            result.set(GpuWatts,value/1000.0,number(value/1000.0,1)+QStringLiteral(" Вт"));
        if (options.has(Vram) && result.values[Vram].isEmpty() && memoryInfo) {
            Memory m{};
            if (memoryInfo(device,&m)==0 && m.total && m.used<=m.total) {
                result.gpuMemoryType=QStringLiteral("dedicated (NVML)");
                result.set(Vram,double(m.used)/(1024.*1024*1024),gib(m.used)+"/"+gib(m.total)+QStringLiteral(" ГиБ"));
            }
        }
        constexpr unsigned long long thermalReasons=0x20 | 0x40; // SW and HW thermal slowdown.
        unsigned long long flags=0,supported=0;
        if (options.has(GpuThrottle) && reasons && supportedReasons &&
            supportedReasons(device,&supported)==0 && (supported&thermalReasons) && reasons(device,&flags)==0) {
            const bool throttled=(flags&thermalReasons)!=0;
            result.set(GpuThrottle,throttled?1:0,throttled?QStringLiteral("да"):QStringLiteral("нет"));
        }
    }

    static QString key(const LUID &id) {
        return QStringLiteral("luid_0x%1_0x%2").arg(quint32(id.HighPart),8,16,QLatin1Char('0'))
            .arg(quint32(id.LowPart),8,16,QLatin1Char('0'));
    }

private:
    template<class Fn> Fn fn(const char *name) { return reinterpret_cast<Fn>(GetProcAddress(library,name)); }
    struct Utilization { unsigned gpu,memory; };
    struct Memory { unsigned long long total,free,used; };
    struct PciInfo {
        char legacy[16];
        unsigned domain,bus,device,pciDeviceId,pciSubSystemId;
        char id[32];
    };
    bool load(const wchar_t *path,DWORD flags) {
        library=LoadLibraryExW(path,nullptr,flags);
        if (!library) return false;
        const auto init=fn<int (*)()>("nvmlInit_v2");
        shutdown=fn<int (*)()>("nvmlShutdown");
        deviceCount=fn<int (*)(unsigned *)>("nvmlDeviceGetCount_v2");
        byIndex=fn<int (*)(unsigned,void **)>("nvmlDeviceGetHandleByIndex_v2");
        pci=fn<int (*)(void *,PciInfo *)>("nvmlDeviceGetPciInfo_v3");
        if (!init || !shutdown || !deviceCount || !byIndex || !pci || init()!=0) {
            FreeLibrary(library);
            library=nullptr;
            return false;
        }
        initialized=true;
            utilization=fn<int (*)(void *,Utilization *)>("nvmlDeviceGetUtilizationRates");
            temperature=fn<int (*)(void *,unsigned,unsigned *)>("nvmlDeviceGetTemperature");
            clock=fn<int (*)(void *,unsigned,unsigned *)>("nvmlDeviceGetClockInfo");
            power=fn<int (*)(void *,unsigned *)>("nvmlDeviceGetPowerUsage");
            memoryInfo=fn<int (*)(void *,Memory *)>("nvmlDeviceGetMemoryInfo");
            reasons=fn<int (*)(void *,unsigned long long *)>("nvmlDeviceGetCurrentClocksEventReasons");
            if (!reasons) reasons=fn<int (*)(void *,unsigned long long *)>("nvmlDeviceGetCurrentClocksThrottleReasons");
            supportedReasons=fn<int (*)(void *,unsigned long long *)>("nvmlDeviceGetSupportedClocksEventReasons");
            if (!supportedReasons)
                supportedReasons=fn<int (*)(void *,unsigned long long *)>("nvmlDeviceGetSupportedClocksThrottleReasons");
        return true;
    }
    void select(const QString &adapter,UINT deviceId,UINT subsystem) {
        lastAdapter=adapter;
        device=nullptr;
        if (!initialized && !load(L"nvml.dll",LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            wchar_t path[MAX_PATH]{};
            if (SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_PROGRAM_FILES,nullptr,SHGFP_TYPE_CURRENT,path))) {
                const auto dll=QString::fromWCharArray(path)+QStringLiteral("\\NVIDIA Corporation\\NVSMI\\nvml.dll");
                load(reinterpret_cast<LPCWSTR>(dll.utf16()),LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
            }
        }
        unsigned count=0;
        if (!initialized || !deviceCount || !byIndex || !pci || deviceCount(&count)!=0) return;
        for (unsigned i=0;i<count;++i) {
            void *candidate=nullptr;
            PciInfo info{};
            if (byIndex(i,&candidate)!=0 || pci(candidate,&info)!=0) {
                device=nullptr;
                return;
            }
            if ((info.pciDeviceId&0xffff)!=0x10de || (info.pciDeviceId>>16)!=deviceId ||
                (subsystem && info.pciSubSystemId!=subsystem)) continue;
            if (device) {
                device=nullptr;
                return;
            }
            device=candidate;
        }
    }

    HMODULE library=nullptr;
    bool initialized=false;
    void *device=nullptr;
    QString lastAdapter;
    QElapsedTimer retry;
    int (*shutdown)()=nullptr;
    int (*deviceCount)(unsigned *)=nullptr;
    int (*byIndex)(unsigned,void **)=nullptr;
    int (*pci)(void *,PciInfo *)=nullptr;
    int (*utilization)(void *,Utilization *)=nullptr;
    int (*temperature)(void *,unsigned,unsigned *)=nullptr;
    int (*clock)(void *,unsigned,unsigned *)=nullptr;
    int (*power)(void *,unsigned *)=nullptr;
    int (*memoryInfo)(void *,Memory *)=nullptr;
    int (*reasons)(void *,unsigned long long *)=nullptr;
    int (*supportedReasons)(void *,unsigned long long *)=nullptr;
};

class WindowsCounters {
public:
    explicit WindowsCounters(const Options &options) {
        gpu=options.has(GpuLoad)||options.has(Vram)||options.has(GpuTemp)||
            options.has(GpuClock)||options.has(GpuWatts)||options.has(GpuThrottle);
        if (!gpu && !options.has(BusiestCore)) return;
        if (PdhOpenQueryW(nullptr,0,&query)!=ERROR_SUCCESS) return;
        if (gpu) {
            PdhAddEnglishCounterW(query,L"\\GPU Engine(*)\\Utilization Percentage",0,&engines);
            if (options.has(Vram)) {
                PdhAddEnglishCounterW(query,L"\\GPU Adapter Memory(*)\\Dedicated Usage",0,&dedicated);
                PdhAddEnglishCounterW(query,L"\\GPU Adapter Memory(*)\\Shared Usage",0,&shared);
            }
        }
        if (options.has(BusiestCore))
            PdhAddEnglishCounterW(query,L"\\Processor Information(*)\\% Processor Time",0,&cores);
        PdhCollectQueryData(query);
    }

    ~WindowsCounters() { if (query) PdhCloseQuery(query); }

    void sample(Sample &result,const Options &options,DWORD gamePid) {
        if (options.has(CpuLoad)) sampleCpu(result);
        if (options.has(Ram)) {
            MEMORYSTATUSEX usage{};
            usage.dwLength=sizeof(usage);
            if (GlobalMemoryStatusEx(&usage)) {
                result.set(Ram,double(usage.ullTotalPhys-usage.ullAvailPhys)/(1024.*1024*1024),gib(usage.ullTotalPhys-usage.ullAvailPhys)+"/"+gib(usage.ullTotalPhys)+QStringLiteral(" ГиБ"));
            }
        }
        const bool ready=query && PdhCollectQueryData(query)==ERROR_SUCCESS;
        double peak=-1;
        if (ready) visit(cores,[&](const QString &name,double value) {
            if (!name.endsWith("_Total",Qt::CaseInsensitive)) peak=qMax(peak,value);
        });
        if (peak>=0) result.set(BusiestCore,qBound(0.,peak,100.),number(qBound(0.,peak,100.))+"%");
        if (gpu) sampleGpu(result,options,gamePid,ready);
    }

private:
    struct Adapter {
        SIZE_T dedicated=0;
        UINT vendor=0,device=0,subsystem=0;
        bool software=false;
        QString name;
    };

    static bool statusOk(DWORD status) { return status==PDH_CSTATUS_VALID_DATA || status==PDH_CSTATUS_NEW_DATA; }

    template<class Visit> void visit(PDH_HCOUNTER counter,Visit each) {
        if (!counter) return;
        DWORD count=0,bytes=DWORD(buffer.size());
        auto *items=reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(buffer.data());
        auto status=PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&count,items);
        if (status==PDH_MORE_DATA && bytes<8*1024*1024) {
            buffer.resize(bytes);
            items=reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(buffer.data());
            status=PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&count,items);
        }
        if (status!=ERROR_SUCCESS) return;
        for (DWORD i=0;i<count;++i)
            if (statusOk(items[i].FmtValue.CStatus) && std::isfinite(items[i].FmtValue.doubleValue))
                each(QString::fromWCharArray(items[i].szName),items[i].FmtValue.doubleValue);
    }

    void sampleCpu(Sample &result) {
        FILETIME idle{},kernel{},user{};
        if (!GetSystemTimes(&idle,&kernel,&user)) return;
        const auto idleTime=ticks(idle),total=ticks(kernel)+ticks(user);
        if (lastTotal && total>lastTotal && idleTime>=lastIdle) {
            const double used=100.0*(1.0-double(idleTime-lastIdle)/double(total-lastTotal));
            result.set(CpuLoad,qBound(0.,used,100.),number(qBound(0.,used,100.))+"%");
        }
        lastIdle=idleTime;
        lastTotal=total;
    }

    void findAdapters() {
        if (enumerated) return;
        enumerated=true;
        IDXGIFactory1 *factory=nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),reinterpret_cast<void **>(&factory)))) return;
        for (UINT i=0;;++i) {
            IDXGIAdapter1 *adapter=nullptr;
            if (factory->EnumAdapters1(i,&adapter)!=S_OK) break;
            DXGI_ADAPTER_DESC1 description{};
            if (SUCCEEDED(adapter->GetDesc1(&description))) {
                adapters.insert(NvidiaSensors::key(description.AdapterLuid),
                    {description.DedicatedVideoMemory,description.VendorId,description.DeviceId,description.SubSysId,
                     (description.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0,QString::fromWCharArray(description.Description).trimmed()});
            }
            adapter->Release();
        }
        factory->Release();
    }

    static QString adapterKey(const QString &name) {
        const auto pos=name.indexOf("luid_",0,Qt::CaseInsensitive);
        return pos>=0 ? name.mid(pos,26).toLower() : QString();
    }

    void sampleGpu(Sample &result,const Options &options,DWORD gamePid,bool ready) {
        findAdapters();
        const auto prefix=QStringLiteral("pid_%1_").arg(gamePid);
        QString active;
        double highest=0;
        bool discreteActive=false;
        QHash<QString,double> busy;
        if (ready) visit(engines,[&](const QString &name,double value) {
            const auto id=adapterKey(name);
            if (!adapters.contains(id) || adapters.value(id).software) return;
            const auto pos=name.indexOf("luid_",0,Qt::CaseInsensitive);
            const auto engine=name.mid(pos).toLower();
            busy[engine]+=value;
            const bool dedicated3d=adapters.value(id).dedicated>=512ull*1024*1024;
            if (!gamePid || !name.startsWith(prefix) || value<=0 ||
                (!name.contains("engtype_3D",Qt::CaseInsensitive) && !name.contains("engtype_Compute",Qt::CaseInsensitive)))
                return;
            if ((dedicated3d && !discreteActive) || (dedicated3d==discreteActive && value>highest)) {
                highest=value;
                active=id;
                discreteActive=dedicated3d;
            }
        });
        if (gamePid!=lastGamePid) {lastAdapter.clear();lastGamePid=gamePid;}
        if (active.isEmpty()) active=lastAdapter;
        if (active.isEmpty()) {
            for (auto it=adapters.cbegin();it!=adapters.cend();++it) {
                if (it.value().software) continue;
                if (!active.isEmpty()) {active.clear(); break;}
                active=it.key();
            }
        }
        if (active.isEmpty()) return;
        lastAdapter=active;
        if (options.has(GpuLoad)) {
            double load=-1;
            for (auto it=busy.cbegin();it!=busy.cend();++it)
                if (it.key().startsWith(active)) load=qMax(load,it.value());
            if (load>=0) result.set(GpuLoad,qBound(0.,load,100.),number(qBound(0.,load,100.))+"%");
        }
        if (options.has(Vram)) {
            const auto size=adapters.value(active).dedicated;
            result.gpuMemoryType=size>0?QStringLiteral("dedicated"):QStringLiteral("shared");
            if (ready) visit(size>0 ? dedicated : shared,[&](const QString &name,double value) {
                if (adapterKey(name)!=active || value<0) return;
                result.set(Vram,value/(1024.*1024*1024),gib(quint64(value))+(size>0 ? "/"+gib(size)+QStringLiteral(" ГиБ")
                                                              : QStringLiteral(" ГиБ (общая GPU)")));
            });
        }
        const auto adapter=adapters.value(active);
        result.gpuName=adapter.name;
        result.gpuKey=active;
        result.gpuVendor=adapter.vendor;
        int same=0;
        for (const auto &other:adapters)
            if (!other.software && other.vendor==adapter.vendor && other.name.compare(adapter.name,Qt::CaseInsensitive)==0) ++same;
        result.gpuUniqueName=same==1;
        if (adapter.vendor==0x10de &&
            ((options.has(GpuLoad) && result.values[GpuLoad].isEmpty()) ||
             (options.has(Vram) && result.values[Vram].isEmpty()) ||
             options.has(GpuTemp)||options.has(GpuClock)||options.has(GpuWatts)||options.has(GpuThrottle))) {
            nvidia.sample(active,adapter.device,adapter.subsystem,result,options);
        }
    }

    PDH_HQUERY query=nullptr;
    PDH_HCOUNTER engines=nullptr,dedicated=nullptr,shared=nullptr,cores=nullptr;
    QByteArray buffer;
    QHash<QString,Adapter> adapters;
    QString lastAdapter;
    NvidiaSensors nvidia;
    DWORD lastGamePid=0;
    quint64 lastIdle=0,lastTotal=0;
    bool gpu=false,enumerated=false;
};

} // namespace performance
