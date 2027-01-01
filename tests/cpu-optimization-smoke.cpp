#include <QApplication>
#include <QEventLoop>
#include <QTextStream>
#include <QStandardPaths>
#include "../src/crosshair.h"
#include "../src/cpu_optimization.h"

static int test() {
    using namespace cpuopt;
    const auto topology=Topology::read();
    if (topology.model.isEmpty() || topology.cores.isEmpty() ||
        topology.all().size()!=GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) return 1;
    const auto physical=topology.selection(Physical,{});
    if (physical.size()!=topology.cores.size()) return 2;
    for (qsizetype i=0;i<physical.size();++i) if (!topology.cores[i].contains(physical[i])) return 3;
    const auto excluded=topology.selection(ExcludeFirst,{});
    if (excluded.size()!=topology.all().size()-topology.cores.front().size()) return 4;
    for (auto cpu : topology.cores.front()) if (excluded.contains(cpu)) return 5;
    if (topology.selection(Custom,{physical.front()})!=QList<Logical>{physical.front()}) return 6;
    QTextStream out(stderr);
    out<<topology.model<<" · "<<topology.cores.size()<<" physical / "<<topology.all().size()<<" logical"<<Qt::endl;

    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION child{};
    auto arguments=(QStringLiteral("\"%1\" --cpu-child").arg(QCoreApplication::applicationFilePath())).toStdWString();
    if (!CreateProcessW(nullptr,arguments.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child)) return 7;
    const Handle process(child.hProcess);
    const Handle thread(child.hThread);
    struct EndChild {
        HANDLE child;
        ~EndChild() { TerminateProcess(child,0); WaitForSingleObject(child,2500); }
    } cleanup{process.get()};
    DWORD error=0;
    const bool multi=topology.groups>1;
    const auto original=State::read(process.get(),multi,error);
    if (!original) return 8;
    State wanted=*original;
    wanted.priority=ABOVE_NORMAL_PRIORITY_CLASS;
    if (multi) {
        const auto ids=idsFor(process.get(),physical,error);
        if (!ids) return 9;
        wanted.sets=*ids;
    } else {
        wanted.mask=0;
        for (auto cpu : physical) wanted.mask|=(DWORD_PTR(1)<<numberOf(cpu));
    }
    QString message;
    if (!changeState(process.get(),*original,wanted,multi,message)) {
        out<<message<<Qt::endl;
        return 10;
    }
    if (!changeState(process.get(),wanted,*original,multi,message)) return 11;
    if (!multi) {
        State invalid=*original;
        invalid.mask=0;
        if (changeState(process.get(),*original,invalid,false,message)) return 12;
        const auto actual=State::read(process.get(),false,error);
        if (!actual || !(*actual==*original)) return 13;
    }

    QSettings ini(profileFile(),QSettings::IniFormat);
    const auto previous=ini.value("cpuOptimization/options");
    struct Restore {
        QSettings &ini;
        QVariant previous;
        ~Restore() {
            if (previous.isValid()) ini.setValue("cpuOptimization/options",previous);
            else ini.remove("cpuOptimization/options");
            ini.sync();
        }
    } restore{ini,previous};

    if (!Options{Custom,{physical.front()},ABOVE_NORMAL_PRIORITY_CLASS,true}.save(topology)) return 14;
    const auto saved=Options::read(topology);
    if (!saved.automatic || saved.mode!=Custom || saved.custom!=QSet<Logical>{physical.front()} ||
        saved.priority!=ABOVE_NORMAL_PRIORITY_CLASS) return 15;
    if (!Options{}.save(topology)) return 16;

    QWidget frame;
    frame.setObjectName("OriginalSettingsFrame");
    auto *shell=new QVBoxLayout(&frame);
    auto *body=new QWidget(&frame);
    auto *footer=new QStackedWidget(&frame);
    footer->setObjectName("SettingsFooterStack");
    shell->addWidget(body);
    shell->addWidget(footer);
    auto *bodyLayout=new QHBoxLayout(body);
    auto *navigation=new QWidget(body);
    auto *navigationItems=new QVBoxLayout(navigation);
    auto *anchor=new QPushButton("Engine",navigation);
    anchor->setObjectName("SettingsNav0");
    navigationItems->addWidget(anchor);
    navigationItems->addStretch();
    auto *pages=new QStackedWidget(body);
    auto *engine=new QWidget(pages);
    engine->setObjectName("EngineSettingsPage");
    auto *other=new QWidget(pages);
    pages->addWidget(engine);
    pages->addWidget(other);
    bodyLayout->addWidget(navigation);
    bodyLayout->addWidget(pages,1);

    Controller controller;
    QEvent show(QEvent::Show);
    controller.handle(&frame,&show);
    QCoreApplication::processEvents();
    if (frame.findChild<QWidget *>("ApologyCpuOptimization")) return 22;
    controller.setLicensed(true);
    controller.handle(&frame,&show);
    controller.handle(&frame,&show);
    QCoreApplication::processEvents();
    auto *button=frame.findChild<QPushButton *>("SettingsNavCpuOptimization");
    auto *cpuPage=frame.findChild<QWidget *>("ApologyCpuOptimization");
    if (!button || !cpuPage || pages->count()!=3 || navigationItems->indexOf(button)!=1) return 17;
    auto hints=cpuPage->findChildren<QToolButton *>("ApologyHelp");
    if (hints.size()!=topology.all().size()+5) return 23;
    for (auto *hint:hints) if (hint->text()!="?" || hint->accessibleDescription().isEmpty()) return 24;
    button->click();
    if (pages->currentWidget()!=cpuPage || !footer->isHidden()) return 18;
    const auto mode=cpuPage->findChild<QComboBox *>("CpuOptimizationMode");
    if (!mode) return 19;
    mode->setCurrentIndex(Physical);
    qsizetype checked=0;
    for (auto *box : cpuPage->findChildren<QCheckBox *>()) {
        if (box->objectName().startsWith("CpuThread") && box->isChecked()) ++checked;
    }
    if (checked!=physical.size()) return 20;
    pages->setCurrentWidget(other);
    if (footer->isHidden() || button->isChecked()) return 21;
    out<<"Verified preset selection, process priority and affinity, rollback and native stack fixture."<<Qt::endl;
    return 0;
}

int main(int argc,char **argv) {
    if (argc>1 && QString::fromLatin1(argv[1])=="--cpu-child") {
        Sleep(15000);
        return 0;
    }
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    const int result=test();
    QTextStream(stderr)<<"CPU optimization smoke result: "<<result<<Qt::endl;
    return result;
}

