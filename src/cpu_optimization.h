#pragma once

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include "cpu_optimization_native.h"
#include "settings_help.h"

namespace cpuopt {

class Controller final : public QObject {
public:
    Controller() : topology(Topology::read()), options(Options::read(topology)) {}

    void handle(QWidget *widget,QEvent *event) {
        const auto type=event->type();
        if (type!=QEvent::Show && type!=QEvent::Hide) return;
        const auto id=widget->objectName();
        if (type==QEvent::Show && id=="XantaresTabs" && widget!=tabs) {
            if (auto *bar=qobject_cast<QTabBar *>(widget)) {
                if (tabs) QObject::disconnect(tabs,nullptr,this,nullptr);
                tabs=bar;
                connect(bar,&QTabBar::currentChanged,this,[this] { queueAutomatic(); });
                queueAutomatic();
            }
        }
        if (id=="AppLaunchBackdrop" || qstrcmp(widget->metaObject()->className(),"bs::ui::BootView")==0)
            queueAutomatic();
        if (type==QEvent::Show && (id=="OriginalSettingsFrame" || id=="XantaresSettingsOverlay")) {
            QTimer::singleShot(0,widget,[this,widget] {attachPage(widget);});
        }
        if (type==QEvent::Hide && id=="OriginalSettingsFrame" && page && widget->isAncestorOf(page) &&
            stack && stack->currentWidget()==page && previous && stack->indexOf(previous)>=0) {
            stack->setCurrentWidget(previous);
        }
    }

    void setLicensed(bool allowed) { licensed=allowed; }

    void queueAutomatic() {
        if (!licensed || !options.automatic || automaticQueued) return;
        automaticQueued=true;
        QTimer::singleShot(0,this,[this] {
            automaticQueued=false;
            if (!licensed || !options.automatic || (lastAutomatic && WaitForSingleObject(lastAutomatic.get(),0)==WAIT_TIMEOUT)) return;
            const DWORD pid=findGameProcess();
            if (!pid) return;
            lastAutomatic=Handle(OpenProcess(SYNCHRONIZE,FALSE,pid));
            showStatus(apply(pid,options,false));
        });
    }

private:
    bool licensed=false;
    using SelectionMap=QList<QPair<Logical,QCheckBox *>>;

    static QLayout *containingLayout(QLayout *layout,QWidget *widget) {
        if (!layout) return nullptr;
        for (int i=0;i<layout->count();++i) {
            auto *item=layout->itemAt(i);
            if (item->widget()==widget) return layout;
            if (auto *nested=containingLayout(item->layout(),widget)) return nested;
        }
        return nullptr;
    }

    void attachPage(QWidget *shown) {
        if (!licensed) return;
        auto *frame=shown->objectName()=="OriginalSettingsFrame" ? shown : shown->findChild<QWidget *>("OriginalSettingsFrame");
        if (!frame || frame->findChild<QWidget *>("ApologyCpuOptimization")) return;
        auto *anchor=frame->findChild<QAbstractButton *>("SettingsNav0");
        auto *engine=frame->findChild<QWidget *>("EngineSettingsPage");
        auto *pages=engine ? qobject_cast<QStackedWidget *>(engine->parentWidget()) : nullptr;
        if (!anchor || !pages || !anchor->parentWidget()) return;
        auto *sidebar=anchor->parentWidget();
        auto *nav=qobject_cast<QBoxLayout *>(containingLayout(sidebar->layout(),anchor));
        if (!nav) return;

        auto *section=createPage(pages);
        auto *action=new QPushButton(QStringLiteral("CPU Optimization"),sidebar);
        action->setObjectName("SettingsNavCpuOptimization");
        action->setCheckable(true);
        action->setAutoDefault(false);
        action->setFixedHeight(qMax(anchor->minimumHeight(),40));
        action->setSizePolicy(anchor->sizePolicy());
        int last=nav->indexOf(anchor);
        QList<QPointer<QAbstractButton>> controls;
        for (const auto name : {"SettingsNav0","SettingsNav1","SettingsNav2","SettingsNav3","SettingsNav4","SettingsNav5","SettingsNav6"}) {
            if (auto *button=sidebar->findChild<QAbstractButton *>(name)) {
                last=qMax(last,nav->indexOf(button));
                controls.append(button);
            }
        }
        nav->insertWidget(last+1,action);
        pages->addWidget(section);
        stack=pages;
        page=section;
        previous=pages->currentWidget();
        QPointer<QWidget> footer=frame->findChild<QWidget *>("SettingsFooterStack");
        auto footerWasVisible=std::make_shared<bool>(false);
        connect(action,&QPushButton::clicked,section,[this,pages,section,action] {
            if (pages->currentWidget()!=section) pages->setCurrentWidget(section);
            action->setChecked(true);
            showStatus(currentStatus());
        });
        connect(pages,&QStackedWidget::currentChanged,section,
            [this,pages,section,action,footer,footerWasVisible,controls](int) {
                const bool selected=pages->currentWidget()==section;
                const bool wasSelected=sectionSelected;
                sectionSelected=selected;
                if (!selected) previous=pages->currentWidget();
                action->setChecked(selected);
                for (const auto &button : controls) if (button) {
                    button->setProperty("apologyCpuPageActive",selected);
                    button->update();
                }
                if (footer && selected) {
                    *footerWasVisible=!footer->isHidden();
                    footer->hide();
                } else if (footer && wasSelected && *footerWasVisible) {
                    footer->show();
                }
            });
    }

    QWidget *createPage(QWidget *parent) {
        auto *pane=new QWidget(parent);
        pane->setObjectName("ApologyCpuOptimization");
        auto *layout=new QVBoxLayout(pane);
        layout->setContentsMargins(24,14,18,12);
        layout->setSpacing(8);
        auto *model=new QLabel(topology.model.isEmpty()?QStringLiteral("Модель CPU недоступна"):topology.model,pane);
        model->setObjectName("CpuOptimizationModel");
        model->setTextFormat(Qt::PlainText);
        model->setWordWrap(true);
        layout->addWidget(model);
        auto *description=new QLabel(QStringLiteral("Физических ядер: %1 · Логических процессоров: %2")
            .arg(topology.cores.size()).arg(topology.all().size()),pane);
        description->setObjectName("CpuOptimizationTopology");
        if (topology.groups>1) description->setToolTip(QStringLiteral("Используются CPU Sets по умолчанию процесса. Явные ограничения отдельных потоков сохраняют приоритет."));
        layout->addWidget(description);
        auto *form=new QFormLayout;
        form->setHorizontalSpacing(14);
        form->setVerticalSpacing(5);
        auto *mode=new QComboBox(pane);
        mode->setObjectName("CpuOptimizationMode");
        mode->addItems({"Default","Physical Cores","Exclude Core 0","Custom"});
        mode->setCurrentIndex(options.mode);
        form->addRow(QStringLiteral("Распределение CPU"),settings_help::beside(mode,"Распределение CPU",
            "Default разрешает все потоки, Physical Cores оставляет по одному на ядро, Exclude Core 0 исключает первое ядро, Custom даёт ручной выбор. Сравни один режим с Default при Normal. Следи за пиками загрузки и рывками."));
        auto *priority=new QComboBox(pane);
        priority->setObjectName("CpuOptimizationPriority");
        priority->addItems({"Normal","Above Normal"});
        priority->setCurrentIndex(options.priority==ABOVE_NORMAL_PRIORITY_CLASS?1:0);
        form->addRow(QStringLiteral("Приоритет HD-Player"),settings_help::beside(priority,"Приоритет HD-Player",
            "Above Normal даёт игре больше времени при конкуренции за CPU. Сравни с Normal на тех же ядрах во время записи. Если страдают звук или запись, верни Normal."));
        layout->addLayout(form);

        auto *scroll=new QScrollArea(pane);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setMinimumHeight(95);
        scroll->setStyleSheet("QScrollArea, QWidget#CpuCoreGrid {background:transparent;border:0;}");
        auto *gridContents=new QWidget(scroll);
        gridContents->setObjectName("CpuCoreGrid");
        auto *grid=new QGridLayout(gridContents);
        grid->setContentsMargins(2,2,6,2);
        grid->setVerticalSpacing(3);
        SelectionMap choices;
        for (qsizetype core=0;core<topology.cores.size();++core) {
            auto *tile=new QWidget(gridContents);
            auto *row=new QHBoxLayout(tile);
            row->setContentsMargins(2,2,2,2);
            row->setSpacing(5);
            row->addWidget(new QLabel(QStringLiteral("Ядро %1").arg(core),tile));
            for (const auto cpu : topology.cores[core]) {
                const auto label=topology.groups>1 ? QStringLiteral("%1:%2").arg(groupOf(cpu)).arg(numberOf(cpu))
                                                  : QString::number(numberOf(cpu));
                auto *button=new QCheckBox(label,tile);
                button->setObjectName(QStringLiteral("CpuThread%1").arg(cpu));
                button->setAccessibleName(QStringLiteral("Логический процессор %1").arg(label));
                row->addWidget(button);
                row->addWidget(settings_help::button(tile,button->accessibleName(),
                    QStringLiteral("В Custom галочка разрешает игре поток %1 ядра %2. Измени только его и нажми «Применить». Сравни время кадра и пик CPU. Оставь хотя бы один поток, иначе игра не получит выбранный набор.")
                        .arg(label).arg(core)));
                choices.append({cpu,button});
            }
            row->addStretch(1);
            grid->addWidget(tile,int(core)/2,int(core)%2);
        }
        grid->setRowStretch(int((topology.cores.size()+1)/2),1);
        grid->setColumnStretch(0,1);
        grid->setColumnStretch(1,1);
        scroll->setWidget(gridContents);
        scroll->viewport()->setAutoFillBackground(false);
        layout->addWidget(scroll,1);
        auto *automatic=new QCheckBox(QStringLiteral("Применять при запуске игрового процесса"),pane);
        automatic->setObjectName("CpuOptimizationAutomatic");
        automatic->setChecked(options.automatic);
        layout->addLayout(settings_help::beside(automatic,"При запуске",
            "Повторяет выбранное распределение и приоритет для нового процесса игры. Включи после ручного теста, нажми «Применить», перезапусти игру и сверь статус. При рывках отключи и сохрани снова."));
        auto *status=new QLabel(pane);
        status->setObjectName("CpuOptimizationStatus");
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        status->setMinimumHeight(32);
        feedback=status;
        layout->addWidget(status);

        auto *buttons=new QHBoxLayout;
        auto *applyButton=new QPushButton(QStringLiteral("Применить"),pane);
        applyButton->setObjectName("CpuOptimizationApply");
        applyButton->setAutoDefault(false);
        auto *reset=new QPushButton(QStringLiteral("Полный сброс"),pane);
        reset->setObjectName("CpuOptimizationReset");
        reset->setAutoDefault(false);
        buttons->addStretch(1);
        buttons->addLayout(settings_help::beside(reset,"Полный сброс",
            "Убирает сохранённую настройку CPU и пытается вернуть исходные параметры процесса. Сначала запиши свой набор. Проверь статус и повтори тот же замер FPS."));
        buttons->addLayout(settings_help::beside(applyButton,"Применить",
            "Сохраняет выбор и применяет его к найденному HD-Player. Измени один пункт, нажми и сверь статус. Проверь на том же маршруте с включённым временем кадра."));
        layout->addLayout(buttons);

        auto draft=std::make_shared<QSet<Logical>>(options.custom);
        auto customVisited=std::make_shared<bool>(!draft->isEmpty() || options.mode==Custom);
        auto present=[this,choices,draft](int index) {
            const auto selected=topology.selection(Mode(index),*draft);
            for (const auto &[number,box] : choices) {
                const QSignalBlocker blocked(box);
                box->setEnabled(index==Custom);
                box->setChecked(selected.contains(number));
            }
        };
        for (const auto &[number,box] : choices)
            connect(box,&QCheckBox::toggled,pane,[draft,number](bool on) {
                if (on) draft->insert(number);
                else draft->remove(number);
            });
        int previousMode=options.mode;
        connect(mode,&QComboBox::currentIndexChanged,pane,
            [this,present,draft,customVisited,previousMode](int next) mutable {
                if (next==Custom && !*customVisited) {
                    const auto selected=topology.selection(Mode(previousMode),{});
                    *draft=QSet<Logical>(selected.cbegin(),selected.cend());
                    *customVisited=true;
                }
                present(next);
                previousMode=next;
            });
        present(options.mode);

        if (topology.cores.isEmpty()) {
            mode->setEnabled(false);
            automatic->setEnabled(false);
            applyButton->setEnabled(false);
        }
        connect(applyButton,&QPushButton::clicked,pane,[this,mode,priority,automatic,draft] {
            const Options wanted{Mode(mode->currentIndex()),*draft,
                DWORD(priority->currentIndex()==1?ABOVE_NORMAL_PRIORITY_CLASS:NORMAL_PRIORITY_CLASS),automatic->isChecked()};
            if (topology.selection(wanted.mode,wanted.custom).isEmpty()) {
                showStatus(QStringLiteral("Выбери хотя бы один доступный логический процессор."));
                return;
            }
            if (!wanted.save(topology)) {
                showStatus(QStringLiteral("Не удалось сохранить настройки Apology."));
                return;
            }
            options=wanted;
            lastAutomatic=Handle();
            const DWORD pid=findGameProcess();
            if (!pid) {
                showStatus(QStringLiteral("Настройки сохранены. Однозначно определить запущенный HD-Player не удалось."));
                return;
            }
            lastAutomatic=Handle(OpenProcess(SYNCHRONIZE,FALSE,pid));
            showStatus(apply(pid,options,false));
        });
        connect(reset,&QPushButton::clicked,pane,[this,mode,priority,automatic,draft,customVisited,present] {
            if (!resetAll()) return;
            draft->clear();
            *customVisited=false;
            mode->setCurrentIndex(Default);
            priority->setCurrentIndex(0);
            automatic->setChecked(false);
            present(Default);
        });
        return pane;
    }

    static std::optional<State> findOriginal(const QSettings &settings,DWORD pid,quint64 timestamp,bool multigroup) {
        const auto saved=settings.value("cpuOptimization/original").toMap();
        if (!timestamp || saved.value("pid").toUInt()!=pid ||
            saved.value("creation").toULongLong()!=timestamp || saved.value("multigroup").toBool()!=multigroup) return {};
        State original;
        original.priority=saved.value("priority").toUInt();
        original.mask=DWORD_PTR(saved.value("mask").toULongLong());
        for (const auto &id : saved.value("sets").toList()) original.sets.append(id.toUInt());
        std::sort(original.sets.begin(),original.sets.end());
        if (!original.priority || (!multigroup && !original.mask)) return {};
        return original;
    }

    static bool saveOriginal(QSettings &settings,DWORD pid,quint64 timestamp,bool multigroup,const State &state) {
        QVariantList ids;
        for (const auto id : state.sets) ids.append(uint(id));
        settings.setValue("cpuOptimization/original",QVariantMap{{"pid",uint(pid)},{"creation",qulonglong(timestamp)},
            {"multigroup",multigroup},{"priority",uint(state.priority)},{"mask",qulonglong(state.mask)},{"sets",ids}});
        settings.sync();
        return settings.status()==QSettings::NoError;
    }

    QString apply(DWORD pid,const Options &wanted,bool restore,bool *success=nullptr) const {
        const Handle process(OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_SET_INFORMATION,FALSE,pid));
        if (!process) return errorText(QStringLiteral("HD-Player недоступен для изменения"),GetLastError());
        const auto timestamp=creationTime(process.get());
        if (!timestamp) return errorText(QStringLiteral("Не удалось проверить запуск HD-Player"),GetLastError());
        const bool multigroup=topology.groups>1;
        DWORD error=0;
        const auto current=State::read(process.get(),multigroup,error);
        if (!current) return errorText(QStringLiteral("Не удалось прочитать текущие параметры HD-Player"),error);

        QSettings settings(profileFile(),QSettings::IniFormat);
        const auto original=findOriginal(settings,pid,timestamp,multigroup);
        const auto initial=original.value_or(*current);
        State target=initial;
        if (!restore) {
            target.priority=wanted.priority;
            if (wanted.mode!=Default) {
                const auto chosen=topology.selection(wanted.mode,wanted.custom);
                if (chosen.isEmpty()) return QStringLiteral("Выбранный режим оставляет процесс без доступных CPU.");
                if (!multigroup) {
                    target.mask=0;
                    for (const auto cpu : chosen) target.mask|=(DWORD_PTR(1)<<numberOf(cpu));
                } else {
                    const auto ids=idsFor(process.get(),chosen,error);
                    if (!ids) return errorText(QStringLiteral("Выбранные CPU Sets недоступны этому процессу"),error);
                    target.sets=*ids;
                }
            }
        }

        if (!(*current==target)) {
            if (!original && !restore && !saveOriginal(settings,pid,timestamp,multigroup,initial))
                return QStringLiteral("Не удалось сохранить исходные параметры. Применение отменено.");
            QString message;
            if (!changeState(process.get(),*current,target,multigroup,message)) return message;
        }

        if (restore) {
            settings.remove("cpuOptimization/original");
            settings.sync();
            if (settings.status()!=QSettings::NoError)
                return QStringLiteral("Параметры HD-Player восстановлены, но файл Apology недоступен для записи.");
        }
        if (success) *success=true;
        if (restore) return QStringLiteral("Исходное распределение и исходный приоритет восстановлены.");
        return QStringLiteral("HD-Player %1 · %2 · %3").arg(pid).arg(affinityName(target,multigroup),priorityName(target.priority));
    }
    QString affinityName(const State &state,bool multigroup) const {
        if (multigroup) return state.sets.isEmpty() ? QStringLiteral("CPU Sets Windows по умолчанию")
                        : QStringLiteral("%1 CPU Sets").arg(state.sets.size());
        QStringList cpus;
        for (const auto cpu : topology.all())
            if (groupOf(cpu)==0 && (state.mask&(DWORD_PTR(1)<<numberOf(cpu)))) cpus.append(QString::number(numberOf(cpu)));
        return QStringLiteral("CPU %1").arg(cpus.join(", "));
    }

    QString currentStatus() const {
        if (topology.cores.isEmpty()) return QStringLiteral("Windows не вернула топологию ядер.");
        const DWORD pid=findGameProcess();
        if (!pid) return QStringLiteral("HD-Player ещё не запущен или активны несколько экземпляров.");
        const Handle process(OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pid));
        if (!process) return errorText(QStringLiteral("Не удалось прочитать HD-Player"),GetLastError());
        DWORD error=0;
        const bool multigroup=topology.groups>1;
        const auto current=State::read(process.get(),multigroup,error);
        if (!current) return errorText(QStringLiteral("Не удалось прочитать распределение CPU"),error);
        return QStringLiteral("Сейчас HD-Player %1 · %2 · %3")
            .arg(pid).arg(affinityName(*current,multigroup),priorityName(current->priority));
    }

    bool resetAll() {
        const DWORD pid=findGameProcess();
        QSettings settings(profileFile(),QSettings::IniFormat);
        if (pid) {
            bool confirmed=false;
            const auto message=apply(pid,Options{},true,&confirmed);
            if (!confirmed) {showStatus(message); return false;}
        } else {
            const auto original=settings.value("cpuOptimization/original").toMap();
            const DWORD previousPid=original.value("pid").toUInt();
            const Handle previousProcess(previousPid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,previousPid) : nullptr);
            if (previousProcess && creationTime(previousProcess.get())==original.value("creation").toULongLong()) {
                showStatus(QStringLiteral("Открой нужный экземпляр HD-Player и повтори сброс."));
                return false;
            }
            settings.remove("cpuOptimization/original");
            settings.sync();
        }
        if (!Options{}.save(topology)) {
            showStatus(QStringLiteral("Не удалось сбросить сохранённые настройки Apology."));
            return false;
        }
        options={};
        lastAutomatic=Handle();
        showStatus(pid ? QStringLiteral("Исходные параметры HD-Player восстановлены. Автоприменение выключено.")
                       : QStringLiteral("Настройки сброшены. Автоприменение выключено."));
        return true;
    }

    void showStatus(const QString &message) const { if (feedback) feedback->setText(message); }

    Topology topology;
    Options options;
    QPointer<QTabBar> tabs;
    QPointer<QWidget> page,previous;
    QPointer<QStackedWidget> stack;
    QPointer<QLabel> feedback;
    Handle lastAutomatic;
    bool automaticQueued=false,sectionSelected=false;
};

} // namespace cpuopt
