#include <QApplication>
#include <QGenericPlugin>
#include <QSettings>
#include <QDir>
#include <QAbstractButton>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>
#include <windows.h>
#include <cstdio>
#include "../src/equalizer.h"
#include <QLabel>
#include <QComboBox>
#include <QPushButton>
#include "../src/sensitivity.h"
#include "../src/input_response.h"

// Loaded by Qt in a disposable host. The test runner checks both PE images before launch.
// Only the Android session is stubbed. Use the client's AudioPage, command builder and
// the renderer's own stereo PCM filter, without sending any output to the speakers.
FILE *logfile;
quintptr base;
void *nullfn(void*) {return nullptr;}
QJsonObject delivered;
void receive(void*,const QJsonObject &request) {delivered=request;}
void *service(void*) {
    static void *methods[37]{};
    methods[36]=reinterpret_cast<void *>(receive);
    static auto table=&methods[0];
    return &table;
}

void verifyTimings() {
    using namespace input_response;
    QSettings fixture("timings.ini",QSettings::IniFormat);
    fixture.setValue("inputResponse/originalSensitivity",QVariantList{.31,1.,1.});
    fixture.sync();
    Controller controller("timings.ini");
    controller.gameContext(true);
    auto initial=controller.actual();
    if (!initial) ExitProcess(61);
    SensitivityValues axes{.32,.85,.97};
    Pane pane(nullptr,controller,[]{return true;},[&]{return axes;},
        [&](const SensitivityValues &values) {axes=values;return true;});
    pane.findChild<QComboBox *>("QuickResponsePreset")->activated(Custom);
    pane.findChild<QSpinBox *>("QuickGameFrameMs")->setValue(11);
    pane.findChild<QSpinBox *>("QuickPanStrokeSettleMs")->setValue(8);
    pane.findChild<QPushButton *>("QuickApplyResponse")->click();
    if (!(controller.actual()==std::optional<Timings>({11,8}))) ExitProcess(62);
    for (int ms:{3,9,17}) {
        pane.findChild<QPushButton *>(QStringLiteral("QuickStart%1").arg(ms))->click();
        if (!(controller.actual()==std::optional<Timings>({11,ms}))) ExitProcess(63);
    }
    pane.findChild<QPushButton *>("QuickProfileSave")->click();
    axes={.75,1.,1.};
    if (!controller.choose({Fast})) ExitProcess(64);
    pane.findChild<QPushButton *>("QuickProfileLoad")->click();
    if (!axes.matches({.32,.85,.97}) || !(controller.actual()==std::optional<Timings>({11,17}))) ExitProcess(65);
    if (!controller.choose({Default}) || !(initial==controller.actual())) ExitProcess(66);
    fprintf(logfile,"Verified HD-Player attach, Custom, start, slot A and restore.\n");
}

QJsonObject command(const equalizer::State &s) {
    alignas(QJsonObject) unsigned char storage[sizeof(QJsonObject)];
    auto *out=reinterpret_cast<QJsonObject *>(storage);
    reinterpret_cast<void(*)(QJsonObject*,const equalizer::State*)>(base+0x87350)(out,&s);
    QJsonObject j=std::move(*out);
    out->~QJsonObject();
    fprintf(logfile,"%s\n",QJsonDocument(j).toJson(QJsonDocument::Compact).constData());
    return j;
}

double tone(HMODULE dll,QJsonObject config,int hz) {
    float gains[10];
    for(int i=0;i<10;++i) gains[i]=float(config["gains"].toArray().at(i).toDouble());
    auto set=reinterpret_cast<int(*)(float*,int,float,int)>(GetProcAddress(dll,"XantaresSetAudioEqualizer"));
    if(!set || !set(gains,10,float(config["preamp"].toDouble()),config["enabled"].toBool())) ExitProcess(42);
    alignas(16) char state[0xa00]{},stats[64]{};
    auto model=reinterpret_cast<void*>(quintptr(dll)+0x6d5fb0);
    auto init=reinterpret_cast<void(*)(void*,double,void*,void*)>(quintptr(dll)+0x140200);
    auto process=reinterpret_cast<void(*)(void*,short*,size_t,void*,void*)>(quintptr(dll)+0x140820);
    init(state,48000,model,stats);
    double before=0,after=0;
    for(int n=0;n<100;++n) {
        short pcm[960];
        for(int i=0;i<480;++i) {
            pcm[2*i]=pcm[2*i+1]=short(1000*sin(6.28318530718*hz*(480*n+i)/48000));
            if(n>=50) before+=double(pcm[2*i])*pcm[2*i];
        }
        process(state,pcm,sizeof(pcm),model,stats);
        if(n>=50) for(int i=0;i<480;++i) after+=double(pcm[2*i])*pcm[2*i];
    }
    double db=10*log10(after/before);
    fprintf(logfile,"%d Hz %.3f dB\n",hz,db);
    return db;
}

struct Filter : QObject {
    equalizer::Controller audio{"profiles.ini"};
    bool eventFilter(QObject *obj,QEvent *event) override {
        if (obj->isWidgetType()) audio.handle(static_cast<QWidget*>(obj),event->type());
        return false;
    }
};

class Probe:public QGenericPlugin {
Q_OBJECT
Q_PLUGIN_METADATA(IID QGenericPluginFactoryInterface_iid FILE "native-settings.json")
public:
QObject *create(const QString &,const QString &) override {
    if (qEnvironmentVariable("APOLOGY_TEST_HOST")!=QDir::currentPath() ||
        QDir::currentPath()!=QCoreApplication::applicationDirPath()) ExitProcess(39);
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    logfile=fopen("probe.log","w");setvbuf(logfile,nullptr,_IONBF,0);
    fprintf(logfile,"start\n");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath()+"/testdata");
    base=quintptr(GetModuleHandleW(nullptr));
    const auto phase=qEnvironmentVariable("APOLOGY_TEST_PHASE");
    if (phase=="timings") {
        verifyTimings();
        ExitProcess(0);
    }
    Filter filter; qApp->installEventFilter(&filter);
    equalizer::State startup{};
    reinterpret_cast<void(*)(equalizer::State*)>(base+0x87050)(&startup);
    auto cfg=command(startup);
    void *funcs[64]; for(auto &f:funcs) f=(void*)nullfn;
    funcs[5]=reinterpret_cast<void *>(service);
    auto p=&funcs[0];
    QWidget parent;
    auto w=reinterpret_cast<QWidget*(*)(void*,QWidget*)>(base+0xbae20)(&p,&parent);
    parent.show(); w->show();
    if (delivered!=cfg) ExitProcess(58);
    auto state=[&] {equalizer::State s{}; memcpy(&s,reinterpret_cast<char*>(w)+0x60,sizeof(s)); return s;};
    if (phase=="preset") {
        if (command(state())!=cfg || cfg["preset"]!="footsteps" || cfg["enabled"].toBool() ||
            cfg["preamp"].toDouble()!=-2.5) ExitProcess(55);
        w->findChild<QAbstractButton*>("AudioEqualizerToggle")->click();
        w->findChild<QAbstractButton*>("AudioEqualizerPreset_custom")->click();
        if (state().preset!=4) ExitProcess(57);
        if (state().preamp!=-4.5 || state().bands[9]!=4) ExitProcess(56);
        ExitProcess(0);
    }
    if (phase=="reopen") {
        if(command(state())!=cfg || cfg["preset"]!="custom" || !cfg["enabled"].toBool() ||
            cfg["preamp"].toDouble()!=-4.5) ExitProcess(51);
        for(int i=0;i<10;++i) if(cfg["gains"].toArray()[i].toDouble()!=i-5.) ExitProcess(52);
        cfg=delivered;
        auto dll=LoadLibraryW(L"libRenderer.dll");
        if(!dll) ExitProcess(53);
        double low=tone(dll,cfg,63),high=tone(dll,cfg,8000);
        cfg["enabled"]=false;
        double bypass=tone(dll,cfg,63);
        if(!(low<-6 && high-low>4 && fabs(bypass)<0.05)) ExitProcess(54);
        w->findChild<QAbstractButton*>("AudioEqualizerPreset_footsteps")->click();
        w->findChild<QAbstractButton*>("AudioEqualizerToggle")->click();
        w->hide();
        ExitProcess(0);
    }
    w->findChild<QAbstractButton*>("AudioEqualizerPreset_footsteps")->click();
    w->findChild<QAbstractButton*>("AudioEqualizerToggle")->click();
    w->hide();w->show();
    if(state().enabled || state().preset!=1) ExitProcess(43);
    command(state());
    w->findChild<QAbstractButton*>("AudioEqualizerToggle")->click();
    auto sl=w->findChild<QWidget*>("AudioEqualizerPreamp");
    QMetaObject::invokeMethod(sl,"valueChanged",Q_ARG(double,-4.5));
    void *graphCallback[]{nullptr,w};
    for(int i=0;i<10;++i) {
        double gain=i-5.;
        reinterpret_cast<void(*)(void*,int*,double*)>(base+0xbb560)(graphCallback,&i,&gain);
    }
    auto edited=command(state());
    w->hide(); w->show();
    if(command(state())!=edited || delivered!=edited) ExitProcess(44);
    w->hide();
    ExitProcess(0);
}
};
#include "native-settings.moc"
