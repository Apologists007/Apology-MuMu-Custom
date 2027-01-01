#pragma once

#include <QColorDialog>
#include <QAbstractItemView>
#include <QFontMetrics>
#include <QGridLayout>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>
#include <chrono>
#include "performance_metrics.h"
#include "settings_help.h"
#include "performance_vulkan.h"
#include "performance_cpu_sensors.h"
#include "performance_benchmark.h"
#include "performance_history_ui.h"
#include <QToolTip>
#include <QInputDialog>
#include <QRegularExpression>
#include <QSlider>

namespace performance {

inline QKeySequence bindSequence(QString text) {
    text.replace("Win+","Meta+");
    text.replace(QRegularExpression(QStringLiteral("(^|\\+)Num([0-9])$")),QStringLiteral("\\1Num+\\2"));
    return QKeySequence::fromString(text,QKeySequence::PortableText);
}

class Monitor final : public QThread {
public:
    Monitor(Options options,DWORD pid,QObject *receiver,std::function<void(Sample)> deliver,
            int seconds=-1,QJsonObject config={},std::function<void(bool)> completed={})
        : QThread(receiver), options(std::move(options)), pid(pid), receiver(receiver), deliver(std::move(deliver)),
          seconds(seconds),config(std::move(config)),completed(std::move(completed)) {}

    void setHudActive(bool value) { deliverSamples.store(value,std::memory_order_relaxed); }

    void stop() {
        const QMutexLocker lock(&mutex);
        if (!stopped) {
            stopped=true;
            stoppedAt=std::chrono::steady_clock::now();
        }
        wake.wakeAll();
    }

protected:
    void run() override {
        bool cancelled=false;
        {
            const QMutexLocker lock(&mutex);
            cancelled=stopped;
        }
        if (cancelled) {
            if (seconds>=0) notify(false);
            return;
        }
        EngineFrames frames(pid);
        apology_fg::rate_sampler generationRates;
        WindowsCounters counters(options);
        CpuSensors cpuSensors(options);
        const bool useFrames=options.has(Fps)||options.has(FrameTime);
        std::unique_ptr<benchmark::PresentCapture> trace;
        std::unique_ptr<benchmark::Report> report;
        using Clock=std::chrono::steady_clock;
        Clock::time_point startedAt;
        double elapsed=0;
        HANDLE target=nullptr;
        if (seconds>=0) {
            report=std::make_unique<benchmark::Report>();
            report->config=config;
            // Only the selected canvas PID (or a uniquely discovered renderer) is traced.
            frames.locate();
            target=OpenProcess(SYNCHRONIZE,FALSE,frames.gamePid());
            trace=std::make_unique<benchmark::PresentCapture>();
            startedAt=Clock::now();
            trace->start(frames.gamePid(),seconds);
        }
        const int limit=seconds>0?seconds:benchmark::maxSeconds;
        auto benchmarkElapsed=[&] {
            return std::chrono::duration<double>((stopped?stoppedAt:Clock::now())-startedAt).count();
        };
        for (;;) {
            {
                const QMutexLocker lock(&mutex);
                if (report) elapsed=benchmarkElapsed();
                if (stopped || (report && (elapsed>=limit ||
                    (target && WaitForSingleObject(target,0)==WAIT_OBJECT_0)))) break;
            }
            QElapsedTimer cycle;cycle.start();
            Sample result;
            if (useFrames) frames.sample(result,options);
            else if (!pid) frames.locate(false);
            const auto sampledAt=Clock::now();
            if (deliverSamples.load(std::memory_order_relaxed))
                result.frameGeneration=generationRates.sample(pid?pid:frames.gamePid());
            counters.sample(result,options,frames.gamePid());
            cpuSensors.sample(result);
            if (trace) trace->checkLimit();
            const QMutexLocker lock(&mutex);
            if (report) {
                elapsed=benchmarkElapsed();
                const double sampleTime=std::chrono::duration<double>(sampledAt-startedAt).count();
                if (sampleTime<=qMin(double(limit),elapsed)) report->add(sampleTime,result);
            }
            if (stopped) break;
            if (deliver && deliverSamples.load(std::memory_order_relaxed)) QMetaObject::invokeMethod(receiver,
                [deliver=deliver,result=std::move(result)]() mutable {
                deliver(std::move(result));
            },Qt::QueuedConnection);
            qint64 delay=qMax<qint64>(1,options.interval-cycle.elapsed());
            if (report) delay=qMin(delay,qMax<qint64>(1,qint64((limit-elapsed)*1000)));
            wake.wait(&mutex,unsigned(delay));
        }
        if (report) {
            if (target) CloseHandle(target);
            report->duration=qBound(0.,elapsed,double(limit));
            report->trace=trace->finish(report->duration);
            const bool saved=benchmark::storeReport(report->json());
            notify(saved);
        }
    }

private:
    void notify(bool saved) {
        if (completed) QMetaObject::invokeMethod(receiver,[completed=completed,saved] {completed(saved);},Qt::QueuedConnection);
    }
    Options options;
    DWORD pid;
    QObject *receiver;
    std::function<void(Sample)> deliver;
    std::atomic_bool deliverSamples{false};
    QMutex mutex;
    QWaitCondition wake;
    bool stopped=false;
    std::chrono::steady_clock::time_point stoppedAt;
    int seconds;
    QJsonObject config;
    std::function<void(bool)> completed;
};

using HudRows=QList<QPair<QString,QString>>;

class Hud final : public QWidget {
public:
    explicit Hud(QWidget *owner,const Options &options)
        : QWidget(owner,Qt::Tool|Qt::FramelessWindowHint|Qt::WindowTransparentForInput|Qt::WindowDoesNotAcceptFocus),
          textColor(options.color), opacity(options.opacity) {
        setObjectName("ApologyPerformanceHud");
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        QFont type("Segoe UI");
        type.setPixelSize(options.size);
        setFont(type);
        const QSettings settings(profileFile(),QSettings::IniFormat);
        theme=apologyPalette(qBound(0,settings.value("appearance/theme",0).toInt(),4),
            settings.value("appearance/primary",QColor("#b9c2d3")).value<QColor>(),
            settings.value("appearance/secondary",QColor("#545467")).value<QColor>());
        animate=options.rgb && settings.value("appearance/rgb",false).toBool();
        const int speed=qBound(1,settings.value("appearance/speed",32).toInt(),100);
        phasePerMs=(.002+speed*.00021)/42.;
        animation.setInterval(84);
        connect(&animation,&QTimer::timeout,this,[this] {
            if (isVisible()) update();
        });
    }

    void apply(const HudRows &next) {
        if (rows==next) return;
        rows=next;
        const auto metrics=fontMetrics();
        int keys=0,values=0;
        for (const auto &[key,value] : rows) {
            keys=qMax(keys,metrics.horizontalAdvance(key));
            values=qMax(values,metrics.horizontalAdvance(value));
        }
        resize(keys+values+38,(metrics.height()+3)*int(rows.size())+15);
        update();
    }

protected:
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        if (animate) {phase.start();animation.start();}
    }
    void hideEvent(QHideEvent *event) override {
        animation.stop();
        QWidget::hideEvent(event);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor accent=animate && phase.isValid()
            ? QColor::fromHslF(float(std::fmod(phase.elapsed()*phasePerMs,1.)),.43f,.71f)
            : theme.accent;
        const auto bounds=QRectF(rect()).adjusted(.5,.5,-.5,-.5);
        if (opacity>0) {
            QColor border=accent;
            border.setAlpha(qRound(opacity*1.65));
            painter.setPen(QPen(border,1));
            auto fill = gothic::surface(theme);
            fill.setAlpha(qRound(opacity*2.55));
            painter.setBrush(fill);
            painter.drawPath(gothic::bevel(bounds,6));
        }
        const auto metrics=fontMetrics();
        int y=7+metrics.ascent();
        for (const auto &[key,value] : rows) {
            painter.setPen(gothic::ink(accent));
            painter.drawText(11,y,key);
            painter.setPen(textColor);
            painter.drawText(width()-11-metrics.horizontalAdvance(value),y,value);
            y+=metrics.height()+3;
        }
    }

private:
    HudRows rows;
    ApologyPalette theme;
    QColor textColor;
    int opacity;
    bool animate=false;
    double phasePerMs=0;
    QElapsedTimer phase;
    QTimer animation;
};

class Controller final : public QObject {
public:
    Controller() : options(Options::read()), fgMetrics(apology_fg::saved_hud()) {
        QSettings settings(profileFile(),QSettings::IniFormat);
        settingsFps=settings.value("performance/settingsFps",options.enabled && options.has(Fps)).toBool();
        benchmarkBind=QKeySequence::fromString(settings.value("performance/benchmarkBind").toString(),QKeySequence::PortableText);
        duration=settings.value("performance/benchmarkDuration",60).toInt();
        if (duration!=0 && duration!=30 && duration!=60 && duration!=120) duration=60;
    }

    ~Controller() override {
        if (monitor) {
            monitor->stop();
            monitor->wait();
            delete monitor;
        }
        delete hud;
    }

    void setLicensed(bool allowed,bool fgAllowed) {
        licensed=allowed;
        frameGenerationLicensed=fgAllowed;
        if (!allowed) stopBenchmark();
        setContext(window,active);
    }

    const QKeySequence &shortcut() const { return options.shortcut; }
    const QKeySequence &benchmarkShortcut() const { return benchmarkBind; }
    bool benchmarkActive() const {return benchmarking;}
    void toggleBenchmark(int selectedDuration=-1) {
        if (benchmarking) {stopBenchmark();return;}
        if (!licensed || !window) return;
        benchmarking=true;
        ending=false;
        benchmarkConfig=snapshot();
        runDuration=selectedDuration<0?duration:selectedDuration;
        // Wait for the HUD collector to exit before starting the benchmark collector.
        if (monitor) {++generation;monitor->stop();}
        else start();
        message(QStringLiteral("Бенчмарк запущен"));
    }
    void stopBenchmark() {
        if (!benchmarking || ending) return;
        if (monitor && workerBenchmark) {
            ending=true;
            monitor->stop();
            message(QStringLiteral("Завершение бенчмарка…"));
        } else {
            benchmarking=false;
            message(QStringLiteral("Замер отменён до запуска"));
        }
    }

    void setContext(QWidget *owner,bool gameVisible) {
        window=owner;
        const bool becameActive=!active && gameVisible;
        active=gameVisible;
        const auto fg=active && frameGenerationLicensed && window ? apology_fg::open_control(findCanvas(window).pid) : nullptr;
        fgHud=fg && fg->enabled();
        if (becameActive && !pendingNotice.isEmpty() && window) {
            QToolTip::showText(window->mapToGlobal(QPoint(24,24)),pendingNotice,window,QRect(),2500);
            pendingNotice.clear();
        }
        if (!window) stopBenchmark();
        if (monitor) monitor->setHudActive(wantsHud());
        if (!wantsHud()) {
            hideHud();
            if (!benchmarking && monitor && !workerBenchmark) {++generation;monitor->stop();}
        }
        start();
    }

    bool settingsFpsEnabled() const { return settingsFps; }

    void bindSettingsFps(QCheckBox *check) {
        fpsControls.removeIf([](const QPointer<QCheckBox> &control) {return control.isNull();});
        fpsControls.append(check);
        check->setChecked(settingsFps);
        connect(check,&QCheckBox::toggled,this,[this,check](bool enabled) {
            if (setSettingsFps(enabled)) return;
            const QSignalBlocker blocked(check);
            check->setChecked(settingsFps);
        });
    }

    bool setSettingsFps(bool enabled) {
        if (settingsFps==enabled) return true;
        QSettings settings(profileFile(),QSettings::IniFormat);
        settings.setValue("performance/settingsFps",enabled);
        settings.sync();
        if (settings.status()!=QSettings::NoError) return false;
        settingsFps=enabled;
        for (const auto &check : fpsControls) {
            if (!check) continue;
            const QSignalBlocker blocked(check.data());
            check->setChecked(enabled);
        }
        hideHud();
        if (enabled && monitor && !workerBenchmark && !(monitorMask & (1u<<Fps))) {
            ++generation;
            monitor->stop();
        }
        setContext(window,active);
        return true;
    }

    void position() {
        if (!hud || !window) return;
        const auto area=window->contentsRect();
        const bool right=(options.corner & 1)!=0;
        const bool bottom=(options.corner & 2)!=0;
        const QPoint point(right?qMax(12,area.width()-hud->width()-12):12,
                           bottom?qMax(44,area.height()-hud->height()-14):44);
        hud->move(window->mapToGlobal(area.topLeft()+point));
    }

    void toggle() {
        if (!licensed) return;
        auto changed=options;
        changed.enabled=!changed.enabled;
        if (changed.save()) options=changed;
        setContext(window,active);
    }

    QWidget *createPane(QWidget *parent,const std::function<void(bool)> &capture,
                        const std::function<QString(const QKeySequence &)> &validate,
                        const std::function<void()> &bindChanged,
                        const std::function<QString()> &hideStock,
                        const std::function<QString(const QKeySequence &)> &validateBenchmark={}) {
        auto *pane=new QWidget(parent);
        pane->setObjectName("QuickPerformance");
        auto *column=new QVBoxLayout(pane);
        column->setContentsMargins(12,10,12,8);

        auto *tabs=new QTabWidget(pane);
        column->addWidget(tabs,1);
        auto *graphics=new QWidget(tabs);
        auto *graphicsLayout=new QVBoxLayout(graphics);
        graphicsLayout->addWidget(vulkanControls(graphics,[this] { return licensed ? findCanvas(window).pid : 0; }));
        graphicsLayout->addStretch();
        tabs->addTab(graphics,QStringLiteral("Эффекты"));
        auto *overlay=new QWidget(tabs);
        auto *overlayLayout=new QVBoxLayout(overlay);
        overlayLayout->setContentsMargins(0,0,0,0);
        tabs->addTab(overlay,QStringLiteral("Оверлей"));
        auto *scroll=new QScrollArea(overlay);
        scroll->setObjectName("PerformanceOverlayScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setStyleSheet(QStringLiteral("QScrollArea, QWidget#PerformanceFields {background:transparent;border:0;}"));
        auto *fields=new QWidget(scroll);
        fields->setObjectName("PerformanceFields");
        auto *form=new QGridLayout(fields);
        form->setContentsMargins(0,0,8,0);
        form->setVerticalSpacing(5);
        auto *enabled=new QCheckBox(QStringLiteral("Показывать оверлей в игре"),fields);
        enabled->setObjectName("PerformanceEnabled");
        enabled->setProperty("apologySwitch", true);
        enabled->setChecked(options.enabled);
        form->addLayout(settings_help::beside(enabled,"Оверлей",
            "Показывает выбранные показатели поверх игры. Включи только FPS, сохрани и закрой F6. Сравни время кадра с выключенным оверлеем, затем добавляй датчики по одному."),0,0,1,2);

        auto *bind=new PhraseBindButton(options.shortcut.toString(QKeySequence::PortableText),true,capture,fields,false);
        bind->setObjectName("PerformanceBind");
        bind->setToolTip(QStringLiteral("Нажми на поле и затем на клавишу. Backspace очищает бинд."));
        form->addWidget(new QLabel(QStringLiteral("Бинд оверлея"),fields),0,2);
        form->addLayout(settings_help::beside(bind,"Бинд оверлея",
            "Показывает и скрывает статистику без F6. Назначь свободную клавишу и проверь её в игре после сохранения. Избегай совпадений с записью и замером."),0,3);

        auto *corner=new QComboBox(fields);
        corner->addItems({QStringLiteral("Слева сверху"),QStringLiteral("Справа сверху"),
                          QStringLiteral("Слева снизу"),QStringLiteral("Справа снизу")});
        corner->setCurrentIndex(options.corner);
        form->addWidget(new QLabel(QStringLiteral("Расположение"),fields),1,0);
        form->addLayout(settings_help::beside(corner,"Расположение",
            "Переносит статистику в выбранный угол. Сравни два угла при одном размере текста и проверь, что карта и счёт видны."),1,1);
        auto *interval=new QSpinBox(fields);
        interval->setRange(500,5000);
        interval->setSingleStep(250);
        interval->setSuffix(QStringLiteral(" мс"));
        interval->setValue(options.interval);
        form->addWidget(new QLabel(QStringLiteral("Обновление"),fields),1,2);
        form->addLayout(settings_help::beside(interval,"Обновление",
            "Меньший интервал быстрее показывает изменения, но чаще опрашивает датчики. Сравни 500 и 1000 мс с тем же набором метрик. Следи за нагрузкой CPU и рывками."),1,3);

        auto *size=new QSpinBox(fields);
        size->setRange(9,28);
        size->setValue(options.size);
        form->addWidget(new QLabel(QStringLiteral("Размер текста"),fields),2,0);
        form->addLayout(settings_help::beside(size,"Размер текста",
            "Увеличивает цифры и занимаемое место. Проверь один шаг в игре с тем же фоном. Подбери угол, где текст не закрывает интерфейс."),2,1);
        auto *alpha=new QSpinBox(fields);
        alpha->setRange(0,100);
        alpha->setSuffix("%");
        alpha->setValue(options.opacity);
        form->addWidget(new QLabel(QStringLiteral("Непрозрачность фона"),fields),2,2);
        form->addLayout(settings_help::beside(alpha,"Непрозрачность фона",
            "Чем выше процент, тем плотнее подложка. Сравни на светлой стене с тем же цветом цифр. Убедись, что под оверлеем видно игру."),2,3);

        auto *color=new QPushButton(QStringLiteral("Цвет текста"),fields);
        color->setAutoDefault(false);
        auto *stock=new QPushButton(QStringLiteral("Отключить штатный FPS"),fields);
        stock->setAutoDefault(false);
        form->addLayout(settings_help::beside(color,"Цвет текста",
            "Меняет цвет показателей. Проверь один оттенок на светлой и тёмной сценах при отключённых RGB-акцентах, затем подстрой непрозрачность фона."),3,0,1,2);
        form->addLayout(settings_help::beside(stock,"Штатный FPS",
            "Убирает встроенный счётчик, если рядом уже есть FPS Apology. Включи FPS рендера, нажми кнопку и проверь, что остался один счётчик."),3,2,1,2);
        auto selectedColor=std::make_shared<QColor>(options.color);
        connect(color,&QPushButton::clicked,fields,[fields,selectedColor,color] {
            const QColor picked=QColorDialog::getColor(*selectedColor,fields,QStringLiteral("Цвет текста"),
                                                       QColorDialog::DontUseNativeDialog);
            if (!picked.isValid()) return;
            *selectedColor=picked;
            color->setText(QStringLiteral("Цвет текста · %1").arg(picked.name()));
        });
        auto *rgb=new QCheckBox(QStringLiteral("RGB-акценты из темы Apology"),fields);
        rgb->setChecked(options.rgb);
        form->addLayout(settings_help::beside(rgb,"RGB-акценты",
            "Использует переливы текущей темы. Включи их при неизменной подложке и проверь, читаются ли цифры на всех оттенках. Если отвлекают, оставь постоянный цвет."),4,0,1,4);
        std::array<QCheckBox *,Count> flags{};
        static constexpr const char *metricHelp[]{
            "Частота кадров игрового рендера. Переключается сразу. Сравни один маршрут до и после эффекта вместе с интервалом кадра. Генерацию оцени отдельно.",
            "Общая занятость процессора. Закрой одно фоновое приложение и повтори замер. Смотри также пик CPU, среднее может скрывать перегрузку одного потока.",
            "Занятость видеокарты. Отключи один эффект и сравни с FPS. Если видеокарта загружена почти полностью, проверь также время генерации.",
            "Общая температура процессора. Сравни начало и конец длинного прогона с одним лимитом FPS. Следи одновременно за частотой и троттлингом.",
            "Нагрев видеокарты. Сравни два одинаковых прогона с одним изменением эффекта. Смотри на частоту и признаки троттлинга после прогрева.",
            "Показывает рабочую частоту CPU. Сравни одинаковую сцену сразу и после прогрева. Падение оцени вместе с нагрузкой и температурой.",
            "Частота видеокарты. Измени один эффект и повтори сцену. Сопоставь с загрузкой GPU и нагревом, на малой нагрузке частота может снижаться.",
            "Потребляемая процессором мощность. Сравни один и тот же маршрут с лимитом FPS и без него. Проверь температуру после прогрева.",
            "Мощность видеокарты. Отключи только генерацию и сравни ватты вместе с FPS. Проверь, стоит ли прирост плавности дополнительного нагрева.",
            "Занятая оперативная память системы. Сравни до и после запуска игры. При нехватке закрой одно приложение и проверь интервалы кадров.",
            "Занятая видеопамять. Снизь только разрешение и повтори маршрут. Сверь с рывками и загрузкой GPU при смене сцены.",
            "Среднее время между исходными кадрами в мс. Включи один эффект при том же лимите и сравни с FPS. Короткие скачки лучше искать в покадровом замере.",
            "",
            "Загрузка самого занятого логического процессора. Поменяй только распределение CPU и сравни с общей загрузкой. Пики вместе с рывками указывают на возможное узкое место.",
            "Частота обновления текущего дисплея. Проверь после смены режима экрана при одном лимите. Сопоставь с FPS вывода Vulkan, они могут различаться.",
            "Показывает ограничение скорости CPU из-за нагрева. Проверь после длинного прогона, затем снизь только лимит FPS. Сравни температуру и частоту.",
            "Показывает ограничение скорости GPU из-за нагрева. После прогрева выключи один эффект и повтори тест. Сверь с частотой и температурой GPU.",
            "Самое горячее ядро CPU. Сравни два режима распределения при равном приоритете. Проверь вместе с температурой CPU Package и пиком нагрузки.",
        };
        static_assert(std::size(metricHelp)==Count);
        int entry=0;
        for (int i=0;i<Count;++i) {
            if (i==ReservedMetric) continue;
            auto *flag=new QCheckBox(QString::fromUtf8(settingsLabels[i]),fields);
            flag->setObjectName(QStringLiteral("PerformanceMetric%1").arg(i));
            if (i==Fps) bindSettingsFps(flag);
            else flag->setChecked(options.has(Metric(i)));
            if (i==CpuTemp || i==CpuWatts || i==CpuClock || i==CpuHotCore || i==CpuThrottle)
                flag->setToolTip(lastCpuStatus.isEmpty()?sensorReason():lastCpuStatus);
            else if (i==GpuTemp || i==GpuClock || i==GpuWatts || i==GpuThrottle)
                flag->setToolTip(QStringLiteral("NVML или однозначно сопоставленный GPU LibreHardwareMonitor. Недоступный датчик: н/д."));
            else if (i==Fps)
                flag->setToolTip(QStringLiteral("Показывает FPS рендера Apology. Эта галочка действует сразу и отдельно от остальных метрик."));
            else if (i==FrameTime)
                flag->setToolTip(QStringLiteral("Нужен счётчик кадров поддерживаемой версии игрового рендерера."));
            flags[i]=flag;
            form->addLayout(settings_help::beside(flag,flag->text(),metricHelp[i]),5+entry/2,2*(entry%2),1,2);
            ++entry;
        }
        auto *availability=new QLabel(lastCpuStatus.isEmpty()?sensorReason():lastCpuStatus,fields);
        availability->setWordWrap(true);
        form->addWidget(availability,5+(entry+1)/2,0,1,4);
        form->setColumnStretch(1,1);
        form->setColumnStretch(3,1);
        scroll->setWidget(fields);
        scroll->viewport()->setAutoFillBackground(false);
        overlayLayout->addWidget(scroll,1);

        auto *footer=new QHBoxLayout;
        auto *save=new QPushButton(QStringLiteral("Сохранить"),pane);
        save->setObjectName("PerformanceSave");
        save->setAutoDefault(false);
        auto *status=new QLabel(pane);
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        footer->addLayout(settings_help::beside(save,"Сохранить оверлей",
            "Применяет выбранные метрики, внешний вид и клавишу. Сохрани одну правку и проверь после закрытия F6. Галочка FPS рендера действует сразу."));
        footer->addWidget(status,1);
        overlayLayout->addLayout(footer);
        connect(stock,&QPushButton::clicked,pane,[hideStock,status] {status->setText(hideStock());});
        connect(save,&QPushButton::clicked,pane,[=] {
            Options next;
            next.enabled=enabled->isChecked();
            next.rgb=rgb->isChecked();
            next.shortcut=bindSequence(bind->value());
            if (!bind->value().isEmpty() && next.shortcut.isEmpty()) {
                status->setText(QStringLiteral("Клавиша не распознана."));
                return;
            }
            const auto problem=validate(next.shortcut);
            if (!problem.isEmpty()) {status->setText(problem); return;}
            next.corner=corner->currentIndex();
            next.interval=interval->value();
            next.size=size->value();
            next.opacity=alpha->value();
            next.color=*selectedColor;
            next.mask=0;
            for (int i=0;i<Count;++i) if (flags[i] && flags[i]->isChecked()) next.mask|=(1u<<i);
            if (!next.save()) {
                status->setText(QStringLiteral("Не удалось сохранить настройки."));
                return;
            }
            hideHud();
            if (monitor && !workerBenchmark) {++generation;monitor->stop();}
            options=next;
            bindChanged();
            setContext(window,active);
            status->setText(QStringLiteral("Настройки сохранены."));
        });
        auto *bench=new QWidget(tabs);
        auto *benchLayout=new QVBoxLayout(bench);
        auto *description=new QLabel(QStringLiteral("Замер продолжается после закрытия F6. Для покадровой статистики установите PresentMon 2.x CLI. Без него доступны только интервальные метрики."),bench);
        description->setWordWrap(true);
        benchLayout->addWidget(description);
        auto *controls=new QHBoxLayout;
        auto *length=new QComboBox(bench);
        for (int value:{30,60,120,0}) length->addItem(value?QString::number(value)+QStringLiteral(" сек"):QStringLiteral("Вручную (до 60 мин)"),value);
        length->setCurrentIndex(length->findData(duration));
        controls->addLayout(settings_help::beside(length,"Длительность",
            "Задаёт время замера. Начни с 60 секунд и пройди одинаковый маршрут. Для ручного режима используй один и тот же ориентир финиша и бинд."));
        auto *benchBind=new PhraseBindButton(benchmarkBind.toString(QKeySequence::PortableText),true,capture,bench,false);
        benchBind->setObjectName("BenchmarkBind");
        controls->addLayout(settings_help::beside(benchBind,"Бинд замера",
            "Запускает и останавливает замер с закрытым F6. Сохрани отдельную клавишу и проверь на коротком тесте. Не совмещай с записью."));
        auto *saveBind=new QPushButton(QStringLiteral("Сохранить бинд / время"),bench);
        saveBind->setAutoDefault(false);
        controls->addLayout(settings_help::beside(saveBind,"Сохранить бинд и время",
            "Запоминает клавишу и длительность для следующих прогонов. Открой F6 заново и проверь одно изменение перед сравнением A и B."));
        benchLayout->addLayout(controls);
        benchmarkButton=new QPushButton(benchmarking?QStringLiteral("Остановить"):QStringLiteral("Начать замер"),bench);
        benchmarkButton->setObjectName("BenchmarkToggle");
        benchmarkButton->setAutoDefault(false);
        benchmarkButton->setEnabled(!ending);
        benchLayout->addLayout(settings_help::beside(benchmarkButton,"Замер FPS",
            "Начинает или завершает измерение. После старта закрой F6 и повтори маршрут с одним изменением. Сравни данные в истории. Без PresentMon отдельные рывки могут затеряться."));
        benchmarkStatus=new QLabel(lastMessage,bench);
        benchmarkStatus->setWordWrap(true);
        benchmarkStatus->setTextFormat(Qt::PlainText);
        benchLayout->addWidget(benchmarkStatus);
        benchLayout->addStretch();
        connect(saveBind,&QPushButton::clicked,bench,[=] {
            const auto key=bindSequence(benchBind->value());
            const auto problem=(!benchBind->value().isEmpty() && !ApologyHotkey::keyboard(key,true).key)?QStringLiteral("Клавиша не распознана."):
                (validateBenchmark?validateBenchmark(key):QString());
            if (!problem.isEmpty()) {benchmarkStatus->setText(problem);return;}
            QSettings settings(profileFile(),QSettings::IniFormat);
            settings.setValue("performance/benchmarkBind",key.toString(QKeySequence::PortableText));
            settings.setValue("performance/benchmarkDuration",length->currentData().toInt());
            settings.sync();
            if (settings.status()!=QSettings::NoError) {benchmarkStatus->setText(QStringLiteral("Ошибка сохранения"));return;}
            benchmarkBind=key;duration=length->currentData().toInt();
            bindChanged();
            benchmarkStatus->setText(QStringLiteral("Настройки сохранены"));
        });
        connect(benchmarkButton,&QPushButton::clicked,bench,[this,length] {toggleBenchmark(length->currentData().toInt());});
        tabs->addTab(bench,QStringLiteral("Замер FPS"));
        historyPane=new benchmark::HistoryPane(tabs);
        tabs->addTab(historyPane,QStringLiteral("История"));
        if (frameGenerationLicensed)
            tabs->addTab(createFrameGenerationPane(tabs),QStringLiteral("Генерация кадров"));
        // Hidden pages must not force scrolling of the selected section.
        const auto fitPage=[tabs](int selected) {
            for (int i=0;i<tabs->count();++i) {
                auto *page=tabs->widget(i);
                const auto policy=i==selected ? QSizePolicy::Preferred : QSizePolicy::Ignored;
                page->setSizePolicy(policy,policy);
            }
            tabs->updateGeometry();
        };
        connect(tabs,&QTabWidget::currentChanged,tabs,fitPage);
        fitPage(tabs->currentIndex());
        return pane;
    }

    QWidget *createFrameGenerationPane(QWidget *parent) {
        return new apology_fg::Pane(parent,[this] {return frameGenerationLicensed?findCanvas(window).pid:0;},fgMetrics,
            [this](DWORD mask) {
                if (!frameGenerationLicensed) return false;
                QSettings settings(profileFile(),QSettings::IniFormat);
                settings.setValue("performance/fgHud", uint(mask));
                settings.sync();
                if (settings.status()!=QSettings::NoError) return false;
                fgMetrics=mask;
                setContext(window,active);
                return true;
            });
    }

private:
    bool licensed=false,frameGenerationLicensed=false;
    struct Canvas {
        HWND window=nullptr;
        DWORD pid=0;
        bool ambiguous=false;
    };
    static Canvas findCanvas(QWidget *owner) {
        if (!owner) return {};
        const auto parent=reinterpret_cast<HWND>(owner->effectiveWinId());
        if (!parent) return {};
        Canvas match;
        const auto callback=[](HWND child,LPARAM data)->BOOL {
            auto &out=*reinterpret_cast<Canvas *>(data);
            wchar_t name[32]{};
            GetClassNameW(child,name,32);
            if (_wcsicmp(name,L"EtherealCanvas") || !IsWindowVisible(child)) return TRUE;
            DWORD pid=0;
            GetWindowThreadProcessId(child,&pid);
            if (!pid || pid==GetCurrentProcessId()) return TRUE;
            if (out.window) {
                out.ambiguous=true;
                return FALSE;
            }
            out.window=child;
            out.pid=pid;
            return TRUE;
        };
        EnumChildWindows(parent,callback,reinterpret_cast<LPARAM>(&match));
        if (match.ambiguous) {match.window=nullptr;match.pid=0;}
        return match;
    }

    QJsonObject snapshot() const {
        QJsonObject data;
        if (!window) return data;
        data["windowWidth"]=window->width();data["windowHeight"]=window->height();
        if (window->screen()) {
            data["refreshHz"]=window->screen()->refreshRate();
            data["screenWidth"]=window->screen()->size().width();
            data["screenHeight"]=window->screen()->size().height();
        }
        data["fullscreen"]=window->isFullScreen();
        for (const auto *name:{"OriginalResolutionWidth","OriginalResolutionHeight"})
            if (auto *field=window->findChild<QLineEdit *>(name)) data[name]=field->text();
        if (auto *stock=window->findChild<QCheckBox *>("EngineShowFps")) data["stockFPS"]=stock->isChecked();
        // Native settings pages are lazy. Capture only already existing, relevant controls.
        QJsonObject native;
        const QRegularExpression relevant(QStringLiteral("^Engine.*(FPS|VSync|Renderer|Graphics|CPU|RAM|Memory|Core|ASTC|Resolution|DPI|Frame|Render)"),QRegularExpression::CaseInsensitiveOption);
        for (auto *widget:window->findChildren<QWidget *>()) {
            const auto name=widget->objectName();
            if (!relevant.match(name).hasMatch()) continue;
            if (auto *box=qobject_cast<QComboBox *>(widget)) native[name]=box->currentText();
            else if (auto *check=qobject_cast<QCheckBox *>(widget)) native[name]=check->isChecked();
            else if (auto *spin=qobject_cast<QSpinBox *>(widget)) native[name]=spin->value();
            else if (auto *slider=qobject_cast<QSlider *>(widget)) native[name]=slider->value();
        }
        if (!native.isEmpty()) data["nativeEngineControls (UI)"]=native;
        const QSettings profile(profileFile(),QSettings::IniFormat);
        for (const auto *key:{"density/selectedPreset","inputResponse/options","performance/options","appearance/theme","appearance/rgb"})
            if (profile.contains(key)) data[key]=QJsonValue::fromVariant(profile.value(key));
        const auto canvas=findCanvas(window);
        const DWORD pid=canvas.pid;
        if (pid) {
            RECT rect{};
            if (GetClientRect(canvas.window,&rect)) {
                data["canvasWidth"]=int(rect.right-rect.left);data["canvasHeight"]=int(rect.bottom-rect.top);
            }
            data["rendererPid"]=int(pid);
            if (HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid)) {
                DWORD priority=GetPriorityClass(process);
                if (priority) data["priorityClass"]=int(priority);
                DWORD_PTR mask=0,system=0;
                if (GetProcessAffinityMask(process,&mask,&system)) data["affinityMask"]=QString::number(qulonglong(mask),16);
                CloseHandle(process);
            }
        }
        return data;
    }
    void message(const QString &text) {
        lastMessage=text;
        if (benchmarkStatus) benchmarkStatus->setText(text);
        if (benchmarkButton) {
            benchmarkButton->setText(benchmarking?QStringLiteral("Остановить"):QStringLiteral("Начать замер"));
            benchmarkButton->setEnabled(!ending);
        }
        if (window && active) {
            pendingNotice.clear();
            QToolTip::showText(window->mapToGlobal(QPoint(24,24)),text,window,QRect(),2500);
        } else {
            pendingNotice=text;
        }
    }
    quint32 hudMask() const {
        return licensed ? ((options.enabled?(options.mask & ~(1u<<Fps)):0u) | (settingsFps?(1u<<Fps):0u)) : 0u;
    }

    bool wantsHud() const {return active && (hudMask() || (fgHud && fgMetrics));}

    void start() {
        if (monitor || !window) return;
        const bool bench=licensed && benchmarking && !ending;
        const quint32 metrics=hudMask();
        if (!bench && !wantsHud()) return;
        const auto runId=++generation;
        Options collect=options;
        collect.mask=metrics;
        if (bench) {
            collect.mask|=options.mask|benchmark::benchmarkMask;
            collect.interval=qMin(1000,options.interval);
        }
        if (!bench && !(fgHud && fgMetrics) && !(collect.mask & ~(1u<<RefreshRate))) {
            refresh({});
            return;
        }
        workerBenchmark=bench;
        monitorMask=collect.mask;
        monitor=new Monitor(collect,findCanvas(window).pid,this,[this,runId](Sample sample) {
            if (runId==generation && wantsHud()) refresh(sample);
        },bench?runDuration:-1,benchmarkConfig,[this](bool saved) {
            benchmarking=false;ending=false;
            if (historyPane && historyPane->isVisible()) historyPane->reload();
            message(saved?QStringLiteral("Бенчмарк завершён. Отчёт в истории."):
                QStringLiteral("Бенчмарк завершён, но не удалось сохранить отчёт."));
        });
        monitor->setHudActive(wantsHud());
        connect(monitor,&QThread::finished,this,[this,worker=monitor] {
            worker->wait();
            if (monitor==worker) {monitor=nullptr;workerBenchmark=false;}
            worker->deleteLater();
            start();
        });
        monitor->start(QThread::LowPriority);
    }

    void hideHud() {
        if (auto *old=hud.data()) {
            hud=nullptr;
            old->hide();
            delete old;
        }
    }

    void refresh(Sample sample) {
        if (!window) return;
        const quint32 metrics=hudMask();
        if ((metrics & (1u<<RefreshRate)) && window->screen() && window->screen()->refreshRate()>0) {
            sample.values[RefreshRate]=number(window->screen()->refreshRate(),1)+QStringLiteral(" Гц");
        }
        if (!sample.cpuSensorStatus.isEmpty()) lastCpuStatus=sample.cpuSensorStatus;
        HudRows lines;
        for (int i=0;i<Count;++i) {
            if (!(metrics & (1u<<i)) || i==ReservedMetric || (i==Fps && sample.stockHudEnabled)) continue;
            auto value=sample.values[i].isEmpty()?QStringLiteral("н/д"):sample.values[i];
            if (i==Fps && value.endsWith(" FPS")) value.chop(4);
            const QString label=i==Fps && settingsFps ? QStringLiteral("Apology FPS рендера") : QString::fromUtf8(labels[i]);
            lines.append({label,value});
        }
        if (fgHud) {
            using namespace apology_fg;
            const auto &fg=sample.frameGeneration;
            const auto formatRate=[](double rate) {return rate>=0?number(rate):QStringLiteral("…");};
            const auto milliseconds=[](DWORD us) {return us?number(us/1000.,2)+QStringLiteral(" мс"):QStringLiteral("н/д");};
            if (fgMetrics & hud_total) lines.append({QStringLiteral("FPS вывода (Vulkan)"),formatRate(fg.total())});
            if (fgMetrics & hud_original) lines.append({QStringLiteral("FG исходные FPS"),formatRate(fg.original)});
            if (fgMetrics & hud_generated) lines.append({QStringLiteral("FG сгенерированные FPS"),formatRate(fg.generated)});
            if (fgMetrics & hud_gpu) lines.append({QStringLiteral("FG время GPU"),milliseconds(fg.timing.gpu_us)});
            if (fgMetrics & hud_intervals) {
                lines.append({QStringLiteral("Present исходников"),milliseconds(fg.timing.original_interval_us)});
                lines.append({QStringLiteral("Present всех кадров"),milliseconds(fg.timing.present_interval_us)});
            }
            if (fgMetrics & hud_skips) {
                lines.append({QStringLiteral("Пропуски FG с запуска"),
                    QStringLiteral("буфер %1 / очередь %2 / срок %3 / ошибка %4 / режим %5")
                        .arg(fg.skipped.no_image).arg(fg.skipped.busy).arg(fg.skipped.deadline)
                        .arg(fg.skipped.rejected).arg(fg.skipped.policy)});
            }
        }
        constexpr quint32 gpuMetrics=(1u<<GpuLoad)|(1u<<GpuTemp)|(1u<<GpuClock)|(1u<<GpuWatts)|(1u<<Vram);
        if (!sample.gpuName.isEmpty() && (metrics & gpuMetrics))
            lines.append({QStringLiteral("Адаптер"),sample.gpuName});
        if (lines.isEmpty()) {
            if (hud) hud->hide();
            return;
        }
        if (!hud) hud=new Hud(window,options);
        hud->apply(lines);
        position();
        if (!hud->isVisible()) hud->show();
    }

    Options options;
    DWORD fgMetrics;
    QPointer<QWidget> window;
    QPointer<Hud> hud;
    QList<QPointer<QCheckBox>> fpsControls;
    QString lastCpuStatus;
    Monitor *monitor=nullptr;
    quint32 monitorMask=0;
    quint64 generation=0;
    bool active=false,benchmarking=false,ending=false,workerBenchmark=false,settingsFps=false,fgHud=false;
    int duration=60,runDuration=60;
    QKeySequence benchmarkBind;
    QJsonObject benchmarkConfig;
    QString lastMessage,pendingNotice;
    QPointer<QPushButton> benchmarkButton;
    QPointer<QLabel> benchmarkStatus;
    QPointer<benchmark::HistoryPane> historyPane;
};

} // namespace performance
