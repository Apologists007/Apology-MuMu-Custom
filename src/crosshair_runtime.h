#pragma once

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QScopedValueRollback>
#include <cmath>

class CrosshairRuntime {
public:
    int matches(const QJsonObject &config) {
        if (!attach()) return -1;
        quint64 before=0,after=0;
        NativeConfig actual{};
        if (!read(0x6cf900,before) || !before ||
            !read(0x6cf86c,actual) || !read(0x6cf900,after) || before!=after) return 0;
        if (!config.value("Enabled").toBool()) {
            if ((actual.flags&1)!=0) {clearRevision=0; return 0;}
            if (config.value("Opacity").toDouble(1)>0 || config.value("ShowCross").toBool() ||
                config.value("ShowCenterDot").toBool() || config.value("OutlineEnabled").toBool()) return 1;
            if ((actual.flags&30)!=0 || actual.fields[3]>0.002F) return 0;

            quintptr host=0,context=0,surface=0;
            quint64 frame=0;
            if (!read(0x6d5c68,host) || !host || !readAt(host+0x68,context) || !context ||
                !readAt(context+0x48,surface) || !surface || !readAt(surface+0x20,frame)) return 1;
            if (clearRevision!=after || clearSurface!=surface) {
                clearRevision=after;
                clearSurface=surface;
                clearFrame=frame;
                return 0;
            }
            return frame>=clearFrame+2;
        }
        const auto closeEnough=[](float a,double b) { return std::abs(a-b)<0.002; };
        const auto color=QColor(config.value("Color").toString());
        const quint32 shape=(config.value("ShowCross").toBool(true)?2:0) |
            (config.value("ShowCenterDot").toBool()?4:0) |
            (config.value("TShape").toBool()?8:0) |
            (config.value("OutlineEnabled").toBool()?16:0);
        return (actual.flags&30)==shape && closeEnough(actual.fields[0],config.value("Length").toDouble()) &&
            closeEnough(actual.fields[1],config.value("Thickness").toDouble()) &&
            closeEnough(actual.fields[2],config.value("Gap").toDouble()) &&
            closeEnough(actual.fields[3],config.value("Opacity").toDouble(1)) &&
            (!color.isValid() || (closeEnough(actual.fields[5],color.redF()) &&
                                  closeEnough(actual.fields[6],color.greenF()) && closeEnough(actual.fields[7],color.blueF())));
    }

    bool filterPaint(QWidget *widget,QEvent *event) {
        if (inPaint || event->type()!=QEvent::Paint ||
            qstrcmp(widget->metaObject()->className(),"bs::ui::GameOverlay")!=0 || !supportedClient()) return false;
        // This flag is consulted only for the crosshair part of GameOverlay::paintEvent.
        // The other fallback elements and the native renderer keep their own state.
        auto &nativeCrosshair=reinterpret_cast<unsigned char *>(widget)[0x129];
        if (nativeCrosshair || !attach()) return false;
        if (!nativeDrawn) {
            quint64 draws=0;
            nativeDrawn=read(0x6d64f8,draws) && draws!=0;
        }
        if (!nativeDrawn) return false;
        const QScopedValueRollback<bool> nested(inPaint,true);
        const QScopedValueRollback<unsigned char> owner(nativeCrosshair,1);
        QCoreApplication::sendEvent(widget,event);
        return true;
    }

private:
    struct NativeConfig {
        float fields[16];
        quint32 flags;
    };

    static bool supportedClient() {
        static const bool supported=[] {
            QFile image(QCoreApplication::applicationFilePath());
            QCryptographicHash hash(QCryptographicHash::Sha256);
            return image.open(QIODevice::ReadOnly) && hash.addData(&image) &&
                hash.result().toHex()=="85e020594419168ce9e9e453c834b7301e4c8b8df9e9eaaa2a713ccf64dd3b80";
        }();
        return supported;
    }

    template<class T> bool read(quintptr rva,T &out) const {return readAt(base+rva,out);}

    template<class T> bool readAt(quintptr address,T &out) const {
        SIZE_T size=0;
        return ReadProcessMemory(process.get(),reinterpret_cast<const void *>(address),&out,sizeof(T),&size) &&
               size==sizeof(T);
    }

    bool attach() {
        if (!supportedClient()) return false;
        if (process && WaitForSingleObject(process.get(),0)==WAIT_TIMEOUT) return true;
        process=cpuopt::Handle();
        base=0;
        nativeDrawn=false;
        clearRevision=0;
        if (retry.isValid() && retry.elapsed()<900) return false;
        retry.start();
        const DWORD pid=cpuopt::findGameProcess();
        if (!pid) return false;
        const cpuopt::Handle modules(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,pid));
        if (!modules) return false;
        MODULEENTRY32W module{};
        module.dwSize=sizeof(module);
        if (Module32FirstW(modules.get(),&module)) do {
            if (_wcsicmp(module.szModule,L"libRenderer.dll")!=0) continue;
            QFile image(QString::fromWCharArray(module.szExePath));
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (!image.open(QIODevice::ReadOnly) || !hash.addData(&image) ||
                hash.result().toHex()!="50d47f45c6d1c675f23501b3e0052f6054348595e937aabb7db65ea39ddbcce8")
                return false;
            process=cpuopt::Handle(OpenProcess(PROCESS_VM_READ|SYNCHRONIZE,FALSE,pid));
            if (!process) return false;
            base=reinterpret_cast<quintptr>(module.modBaseAddr);
            return true;
        } while (Module32NextW(modules.get(),&module));
        return false;
    }

    cpuopt::Handle process;
    QElapsedTimer retry;
    quintptr base=0,clearSurface=0;
    quint64 clearRevision=0,clearFrame=0;
    bool inPaint=false,nativeDrawn=false;
};

