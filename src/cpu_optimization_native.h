#pragma once

#include <QDir>
#include <QFileInfo>
#include <QList>
#include <QSettings>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <intrin.h>
#include <memory>
#include <optional>
#include <windows.h>
#include <tlhelp32.h>

namespace cpuopt {

using Logical = quint32;
constexpr Logical key(WORD group,BYTE index) { return (Logical(group)<<6)|index; }
inline WORD groupOf(Logical processor) { return WORD(processor>>6); }
inline BYTE numberOf(Logical processor) { return BYTE(processor&63); }

enum Mode { Default, Physical, ExcludeFirst, Custom };

struct Topology {
    QString model;
    QList<QList<Logical>> cores;
    WORD groups=0;

    static Topology read() {
        Topology result;
        int registers[4]{};
        __cpuid(registers,int(0x80000000u));
        if (quint32(registers[0])>=0x80000004u) {
            char model[49]{};
            for (int i=0;i<3;++i) {
                __cpuid(registers,int(0x80000002u+i));
                std::memcpy(model+i*16,registers,16);
            }
            result.model=QString::fromLatin1(model).simplified();
        }
        result.groups=GetActiveProcessorGroupCount();
        DWORD bytes=0;
        if (GetLogicalProcessorInformationEx(RelationProcessorCore,nullptr,&bytes) ||
            GetLastError()!=ERROR_INSUFFICIENT_BUFFER || !bytes) return result;
        QByteArray buffer(bytes,Qt::Uninitialized);
        const auto data=buffer.data();
        if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(data),&bytes)) return result;
        constexpr DWORD offset=offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX,Processor)+
                               offsetof(PROCESSOR_RELATIONSHIP,GroupMask);
        for (DWORD pos=0;pos+offset<=bytes;) {
            const auto *record=reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(data+pos);
            if (record->Size<offset || record->Size>bytes-pos ||
                record->Processor.GroupCount>(record->Size-offset)/sizeof(GROUP_AFFINITY)) {
                result.cores.clear();
                return result;
            }
            QList<Logical> core;
            for (WORD i=0;i<record->Processor.GroupCount;++i) {
                const auto &mask=record->Processor.GroupMask[i];
                for (BYTE bit=0;bit<sizeof(KAFFINITY)*8;++bit)
                    if (mask.Mask & (KAFFINITY(1)<<bit)) core.append(key(mask.Group,bit));
            }
            if (!core.isEmpty()) {
                std::sort(core.begin(),core.end());
                result.cores.append(core);
            }
            pos+=record->Size;
        }
        std::sort(result.cores.begin(),result.cores.end(),[](const auto &a,const auto &b) {return a.front()<b.front();});
        return result;
    }

    QList<Logical> all() const {
        QList<Logical> processors;
        for (const auto &core : cores) processors.append(core);
        return processors;
    }

    QString fingerprint() const {
        QStringList signature{model};
        for (const auto &core : cores) {
            QStringList members;
            for (const auto cpu : core) members.append(QString::number(cpu));
            signature.append(members.join(','));
        }
        return signature.join('/');
    }

    QList<Logical> selection(Mode mode,const QSet<Logical> &custom) const {
        QList<Logical> chosen;
        for (qsizetype i=0;i<cores.size();++i) {
            const auto &core=cores[i];
            if (mode==Physical) chosen.append(core.front());
            else if (mode==Default || (mode==ExcludeFirst && i!=0)) chosen.append(core);
            else if (mode==Custom)
                for (const auto cpu : core) if (custom.contains(cpu)) chosen.append(cpu);
        }
        return chosen;
    }
};

struct Options {
    Mode mode=Default;
    QSet<Logical> custom;
    DWORD priority=NORMAL_PRIORITY_CLASS;
    bool automatic=false;

    static Options read(const Topology &topology) {
        const QSettings settings(profileFile(),QSettings::IniFormat);
        const auto values=settings.value("cpuOptimization/options").toMap();
        Options result;
        result.mode=Mode(qBound(int(Default),values.value("mode").toInt(),int(Custom)));
        result.priority=values.value("aboveNormal").toBool() ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS;
        result.automatic=values.value("automatic").toBool();
        if (values.value("topology").toString()==topology.fingerprint()) {
            for (const auto &value : values.value("custom").toList()) result.custom.insert(value.toUInt());
        } else if (result.mode==Custom) {
            result.mode=Default;
            result.automatic=false;
        }
        return result;
    }

    bool save(const Topology &topology) const {
        QVariantList selected;
        auto ordered=custom.values();
        std::sort(ordered.begin(),ordered.end());
        for (const auto processor : ordered) selected.append(processor);
        QSettings settings(profileFile(),QSettings::IniFormat);
        settings.setValue("cpuOptimization/options",QVariantMap{{"mode",int(mode)},{"custom",selected},
            {"aboveNormal",priority==ABOVE_NORMAL_PRIORITY_CLASS},{"automatic",automatic},{"topology",topology.fingerprint()}});
        settings.sync();
        return settings.status()==QSettings::NoError;
    }
};

class Handle {
public:
    explicit Handle(HANDLE value=nullptr) : value(value) {}
    Handle(Handle &&other) noexcept : value(other.value) { other.value=nullptr; }
    Handle &operator=(Handle &&other) noexcept {
        if (this!=&other) {
            close();
            value=other.value;
            other.value=nullptr;
        }
        return *this;
    }
    ~Handle() { close(); }
    HANDLE get() const { return value; }
    explicit operator bool() const { return value && value!=INVALID_HANDLE_VALUE; }

private:
    void close() { if (*this) CloseHandle(value); }
    HANDLE value;
};

inline QString errorText(const QString &label,DWORD error) {
    return QStringLiteral("%1 (Windows %2).").arg(label).arg(error);
}

inline quint64 creationTime(HANDLE process) {
    FILETIME created{},exited{},kernel{},user{};
    if (!GetProcessTimes(process,&created,&exited,&kernel,&user)) return 0;
    return (quint64(created.dwHighDateTime)<<32)|created.dwLowDateTime;
}

struct State {
    DWORD priority=0;
    DWORD_PTR mask=0;
    QList<ULONG> sets;

    bool operator==(const State &other) const {
        return priority==other.priority && mask==other.mask && sets==other.sets;
    }

    static std::optional<State> read(HANDLE process,bool multigroup,DWORD &error) {
        State result;
        result.priority=GetPriorityClass(process);
        if (!result.priority) {error=GetLastError(); return {};}
        if (!multigroup) {
            DWORD_PTR available=0;
            if (!GetProcessAffinityMask(process,&result.mask,&available) || !result.mask) {
                error=GetLastError();
                return {};
            }
        } else {
            ULONG required=0;
            if (!GetProcessDefaultCpuSets(process,nullptr,0,&required) && GetLastError()!=ERROR_INSUFFICIENT_BUFFER) {
                error=GetLastError();
                return {};
            }
            if (required) {
                result.sets.resize(required);
                if (!GetProcessDefaultCpuSets(process,result.sets.data(),required,&required)) {
                    error=GetLastError();
                    return {};
                }
                result.sets.resize(required);
                std::sort(result.sets.begin(),result.sets.end());
            }
        }
        return result;
    }
};

inline bool writeState(HANDLE process,const State &current,const State &wanted,bool multigroup,DWORD &error) {
    if (!multigroup && current.mask!=wanted.mask && !SetProcessAffinityMask(process,wanted.mask)) {
        error=GetLastError();
        return false;
    }
    if (multigroup && current.sets!=wanted.sets && !SetProcessDefaultCpuSets(process,
            wanted.sets.isEmpty()?nullptr:wanted.sets.constData(),ULONG(wanted.sets.size()))) {
        error=GetLastError();
        return false;
    }
    if (current.priority!=wanted.priority && !SetPriorityClass(process,wanted.priority)) {
        error=GetLastError();
        return false;
    }
    const auto actual=State::read(process,multigroup,error);
    if (!actual || !(*actual==wanted)) {
        if (actual) error=ERROR_INVALID_DATA;
        return false;
    }
    return true;
}

inline bool changeState(HANDLE process,const State &current,const State &wanted,bool multigroup,QString &message) {
    DWORD error=0;
    if (writeState(process,current,wanted,multigroup,error)) return true;
    message=errorText(QStringLiteral("Не удалось подтвердить параметры процесса"),error);
    const auto changed=State::read(process,multigroup,error);
    if (changed && writeState(process,*changed,current,multigroup,error))
        message+=QStringLiteral(" Исходные параметры этой операции восстановлены.");
    else
        message+=QStringLiteral(" Восстановление не подтверждено. Воспользуйся полным сбросом или перезапусти игру.");
    return false;
}
inline std::optional<QList<ULONG>> idsFor(HANDLE process,const QList<Logical> &selected,DWORD &error) {
    ULONG bytes=0;
    if (GetSystemCpuSetInformation(nullptr,0,&bytes,process,0) ||
        GetLastError()!=ERROR_INSUFFICIENT_BUFFER || !bytes) {
        error=GetLastError();
        return {};
    }
    QByteArray info(bytes,Qt::Uninitialized);
    if (!GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(info.data()),bytes,&bytes,process,0)) {
        error=GetLastError();
        return {};
    }
    QList<ULONG> result;
    for (ULONG i=0;i+sizeof(SYSTEM_CPU_SET_INFORMATION)<=bytes;) {
        const auto &entry=*reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION *>(info.constData()+i);
        if (entry.Size<sizeof(SYSTEM_CPU_SET_INFORMATION) || entry.Size>bytes-i) break;
        if (entry.Type==CpuSetInformation && selected.contains(key(entry.CpuSet.Group,entry.CpuSet.LogicalProcessorIndex)) &&
            (!entry.CpuSet.Allocated || entry.CpuSet.AllocatedToTargetProcess)) result.append(entry.CpuSet.Id);
        i+=entry.Size;
    }
    if (result.size()!=selected.size()) {
        error=ERROR_NOT_SUPPORTED;
        return {};
    }
    std::sort(result.begin(),result.end());
    return result;
}

inline QString priorityName(DWORD priority) {
    switch (priority) {
    case IDLE_PRIORITY_CLASS: return "Idle";
    case BELOW_NORMAL_PRIORITY_CLASS: return "Below Normal";
    case NORMAL_PRIORITY_CLASS: return "Normal";
    case ABOVE_NORMAL_PRIORITY_CLASS: return "Above Normal";
    case HIGH_PRIORITY_CLASS: return "High";
    case REALTIME_PRIORITY_CLASS: return "Realtime";
    default: return QStringLiteral("н/д");
    }
}

inline DWORD findGameProcess() {
    constexpr const wchar_t *name=L"HD-Player.exe";
    const QString expected=QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("HD-Player.exe");
    DWORD session=0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(),&session)) return 0;
    const Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    if (!snapshot) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize=sizeof(entry);
    QList<DWORD> candidates, children;
    if (Process32FirstW(snapshot.get(),&entry)) do {
        DWORD processSession=0;
        if (_wcsicmp(entry.szExeFile,name) ||
            !ProcessIdToSessionId(entry.th32ProcessID,&processSession) || processSession!=session) continue;
        const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ProcessID));
        if (!process) continue;
        wchar_t path[32768]{};
        DWORD length=DWORD(std::size(path));
        if (!QueryFullProcessImageNameW(process.get(),0,path,&length) ||
            QDir::fromNativeSeparators(QString::fromWCharArray(path,int(length))).compare(expected,Qt::CaseInsensitive)!=0)
            continue;
        candidates.append(entry.th32ProcessID);
        if (entry.th32ParentProcessID==GetCurrentProcessId()) children.append(entry.th32ProcessID);
    } while (Process32NextW(snapshot.get(),&entry));
    if (children.size()==1) return children.front();
    return candidates.size()==1 ? candidates.front() : 0;
}

} // namespace cpuopt
