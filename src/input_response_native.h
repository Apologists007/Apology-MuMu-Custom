#pragma once

#include <QCryptographicHash>
#include <QFile>
#include <array>
#include <optional>
#include "cpu_optimization_native.h"

namespace input_response {

struct Timings {
    int frame;
    int settle;

    bool valid() const {
        return frame>=8 && frame<=25 && settle>=2 && settle<=17;
    }

    bool operator==(const Timings &other) const {
        return frame==other.frame && settle==other.settle;
    }
};

class TimingMemory {
public:
    TimingMemory(HANDLE process,quintptr image) : process(process), image(image) {}

    bool supported() const {
        // Confirm the two setter instructions in the loaded image as well as the file hash.
        return equals(0x123267,std::array<unsigned char,6>{0x89,0x1d,0x6b,0x96,0x54,0x00}) &&
               equals(0x1232b3,std::array<unsigned char,6>{0x89,0x05,0xc7,0x96,0x54,0x00}) &&
               writable(0) && writable(1);
    }

    std::optional<Timings> read() const {
        Timings result{};
        if (!readAt(address(0),result.frame) || !readAt(address(1),result.settle) || !result.valid())
            return {};
        return result;
    }

    bool write(int index,int expected,int value) const {
        int actual=0;
        const auto location=address(index);
        if (!writable(index) || !readAt(location,actual) || actual!=expected) return false;
        SIZE_T written=0;
        return WriteProcessMemory(process,reinterpret_cast<void *>(location),&value,sizeof(value),&written) &&
               written==sizeof(value) && readAt(location,actual) && actual==value;
    }

private:
    quintptr address(int index) const {
        // Aligned int32 effective values used by the native input scheduler.
        return image+(index==0 ? 0x66c8d8 : 0x66c980);
    }

    template<class T> bool readAt(quintptr location,T &value) const {
        SIZE_T size=0;
        return ReadProcessMemory(process,reinterpret_cast<const void *>(location),&value,sizeof(value),&size) &&
               size==sizeof(value);
    }

    template<size_t N> bool equals(quintptr offset,const std::array<unsigned char,N> &expected) const {
        std::array<unsigned char,N> bytes{};
        return readAt(image+offset,bytes) && bytes==expected;
    }

    bool writable(int index) const {
        MEMORY_BASIC_INFORMATION region{};
        return VirtualQueryEx(process,reinterpret_cast<const void *>(address(index)),&region,sizeof(region)) &&
               region.AllocationBase==reinterpret_cast<void *>(image) && region.State==MEM_COMMIT &&
               region.Type==MEM_IMAGE && (region.Protect==PAGE_READWRITE || region.Protect==PAGE_WRITECOPY);
    }

    HANDLE process;
    quintptr image;
};

class TimingOverride {
public:
    bool ownsValues() const {return owned[0].has_value() || owned[1].has_value();}

    bool apply(const TimingMemory &memory,Timings target) {
        const auto before=memory.read();
        if (!target.valid() || !before) return false;
        const int old[]{before->frame,before->settle};
        const int wanted[]{target.frame,target.settle};
        const auto previous=owned;
        int index=0;
        for (;index<2;++index) {
            if (owned[index] && owned[index]->applied!=old[index]) owned[index].reset();
            if (old[index]==wanted[index]) continue;
            if (!memory.write(index,old[index],wanted[index])) break;
            owned[index]=Change{owned[index]?owned[index]->original:old[index],wanted[index]};
        }
        if (index==2 && memory.read()==std::optional<Timings>(target)) return true;
        while (index>0) {
            --index;
            if (old[index]==wanted[index]) continue;
            if (memory.write(index,wanted[index],old[index])) owned[index]=previous[index];
        }
        return false;
    }

    bool restore(const TimingMemory &memory) {
        if (!ownsValues()) return true;
        const auto current=memory.read();
        if (!current) return false;
        const int actual[]{current->frame,current->settle};
        for (int i=0;i<2;++i) {
            if (!owned[i]) continue;
            const auto change=*owned[i];
            // An update from the engine supersedes our previous choice.
            if (actual[i]!=change.applied || actual[i]==change.original ||
                memory.write(i,actual[i],change.original)) owned[i].reset();
        }
        return !ownsValues();
    }

private:
    struct Change {
        int original;
        int applied;
    };
    std::array<std::optional<Change>,2> owned;
};

class Engine {
public:
    bool running() const {
        return process && WaitForSingleObject(process.get(),0)==WAIT_TIMEOUT;
    }

    bool attach() {
        if (running()) return memory().supported();
        process=cpuopt::Handle();
        overrides=TimingOverride();
        failure=QStringLiteral("Не найден единственный игровой процесс HD-Player.");
        const DWORD pid=cpuopt::findGameProcess();
        if (!pid) return false;
        cpuopt::Handle candidate(OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ|PROCESS_VM_WRITE|
                                              PROCESS_VM_OPERATION|SYNCHRONIZE,FALSE,pid));
        if (!candidate) {
            failure=QStringLiteral("Нет доступа к HD-Player. Проверь права клиента и игры.");
            return false;
        }
        failure=QStringLiteral("Не удалось проверить сборку HD-Player. Тайминги не изменены.");
        const cpuopt::Handle modules(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,pid));
        MODULEENTRY32W module{};
        module.dwSize=sizeof(module);
        if (!modules || !Module32FirstW(modules.get(),&module) || _wcsicmp(module.szModule,L"HD-Player.exe") ||
            !supportedImage(QString::fromWCharArray(module.szExePath))) return false;
        failure=QStringLiteral("Разметка таймингов HD-Player не совпала.");
        image=reinterpret_cast<quintptr>(module.modBaseAddr);
        if (!TimingMemory(candidate.get(),image).supported()) return false;
        process=std::move(candidate);
        return true;
    }

    TimingMemory memory() const {return TimingMemory(process.get(),image);}

    bool apply(Timings timings) {
        return attach() && overrides.apply(memory(),timings);
    }

    bool restore() {
        if (!running()) {
            overrides=TimingOverride();
            return true;
        }
        return overrides.restore(memory());
    }

    QString error() const {return failure;}

    static bool supportedHash(const QByteArray &digest) {
        // Both builds have the same setters and effective int32 fields.
        return digest=="85e020594419168ce9e9e453c834b7301e4c8b8df9e9eaaa2a713ccf64dd3b80" ||
               digest=="88e9aee0fcf33469e4785a7d17e2a58f2aa37e14fc8bebf121e4eb047408b3ef";
    }

private:
    QString failure;
    static bool supportedImage(const QString &path) {
        const QString expected=QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("HD-Player.exe");
        if (QDir::fromNativeSeparators(path).compare(expected,Qt::CaseInsensitive)!=0) return false;
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        return file.open(QIODevice::ReadOnly) && hash.addData(&file) &&
            supportedHash(hash.result().toHex());
    }

    cpuopt::Handle process;
    quintptr image=0;
    TimingOverride overrides;
};

} // namespace input_response
