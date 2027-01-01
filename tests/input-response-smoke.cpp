#include <QApplication>
#include <QTemporaryDir>
#include <cstdio>
#include "../src/panel.h"
#include "../src/sensitivity.h"
#include "../src/appearance.h"
#include "../src/quickmenu.h"
#include "density.moc"

using namespace input_response;

static int checkNativeTimings() {
    const auto path=qEnvironmentVariable("APOLOGY_TEST_RENDERER").toStdWString();
    QFile exe(QString::fromStdWString(path));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!exe.open(QIODevice::ReadOnly) || !hash.addData(&exe) ||
        !Engine::supportedHash(hash.result().toHex()) || Engine::supportedHash(QByteArray(64,'0'))) return 13;
    exe.close();
    const cpuopt::Handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    if (!file) return 1;
    const cpuopt::Handle mapping(CreateFileMappingW(file.get(),nullptr,PAGE_READONLY|SEC_IMAGE,0,0,nullptr));
    if (!mapping) return 2;
    const auto image=MapViewOfFile(mapping.get(),FILE_MAP_READ,0,0,0);
    if (!image) return 3;
    struct Image {
        const void *pointer;
        ~Image() {UnmapViewOfFile(pointer);}
    } unmap{image};

    TimingMemory native(GetCurrentProcess(),reinterpret_cast<quintptr>(image));
    const auto is=[&](int frame,int settle) {return native.read()==std::optional<Timings>({frame,settle});};
    TimingOverride override;
    if (!native.supported() || !is(25,17)) return 4;
    if (!override.apply(native,{20,14}) || !is(20,14)) return 5;
    if (!override.apply(native,{12,8}) || !is(12,8)) return 6;
    if (override.apply(native,{4,24}) || !is(12,8)) return 7;
    if (!override.restore(native) || !is(25,17) || override.ownsValues()) return 8;
    if (!override.apply(native,{20,6}) || !native.write(1,6,13)) return 9;
    if (!override.restore(native) || !is(25,13)) return 10;
    if (!override.apply(native,{8,2}) || !is(8,2)) return 11;
    if (!override.restore(native) || !is(25,13)) return 12;
    return 0;
}

static int checkPane() {
    QTemporaryDir dir;
    if (!dir.isValid()) return 20;
    const auto config=dir.filePath("settings.ini");
    {
        QSettings settings(config,QSettings::IniFormat);
        settings.setValue("inputResponse/originalSensitivity",QVariantList{.313,.8,.8});
        settings.setValue("inputResponse/options",QVariantMap{{"mode",int(Custom)},{"frame",19},{"settle",11}});
    }
    Controller response(config);
    if (response.current().mode!=Custom || !(response.current().custom==Timings{19,11}) ||
        !response.originalSensitivity().matches({.313,.8,.8})) return 21;
    int restores=0;
    QWidget host;
    Pane pane(&host,response,[&] {++restores;return true;});
    host.show();
    pane.show();
    QApplication::processEvents();
    auto *mode=pane.findChild<QComboBox *>("QuickResponsePreset");
    auto *frame=pane.findChild<QSpinBox *>("QuickGameFrameMs");
    auto *settle=pane.findChild<QSpinBox *>("QuickPanStrokeSettleMs");
    if (!mode || mode->count()!=5 || mode->currentIndex()!=Custom || !frame || !settle ||
        !frame->isVisible() || frame->value()!=19 || settle->value()!=11 || frame->minimum()!=8 ||
        settle->maximum()!=17) return 22;
    if (!response.choose(Options{Default,{19,11}})) return 23;
    pane.findChild<QPushButton *>("QuickRestoreOriginalSensitivity")->click();
    if (restores!=1 || mode->currentIndex()!=Default || frame->isVisible()) return 24;
    Controller reopened(config);
    if (reopened.current().mode!=Default || !(reopened.current().custom==Timings{19,11}) ||
        !reopened.originalSensitivity().matches({.313,.8,.8})) return 25;
    if (reopened.choose(Options{Fast}) || reopened.current().mode!=Default) return 26;
    int adjustments=0;
    SensitivityValues applied;
    QuickSettingsPanel quick(&host,[&](const SensitivityValues &values) {
        ++adjustments;
        applied=values;
        return SensitivityResult::Applied;
    },[] {},[] {},[] {},"F6",{},{},&reopened);
    quick.resize(720,480);
    quick.show();
    QApplication::processEvents();
    auto *s=quick.findChild<QDoubleSpinBox *>("QuickSensitivityValue");
    auto *x=quick.findChild<QDoubleSpinBox *>("QuickRatioX");
    auto *y=quick.findChild<QDoubleSpinBox *>("QuickRatioY");
    if (!s || !x || !y || !s->isEnabled() || !s->isVisible()) return 27;
    s->setValue(.321);
    x->setValue(.91);
    y->setValue(.94);
    quick.flushSensitivity();
    if (adjustments!=1 || !applied.matches({.321,.91,.94}) || reopened.current().mode!=Default) return 28;
    quick.findChild<QPushButton *>("QuickProfileSave")->click();
    Controller profiles(config);
    auto saved=profiles.profile(0);
    if (!saved || !saved->axes.matches(applied) || saved->response.mode!=Default ||
        !(saved->response.custom==Timings{19,11}) || profiles.profile(1)) return 35;
    s->setValue(.7);
    quick.findChild<QPushButton *>("QuickProfileLoad")->click();
    if (s->value()!=.321 || x->value()!=.91 || y->value()!=.94) return 36;
    quick.findChild<QPushButton *>("QuickRestoreOriginalSensitivity")->click();
    if (s->value()!=.313 || x->value()!=.8 || y->value()!=.8) return 29;
    auto *line=s->findChild<QLineEdit *>();
    if (!line || !isStandoffTab(" Standoff 2 ") || !isStandoffTab("STANDOFF 2 (2)") ||
        isStandoffTab("Standoff 2 Training")) return 31;
    for (const auto *text:{"0,427","2.125"}) {
        line->selectAll();
        line->insert(text);
        quick.flushSensitivity(true);
        const double wanted=text[1]==',' ? .427 : 2.125;
        if (!applied.matches({wanted,.8,.8})) return 32;
    }
    if (updateSensitivity(nullptr,applied,[](const auto &){return true;})!=SensitivityResult::Saved ||
        updateSensitivity(nullptr,applied,[](const auto &){return false;})!=SensitivityResult::Failed) return 33;
    auto *slider=quick.findChild<QWidget *>("QuickSensitivity")->findChild<QSlider *>();
    const auto point=slider->rect().center();
    QMouseEvent down(QEvent::MouseButtonPress,point,slider->mapToGlobal(point),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease,point,slider->mapToGlobal(point),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(slider,&down);
    QApplication::sendEvent(slider,&up);
    quick.flushSensitivity();
    const auto middle=(slider->minimum()+slider->maximum())/2000.;
    if (qAbs(applied.sensitivity-middle)>.04 || qAbs(applied.sensitivity-s->value())>.0005) return 34;
    return 0;
}

int main(int argc,char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    if (app.arguments().size()==3 && app.arguments()[1]=="--capture-baseline") {
        Controller response(app.arguments()[2]);
        const auto snapshot=response.originalSensitivity();
        if (!snapshot.valid()) return 30;
        printf("Baseline S/X/Y %.3f / %.3f / %.3f\n",snapshot.sensitivity,snapshot.x,snapshot.y);
        return 0;
    }
    const int native=checkNativeTimings();
    const int pane=checkPane();
    fprintf(stderr,"Native timing data: %d. Sensitivity response controls and persistence: %d.\n",native,pane);
    return native?native:pane;
}
