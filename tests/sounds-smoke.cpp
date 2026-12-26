#include "../src/panel.h"
#include "../src/sensitivity.h"
#include "../src/appearance.h"
#include "../src/quickmenu.h"
#include "density.moc"
#include <QStandardPaths>
#include <QApplication>
#include <QEventLoop>
#include <QTimer>
#include <QTemporaryDir>
#include <cassert>
#include <cstdio>

using namespace apology_sounds;
int main(int argc,char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    QTemporaryDir temp;
    assert(temp.isValid());
    const auto profile=temp.filePath("profiles.ini");
    QString error;
    QString source=temp.filePath("source");
    assert(QDir().mkpath(source));
    for (const auto d:{Device::Keyboard,Device::Mouse}) {
        for (const auto &entry:builtinPacks(d)) {
            const auto directory=QStringLiteral(":/apology/sounds/")+deviceDirectory(d)+"/"+entry.id;
            auto pack=loadPack(directory,d,error);
            if (!pack) {std::fprintf(stderr,"%s\n",qPrintable(error)); return 1;}
            assert(pack->files.size()==30);
            if (d==Device::Keyboard && entry.id=="creamy") {
                for (const auto &file:pack->files)
                    assert(QFile::copy(QDir(directory).filePath(file),QDir(source).filePath(file)));
                assert(QFile::copy(QDir(directory).filePath("pack.json"),QDir(source).filePath("pack.json")));
            }
        }
    }
    {
        Controller controller(profile);
        assert(!controller.get(Device::Keyboard).enabled && !controller.get(Device::Mouse).enabled);
        assert(!controller.wantsGameContext());
        assert(controller.catalog(Device::Keyboard).size()==4);
        assert(controller.catalog(Device::Mouse).size()==4);
        QFile oversize(QDir(source).filePath("normal-down-04.wav"));
        assert(oversize.open(QIODevice::WriteOnly));
        assert(oversize.resize(1024*1024));
        oversize.close();
        assert(controller.import(Device::Keyboard,source,error).isEmpty());
        assert(controller.catalog(Device::Keyboard).size()==4);
        assert(QDir(temp.filePath("sounds/keyboard")).entryList(QDir::Dirs|QDir::Hidden|QDir::NoDotAndDotDot).isEmpty());
        assert(oversize.remove());
        const auto imported=controller.import(Device::Keyboard,source,error);
        assert(imported.startsWith("user-") && controller.catalog(Device::Keyboard).size()==5);
        assert(controller.get(Device::Keyboard).pack==imported);
        assert(!controller.wantsGameContext());
        assert(controller.import(Device::Mouse,source,error).isEmpty());
        QFile missing(QDir(source).filePath("normal-down-01.wav"));
        assert(missing.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner));
        assert(missing.remove());
        assert(controller.import(Device::Keyboard,source,error).isEmpty());
        assert(controller.catalog(Device::Keyboard).size()==5);
        auto mouse=controller.get(Device::Mouse);
        mouse.volume=42; mouse.buttons=5;
        controller.set(Device::Mouse,mouse);
        QuickSettingsPanel menu(nullptr,{},[]{},[]{},[]{},"F6",{}, {},nullptr,{},
            [&](QWidget *parent) {return new Pane(parent,controller);});
        auto *tabs=menu.findChild<QTabWidget *>("QuickSettingsTabs");
        assert(tabs && !menu.findChild<QSlider *>("SoundsMouseVolume"));
        int soundsTab=-1;
        for (int i=0;i<tabs->count();++i) if (tabs->tabText(i)==QStringLiteral("Звуки")) soundsTab=i;
        assert(soundsTab>=0);
        tabs->setCurrentIndex(soundsTab);
        auto *volume=menu.findChild<QSlider *>("SoundsMouseVolume");
        assert(volume && volume->value()==42);
        volume->setValue(19);
        assert(controller.get(Device::Mouse).volume==19);
        assert(!controller.wantsGameContext());
    }
    {
        Controller controller(profile);
        assert(!controller.get(Device::Keyboard).enabled && !controller.get(Device::Mouse).enabled);
        assert(controller.get(Device::Keyboard).pack.startsWith("user-"));
        assert(controller.get(Device::Mouse).volume==19 && controller.get(Device::Mouse).buttons==5);
        controller.set(Device::Keyboard,defaults(Device::Keyboard));
        controller.set(Device::Mouse,defaults(Device::Mouse));
        assert(controller.get(Device::Keyboard).pack=="creamy");
        assert(controller.get(Device::Mouse).volume==70 && controller.get(Device::Mouse).buttons==31);
        assert(!controller.wantsGameContext());
    }
    if (qEnvironmentVariableIntValue("APOLOGY_TEST_SOUNDS_AUDIO")==1) {
        Controller controller(profile);
        for (const auto d:{Device::Keyboard,Device::Mouse}) {
            for (const auto &entry:controller.catalog(d)) {
                auto value=controller.get(d);
                value.pack=entry.id;
                controller.set(d,value);
                QEventLoop loop;
                QString result;
                controller.setStatusListener([&](Device,const QString &message) {
                    result=message;
                    loop.quit();
                });
                assert(controller.preview(d).startsWith(QStringLiteral("Прослушивание:")));
                QTimer::singleShot(3000,&loop,&QEventLoop::quit);
                loop.exec();
                controller.setStatusListener({});
                if (result!=controller.status(d)) {
                    std::fprintf(stderr,"XAudio2 preview failed: %s (%s)\n",
                                 qPrintable(entry.name),qPrintable(result));
                    return 1;
                }
                std::printf("OK: XAudio2 preview %s\n",qPrintable(entry.name));
            }
        }
    }
    puts("OK: bundled WAVs, import validation, separate profile persistence, offscreen controls, disabled context.");
}
