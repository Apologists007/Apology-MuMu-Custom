#pragma once

#include "defaults_path.h"
#include "settings_help.h"

#include <QAbstractNativeEventFilter>
#include <QButtonGroup>
#include <QResizeEvent>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QMetaMethod>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleOptionButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <functional>
#include "quickphrases.h"
#include "performance.h"
#include "input_response.h"
#include "capture.h"
#include "sounds.h"

namespace apology_training {

inline QMetaMethod launchMethod(QWidget *home) {
    if (!home || home->objectName() != "XantaresHome" || !home->inherits("bs::ui::HomeView"))
        return {};
    const auto *meta = home->metaObject();
    const int index = meta->indexOfSignal("launchRequested(QString)");
    return index >= 0 ? meta->method(index) : QMetaMethod{};
}

inline bool requestLaunch(QWidget *home, const QMetaMethod &method) {
    return method.invoke(home, Qt::DirectConnection, Q_ARG(QString, QStringLiteral("com.apology.training")));
}

} // namespace apology_training

class RenderFpsCheckBox final : public QCheckBox {
public:
    explicit RenderFpsCheckBox(QWidget *parent)
        : QCheckBox(QStringLiteral("FPS рендера"),parent) {
        setObjectName("ApologyShowFps");
        // Some engine pages inherit a stylesheet with a hidden generic indicator.
        // Give this control its own visible indicator and draw the tick in Qt.
        setStyleSheet(QStringLiteral(R"(
            QCheckBox#ApologyShowFps {spacing:8px;}
            QCheckBox#ApologyShowFps::indicator {
                width:14px; height:14px; border:1px solid #827989;
                border-radius:3px; background:#2b2630; image:none;
            }
            QCheckBox#ApologyShowFps::indicator:checked {background:#65586f; border-color:#bfb2c8;}
            QCheckBox#ApologyShowFps::indicator:hover {border-color:#e1d4e6;}
            QCheckBox#ApologyShowFps::indicator:disabled {border-color:#514857;}
        )"));
    }

protected:
    void paintEvent(QPaintEvent *event) override {
        QCheckBox::paintEvent(event);
        if (!isChecked()) return;

        QStyleOptionButton option;
        initStyleOption(&option);
        const QRect indicator=style()->subElementRect(QStyle::SE_CheckBoxIndicator,&option,this);
        if (indicator.isEmpty()) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(QRectF(indicator).center());
        painter.setPen(QPen(isEnabled()?QColor("#f8eefc"):QColor("#b4a7ba"),
                            1.6,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{{-3.6,0},{-1.0,2.6},{3.8,-2.7}});
    }
};

class QuickSettingsPanel final : public QWidget {
public:
    using ApplySensitivity = std::function<SensitivityResult(const SensitivityValues &)>;
    static QSize fittedSize(QSize available) { return available.boundedTo(QSize(920,560)); }
    QuickSettingsPanel(QWidget *parent, ApplySensitivity apply, std::function<void()> close,
                       std::function<void()> editBind, std::function<void()> openCrosshair,
                       const QString &shortcut, std::function<QWidget *(QWidget *)> phrasePane={},
                       std::function<QWidget *(QWidget *)> performancePane={},
                       input_response::Controller *response=nullptr,
                       std::function<QWidget *(QWidget *)> capturePane={},
                       std::function<QWidget *(QWidget *)> soundsPane={},
                       std::function<void()> launchTraining={})
        : QWidget(parent,Qt::Tool|Qt::FramelessWindowHint), applySensitivity(std::move(apply)) {
        setObjectName("ApologyQuickSettings");
        setWindowTitle(QStringLiteral("Быстрые настройки · Apology"));
        setAttribute(Qt::WA_OpaquePaintEvent);
        setWindowModality(Qt::WindowModal);
        setFocusPolicy(Qt::StrongFocus);
        QSettings settings(profileFile(), QSettings::IniFormat);
        colors = apologyPalette(qBound(0,settings.value("appearance/theme",0).toInt(),4),
            settings.value("appearance/primary",QColor("#b9c2d3")).value<QColor>(),
            settings.value("appearance/secondary",QColor("#545467")).value<QColor>());
        rgb = settings.value("appearance/rgb",false).toBool();
        speed = qBound(1,settings.value("appearance/speed",32).toInt(),100);
        glow = qBound(0,settings.value("appearance/glow",28).toInt(),100);
        image.setPaths({QFileInfo(profileFile()).absolutePath()+"/backgrounds/quick-menu.jpg",
                        defaultAsset("backgrounds/quick-menu.jpg")});
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18,14,18,14);
        layout->setSpacing(10);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        auto *header = new QHBoxLayout;
        header->setSpacing(6);
        auto *icon = new QLabel(this);
        icon->setPixmap(apologyIconPixmap(28, devicePixelRatioF()));
        header->addWidget(icon);
        auto *title = new QLabel(QStringLiteral("Быстрые настройки"),this);
        title->setObjectName("QuickSettingsTitle");
        title->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        title->setWordWrap(true);
        header->addWidget(title,1);
        auto *bindLabel=new QLabel(QStringLiteral("Клавиша меню"),this);
        header->addWidget(bindLabel);
        bind = new QPushButton(shortcut,this);
        bind->setMinimumWidth(44);
        bind->setToolTip(QStringLiteral("Изменить бинд меню"));
        bind->setAutoDefault(false);
        bind->setObjectName("QuickChangeBind");
        header->addWidget(bind);
        auto *exit = new QPushButton(QStringLiteral("×"),this);
        exit->setObjectName("QuickClose");
        exit->setFixedWidth(36);
        exit->setAccessibleName(QStringLiteral("Закрыть быстрые настройки"));
        exit->setAutoDefault(false);
        header->addWidget(exit);
        layout->addLayout(header);
        layout->addWidget(gothic::separator(this));
        connect(exit,&QPushButton::clicked,this,std::move(close));
        connect(bind,&QPushButton::clicked,this,std::move(editBind));

        auto *body=new QHBoxLayout;
        layout->addLayout(body,1);
        navigation=new QWidget(this);
        auto *links=new QVBoxLayout(navigation);
        links->setContentsMargins(0,4,6,0);
        links->setSpacing(7);
        body->addWidget(navigation);
        tabs = new QTabWidget(this);
        tabs->setObjectName("QuickSettingsTabs");
        tabs->tabBar()->hide();
        body->addWidget(tabs,1);
        compact=new QComboBox(this);
        compact->setObjectName("QuickSection");
        compact->setAccessibleName(QStringLiteral("Раздел настроек"));
        header->insertWidget(1,compact,1);
        auto *compactHelp=settings_help::button(this,{},{});
        header->insertWidget(2,compactHelp);
        connect(compact,&QComboBox::currentTextChanged,compactHelp,[compactHelp](const QString &name) {
            settings_help::describe(compactHelp,name,settings_help::section(name));
        });
        compactIcon=compactHelp;
        compactHelp->hide();
        compact->hide();
        titleLabel=title;
        shortcutLabel=bindLabel;

        auto *senseScroll=new QScrollArea(tabs);
        senseScroll->setObjectName("QuickSensitivityScroll");
        senseScroll->setWidgetResizable(true);
        senseScroll->setFrameShape(QFrame::NoFrame);
        senseScroll->setStyleSheet(QStringLiteral(
            "QScrollArea#QuickSensitivityScroll, QWidget#QuickSensitivityViewport {background:transparent;}"));
        senseScroll->viewport()->setObjectName("QuickSensitivityViewport");
        auto *sense = new QWidget(senseScroll);
        sense->setObjectName("QuickSensitivity");
        auto *senseLayout = new QVBoxLayout(sense);
        senseLayout->setContentsMargins(12,14,12,8);
        senseLayout->setSpacing(9);
        const auto current=readNativeSensitivity();
        sensitivityReady=response && bool(applySensitivity);
        if (response) response->snapshotSensitivity();
        const auto original=response ? response->originalSensitivity() : SensitivityValues{};
        const auto fallback=original.valid() ? original : SensitivityValues{1,1,1};
        const SensitivityValues initial{
            SensitivityValues{current.sensitivity,1,1}.valid() ? current.sensitivity : fallback.sensitivity,
            SensitivityValues{1,current.x,1}.valid() ? current.x : fallback.x,
            SensitivityValues{1,1,current.y}.valid() ? current.y : fallback.y};
        baseline=settings.value("standoff2/standardAxes").toPointF();
        if (!SensitivityValues{1,baseline.x(),baseline.y()}.valid()) {
            baseline={initial.x,initial.y};
            if (sensitivityReady && current.valid()) settings.setValue("standoff2/standardAxes",baseline);
        }
        auto *heading=new QLabel(QStringLiteral("Чувствительность мыши"),sense);
        heading->setProperty("apologyHeading",true);
        senseLayout->addWidget(heading);
        auto *hint=new QLabel(QStringLiteral("Передвинь ползунок или введи число и нажми Enter."),sense);
        hint->setWordWrap(true);
        senseLayout->addWidget(hint);
        senseLayout->addSpacing(6);
        auto *grid = new QGridLayout;
        grid->setHorizontalSpacing(14);
        grid->setVerticalSpacing(14);
        const QStringList names{QStringLiteral("Общая"),QStringLiteral("Горизонталь X"),QStringLiteral("Вертикаль Y")};
        const double values[]{initial.sensitivity,initial.x,initial.y};
        const double saved[]{original.sensitivity,original.x,original.y};
        for (int i=0;i<3;++i) {
            grid->addWidget(new QLabel(names[i],sense),i,0);
            auto *slider = new SensitivitySlider(sense);
            auto *number = new SensitivityField(sense);
            number->setAccessibleName(names[i]);
            slider->setAccessibleName(names[i]);
            number->setObjectName(i==0?"QuickSensitivityValue":i==1?"QuickRatioX":"QuickRatioY");
            number->setDecimals(3);
            number->setSingleStep(.001);
            number->setKeyboardTracking(false);
            number->setAlignment(Qt::AlignCenter);
            number->setButtonSymbols(QAbstractSpinBox::NoButtons);
            number->setFixedWidth(94);
            number->setRange(i==0 ? .01 : .001, i==0 ? 10. : 4.);
            number->setValue(values[i]);
            const double minimum=i==0 ? .05 : .2;
            const double lower=original.valid() ? qMin(minimum,saved[i]) : minimum;
            const double upper=original.valid() ? qMax(2.0,saved[i]) : 2.0;
            slider->setRange(qRound(qMin(lower,values[i])*1000),qRound(qMax(upper,values[i])*1000));
            slider->setValue(qRound(number->value()*1000));
            slider->setSingleStep(1);
            slider->setEnabled(sensitivityReady);
            number->setEnabled(sensitivityReady);
            grid->addWidget(slider,i,1);
            grid->addWidget(number,i,2);
            inputs[i]=number;
            connect(slider,&QSlider::valueChanged,number,[number](int value) {
                number->setValue(value/1000.0);
            });
            connect(number,&QDoubleSpinBox::valueChanged,this,[this,slider](double value) {
                const QSignalBlocker guard(slider);
                const int ticks=qRound(value*1000);
                slider->setRange(qMin(slider->minimum(),ticks),qMax(slider->maximum(),ticks));
                slider->setValue(ticks);
                if (!pending.isActive()) pending.start(35);
            });
        }
        grid->setColumnStretch(1,1);
        senseLayout->addLayout(grid);
        feedback = new QLabel(sense);
        feedback->setObjectName("QuickSensitivityFeedback");
        feedback->setWordWrap(true);
        feedback->setProperty("feedback",true);
        senseLayout->addWidget(feedback);
        auto *profiles=new QLabel(QStringLiteral("Пресеты осей X и Y"),sense);
        profiles->setProperty("apologyHeading",true);
        senseLayout->addWidget(profiles);
        auto *presets = new QGridLayout;
        for (int i=0;i<4;++i) {
            auto *button = new QPushButton(QString::fromUtf8(sensitivityPresets[i].label),sense);
            button->setObjectName(QStringLiteral("QuickSensitivityPreset%1").arg(i));
            button->setMinimumHeight(34);
            button->setToolTip(QString::fromUtf8(sensitivityPresets[i].use));
            button->setAutoDefault(false);
            button->setEnabled(sensitivityReady);
            presets->addWidget(button,i/2,i%2);
            connect(button,&QPushButton::clicked,this,[this,i] {
                if (baseline.x()<=0 || baseline.y()<=0) return;
                const auto axes=sensitivityPresetAxes(baseline,i);
                inputs[1]->setValue(axes.x());
                inputs[2]->setValue(axes.y());
                flushSensitivity();
            });
        }
        senseLayout->addLayout(presets);
        auto *advanced=new QPushButton(QStringLiteral("Отклик, наборы A/B/C и DPI"),sense);
        advanced->setCheckable(true);
        advanced->setMinimumHeight(34);
        advanced->setObjectName("QuickAdvanced");
        senseLayout->addSpacing(8);
        senseLayout->addWidget(advanced);
        auto *details=new QWidget(sense);
        auto *detailLayout=new QVBoxLayout(details);
        detailLayout->setContentsMargins(0,0,0,0);
        if (response) {
            detailLayout->addWidget(new input_response::Pane(details,*response,[this,original] {
                return restoreOriginalSensitivity(original);
            },[this] {
                for (auto *field:inputs) field->interpretText();
                return SensitivityValues{inputs[0]->value(),inputs[1]->value(),inputs[2]->value()};
            },[this](const SensitivityValues &saved) {return restoreOriginalSensitivity(saved);}));
        }
        detailLayout->addWidget(new AndroidDensityRow(details));
        details->hide();
        senseLayout->addWidget(details);
        connect(advanced,&QPushButton::toggled,details,[details,advanced,senseScroll](bool expanded) {
            details->setVisible(expanded);
            advanced->setText(expanded ? QStringLiteral("Скрыть отклик, наборы и DPI") : QStringLiteral("Отклик, наборы A/B/C и DPI"));
            if (expanded) QTimer::singleShot(0,details,[senseScroll,details] {senseScroll->ensureWidgetVisible(details);});
        });
        senseLayout->addStretch();
        feedback->setText(!sensitivityReady ? QStringLiteral("Открой Standoff 2, чтобы настроить мышь.") :
            current.valid() ? QStringLiteral("Изменения сохраняются автоматически.") :
                              QStringLiteral("Исходные значения не найдены. Измени число для сохранения."));
        lastApplied=initial;
        pending.setSingleShot(true);
        connect(&pending,&QTimer::timeout,this,[this] { flushSensitivity(); });
        senseScroll->setWidget(sense);
        tabs->addTab(senseScroll,QStringLiteral("Чувствительность"));

        crosshair = new QWidget(tabs);
        crosshair->setObjectName("QuickCrosshair");
        auto *crossLayout = new QVBoxLayout(crosshair);
        crossLayout->setContentsMargins(0,0,0,0);
        crossLayout->setSpacing(0);
        notice=new QLabel(QStringLiteral("Загрузка прицелов…"),crosshair);
        notice->setWordWrap(true);
        notice->setAlignment(Qt::AlignCenter);
        crossLayout->addWidget(notice,1);
        tabs->addTab(crosshair,QStringLiteral("Прицел"));
        if (phrasePane) {
            auto *slot=new QWidget(tabs);
            auto *contents=new QVBoxLayout(slot);
            contents->setContentsMargins(0,0,0,0);
            const int index=tabs->addTab(slot,QStringLiteral("Спаммер"));
            connect(tabs,&QTabWidget::currentChanged,slot,
                [slot,contents,index,create=std::move(phrasePane)](int selected) {
                    if (selected==index && contents->isEmpty()) contents->addWidget(create(slot));
                });
        }
        if (performancePane) {
            auto *scroll = new QScrollArea(tabs);
            scroll->setObjectName("QuickPerformanceScroll");
            scroll->viewport()->setObjectName("QuickPerformanceViewport");
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidgetResizable(true);
            const int index = tabs->addTab(scroll, QStringLiteral("Графика и FPS"));
            connect(tabs,&QTabWidget::currentChanged,scroll,
                [scroll,index,create=std::move(performancePane)](int selected) {
                    if (selected == index && !scroll->widget()) scroll->setWidget(create(scroll));
                });
        }
        if (capturePane) {
            auto *scroll = new QScrollArea(tabs);
            scroll->setObjectName("QuickCaptureScroll");
            scroll->viewport()->setObjectName("QuickCaptureViewport");
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidgetResizable(true);
            const int index = tabs->addTab(scroll, QStringLiteral("Запись"));
            connect(tabs,&QTabWidget::currentChanged,scroll,
                [scroll,index,create=std::move(capturePane)](int selected) {
                    if (selected == index && !scroll->widget()) scroll->setWidget(create(scroll));
                });
        }
        if (soundsPane) {
            auto *slot=new QWidget(tabs);
            auto *body=new QVBoxLayout(slot);
            body->setContentsMargins(0,0,0,0);
            const int index=tabs->addTab(slot,QStringLiteral("Звуки"));
            connect(tabs,&QTabWidget::currentChanged,slot,
                [slot,body,index,create=std::move(soundsPane)](int selected) {
                    if (selected==index && body->count()==0) body->addWidget(create(slot));
                });
        }
        if (launchTraining) {
            auto *training = new QWidget(tabs);
            auto *layout = new QVBoxLayout(training);
            auto *launch = new QPushButton(QStringLiteral("Открыть Apology Training"), training);
            launch->setObjectName("QuickLaunchTraining");
            launch->setAutoDefault(false);
            launch->setProperty("accent", true);
            connect(launch, &QPushButton::clicked, training, std::move(launchTraining));
            layout->addWidget(launch, 0, Qt::AlignLeft);
            layout->addStretch();
            tabs->addTab(training, QStringLiteral("Тренировки"));
        }
        connect(tabs,&QTabWidget::currentChanged,this,[open=std::move(openCrosshair)](int index) {
            if (index==1) open();
        });
        auto *group=new QButtonGroup(this);
        for (int i=0;i<tabs->count();++i) {
            const auto name=tabs->tabText(i);
            compact->addItem(name);
            auto *button=new QPushButton(name,navigation);
            button->setObjectName(name==QStringLiteral("Спаммер") ? QStringLiteral("QuickShowPhrases")
                                                                    : QStringLiteral("QuickSection%1").arg(i));
            button->setCheckable(true);
            button->setMinimumSize(164,38);
            button->setCursor(Qt::PointingHandCursor);
            group->addButton(button,i);
            links->addLayout(settings_help::beside(button,name,settings_help::section(name)));
        }
        links->addStretch();
        group->button(0)->setChecked(true);
        connect(group,&QButtonGroup::idClicked,tabs,&QTabWidget::setCurrentIndex);
        connect(compact,&QComboBox::activated,tabs,&QTabWidget::setCurrentIndex);
        connect(tabs,&QTabWidget::currentChanged,this,[this,group](int index) {
            compact->setCurrentIndex(index);
            group->button(index)->setChecked(true);
        });
        animation.setInterval(42);
        connect(&animation,&QTimer::timeout,this,[this] {
            if (!isVisible()) {animation.stop(); return;}
            phase=std::fmod(phase+.002+speed*.00021,1.);
            update();
        });
    }

    void setBindText(const QString &text) { bind->setText(text); }
    QWidget *crosshairContainer() const { return crosshair; }
    void crosshairNotice(const QString &text) { notice->setText(text); notice->show(); }
    void attachCrosshair(QWidget *page) {
        notice->hide();
        crosshair->layout()->addWidget(page);
        page->show();
    }
    void showCrosshair() { tabs->setCurrentIndex(1); }

    void flushSensitivity(bool commitText=false) {
        if (!sensitivityReady) return;
        if (commitText) for (auto *field:inputs) field->interpretText();
        pending.stop();
        const SensitivityValues values{inputs[0]->value(),inputs[1]->value(),inputs[2]->value()};
        if (!values.matches(lastApplied)) submit(values);
    }

    bool submit(const SensitivityValues &values) {
        const auto result=applySensitivity(values);
        if (result==SensitivityResult::Failed) {
            feedback->setText(QStringLiteral("Не удалось сохранить. Проверь вкладку Standoff 2 и повтори."));
            return false;
        }
        lastApplied=values;
        feedback->setText(result==SensitivityResult::Applied ? QStringLiteral("Применено и сохранено.") :
            QStringLiteral("Сохранено. Чтобы применить сейчас, закрой меню и открой редактор управления."));
        return true;
    }

    bool restoreOriginalSensitivity(const SensitivityValues &original) {
        if (!original.valid() || !submit(original)) return false;
        const double saved[]{original.sensitivity,original.x,original.y};
        for (int i=0;i<3;++i) inputs[i]->setValue(saved[i]);
        pending.stop();
        return true;
    }

protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        const bool compactMode=width()<800 || height()<450;
        navigation->setVisible(!compactMode);
        compact->setVisible(compactMode);
        compactIcon->setVisible(compactMode);
        titleLabel->setVisible(!compactMode);
        shortcutLabel->setVisible(!compactMode);
    }
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        if (rgb) animation.start();
    }
    void hideEvent(QHideEvent *event) override {
        animation.stop();
        pending.stop();
        QWidget::hideEvent(event);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        const QRectF area(rect());
        painter.fillRect(area, gothic::surface(colors));
        if (frame.prepare(image,1,area.size(),devicePixelRatioF(),100)) {
            image.release();
            painter.setOpacity(.52);
            painter.drawPixmap(area.topLeft(),frame.pixmap);
            painter.setOpacity(1.);
        }
        const QColor accent=rgb?QColor::fromHslF(float(phase),.43f,.71f):colors.accent;
        if (rgb && frame.monochrome) {
            painter.setCompositionMode(QPainter::CompositionMode_SoftLight);
            QColor tint=accent;
            tint.setAlpha(qRound(glow*1.3));
            painter.fillRect(area,tint);
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        }
        QLinearGradient shade(area.topLeft(), area.topRight());
        shade.setColorAt(0, QColor(12,10,17,230));
        shade.setColorAt(.58, QColor(12,10,17,199));
        shade.setColorAt(1, QColor(12,10,17,148));
        painter.fillRect(area, shade);
        auto frameColors = colors;
        frameColors.accent = accent;
        gothic::frame(painter, area.adjusted(1.5,1.5,-1.5,-1.5), frameColors, 21);
    }

private:
    QToolButton *compactIcon=nullptr;
    ApplySensitivity applySensitivity;
    ApologyPalette colors;
    WallpaperSource image;
    WallpaperFrame frame;
    bool rgb=false;
    bool sensitivityReady=false;
    int speed=32,glow=28;
    double phase=0;
    QTimer pending,animation;
    QPointF baseline;
    SensitivityValues lastApplied;
    QDoubleSpinBox *inputs[3]{};
    QWidget *navigation;
    QComboBox *compact;
    QLabel *titleLabel,*shortcutLabel;
    QTabWidget *tabs;
    QWidget *crosshair;
    QLabel *notice,*feedback;
    QPushButton *bind;
};

class QuickMenuController final : public QObject, public QAbstractNativeEventFilter {
public:
    reticle::Layer reticleLayer{profileFile()};
    QuickMenuController() : sounds(profileFile()) {
        QSettings settings(profileFile(),QSettings::IniFormat);
        shortcut=QKeySequence::fromString(settings.value("quickMenu/bind","F6").toString(),
                                          QKeySequence::PortableText);
        if (!virtualKey(shortcut)) shortcut=QKeySequence(Qt::Key_F6);
        capture.normalizeBind(virtualKey(capture.bind()));
        phrases.resolveDefaultRepeat(capture.bind());
        qApp->installNativeEventFilter(this);
        foregroundController=this;
        foregroundEvents=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,
                                        foregroundChanged,0,0,WINEVENT_OUTOFCONTEXT);
        connect(qApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state) {
            Q_UNUSED(state);
            updateRegistration();
        });
        connect(qApp,&QCoreApplication::aboutToQuit,this,[this] {
            sounds.shutdown();
            capture.shutdown();
            performance.setContext(nullptr,false);
            response.gameContext(false);
        });
        crosshairUpdate.setSingleShot(true);
        connect(&crosshairUpdate,&QTimer::timeout,this,[this] {
            if (panel && crossPage) {
                if (auto *button=crossPage->findChild<QAbstractButton *>("CrosshairApplyButton");
                    button && button->isVisible() && button->isEnabled()) button->click();
            }
        });
    }
    ~QuickMenuController() override {
        sounds.shutdown();
        unregisterBind();
        unregisterPerformanceBind();
        unregisterBenchmarkBind();
        unregisterCaptureBind();
        if (foregroundEvents) UnhookWinEvent(foregroundEvents);
        if (foregroundController==this) foregroundController=nullptr;
        if (qApp) qApp->removeNativeEventFilter(this);
    }

    void setLicensed(bool core,bool performanceAllowed,bool captureAllowed,bool soundsAllowed,bool frameAllowed) {
        coreLicensed=core;
        performanceLicensed=core && performanceAllowed;
        captureLicensed=core && captureAllowed;
        soundsLicensed=core && soundsAllowed;
        frameGenerationLicensed=core && frameAllowed;
        close();
        sounds.setLicensed(soundsLicensed);
        capture.setLicensed(captureLicensed);
        performance.setLicensed(performanceLicensed,frameGenerationLicensed);
        if (!performanceLicensed) restoreFpsCheckbox();
        if (!coreLicensed) response.gameContext(false);
        else response.gameContext(standoffSelected());
        updateRegistration();
    }

    bool handle(QWidget *widget,QEvent *event) {
        if (!coreLicensed) return false;
        const auto type=event->type();
        const auto id=widget->objectName();
        if (type==QEvent::Show && widget->inherits("bs::ui::KeymapEditor") && standoffSelected()) {
            editor=widget;
            if (deferred.valid() && readNativeSensitivity().matches(deferred) &&
                sendNativeSensitivity(editor,deferred)) deferred={};
        }
        if (id=="XantaresTabs" && widget!=tabs) {
            if (auto *bar=qobject_cast<QTabBar *>(widget)) {
                if (tabs) QObject::disconnect(tabs,nullptr,this,nullptr);
                tabs=bar;
                main=bar->window();
                connect(bar,&QTabBar::currentChanged,this,[this] {
                    sounds.setGameWindow(nullptr);
                    capture.stop();
                    performance.stopBenchmark();
                    if (panel) close();
                    response.gameContext(standoffSelected());
                    updateRegistration();
                });
                QTimer::singleShot(0,this,[this] {
                    response.gameContext(standoffSelected());
                    updateRegistration();
                });
            }
        }
        if (id=="AppLaunchBackdrop" && (type==QEvent::Show || type==QEvent::Hide)) {
            soundLaunchBackdrop=type==QEvent::Show;
            if (soundLaunchBackdrop) sounds.setGameWindow(nullptr);
            QTimer::singleShot(0,this,[this] {response.gameContext(standoffSelected()); updateSoundContext();});
        }
        if (id=="XantaresSettingsOverlay" && (type==QEvent::Show || type==QEvent::Hide)) {
            settingsOpen=type==QEvent::Show;
            if (settingsOpen) {sounds.setGameWindow(nullptr); capture.stop();}
            QTimer::singleShot(0,this,[this] {updateRegistration();});
        }
        if (type==QEvent::Show && id=="BindsSettingsPage")
            QTimer::singleShot(0,widget,[this,widget] {addBindRow(widget);});
        if (type==QEvent::Show && id=="EngineShowFps")
            if (auto *check=qobject_cast<QCheckBox *>(widget))
                QTimer::singleShot(0,check,[this,check] {replaceFpsCheckbox(check);});
        if (widget==main) {
            if (type==QEvent::Move || type==QEvent::Resize) {
                if (panel) position();
                performance.position();
                capture.context(main,gameSelected() && !panel && foregroundClient());
                reticleLayer.position();
            }
            if (type==QEvent::WindowDeactivate || (type==QEvent::WindowStateChange && main->isMinimized()))
                sounds.setGameWindow(nullptr);
            if (type==QEvent::Show || type==QEvent::WindowActivate || type==QEvent::WindowStateChange)
                QTimer::singleShot(0,this,[this,type] {
                    if (type==QEvent::Show) response.gameContext(standoffSelected());
                    updateRegistration();
                });
            if (type==QEvent::Hide || type==QEvent::Close) {
                sounds.setGameWindow(nullptr);
                close();
                phrases.setGameWindow(nullptr);
                performance.setContext(type==QEvent::Hide && main->isMinimized()?main.data():nullptr,false);
                reticleLayer.setContext(nullptr,false);
                response.gameContext(false);
                capture.stop();
                unregisterCaptureBind();
                unregisterPerformanceBind();
                unregisterBenchmarkBind();
            }
        }
        if (panel && widget==panel && type==QEvent::Close && !closing) {
            close();
            return true;
        }
        if (type==QEvent::KeyPress && !phraseCapturing) {
            auto *key=static_cast<QKeyEvent *>(event);
            if (panel && !binding && key->key()==Qt::Key_Escape &&
                (!QApplication::activeModalWidget() || QApplication::activeModalWidget()==panel)) {
                close();
                return true;
            }
            if (!registered && !binding && gameSelected() && !key->isAutoRepeat() &&
                QKeySequence(QKeyCombination(key->modifiers(),Qt::Key(key->key())))==shortcut) {
                QTimer::singleShot(0,this,[this] {toggle();});
                return true;
            }
        }
        if (panel && crossPage && (type==QEvent::MouseButtonRelease || type==QEvent::KeyRelease ||
                                   type==QEvent::Wheel || type==QEvent::MouseMove)) {
            if (type==QEvent::MouseMove &&
                !(static_cast<QMouseEvent *>(event)->buttons() & Qt::LeftButton)) return false;
            for (auto *w=widget;w && w!=crossPage;w=w->parentWidget()) {
                if (!crossPage->isAncestorOf(w) || !w->isVisible()) break;
                const auto name=w->objectName();
                if (name.startsWith("CrosshairSlider_") || name.startsWith("CrosshairToggle_") ||
                    name.startsWith("CrosshairValue_") || name=="CrosshairColorButton") {
                    if (!crosshairUpdate.isActive()) crosshairUpdate.start(45);
                    break;
                }
            }
        }
        if (panel && crossPage && type==QEvent::Hide && crossPage->isAncestorOf(widget) &&
            (widget->objectName()=="CrosshairColorDialog" || qobject_cast<QColorDialog *>(widget))) {
            crosshairUpdate.start(45);
        }
        return false;
    }

    bool nativeEventFilter(const QByteArray &,void *message,qintptr *result) override {
        if (!coreLicensed || !message) return false;
        const auto *msg=static_cast<MSG *>(message);
        if (msg->message!=WM_HOTKEY) return false;
        if (phrases.nativeHotkey(msg->wParam,msg->lParam)) {
            if (result) *result=0;
            return true;
        }
        if (msg->wParam==captureHotkeyId && captureRegistered) {
            const auto keys=ApologyHotkey::keyboard(capture.bind());
            if (keys.key==HIWORD(msg->lParam) &&
                keys.mods==UINT(LOWORD(msg->lParam)&(MOD_ALT|MOD_CONTROL|MOD_SHIFT|MOD_WIN)) &&
                gameSelected() && !panel && !settingsOpen && foregroundClient())
                QTimer::singleShot(0,this,[this] {toggleCapture();});
            if (result) *result=0;
            return true;
        }
        if (msg->wParam==performanceHotkeyId && performanceRegistered) {
            const auto keys=ApologyHotkey::keyboard(performance.shortcut(),true);
            if (keys.key==HIWORD(msg->lParam) &&
                keys.mods==UINT(LOWORD(msg->lParam)&(MOD_ALT|MOD_CONTROL|MOD_SHIFT|MOD_WIN)) &&
                gameSelected() && !panel && foregroundClient())
                QTimer::singleShot(0,this,[this] {performance.toggle();});
            if (result) *result=0;
            return true;
        }
        if (msg->wParam==benchmarkHotkeyId && benchmarkRegistered) {
            const auto keys=ApologyHotkey::keyboard(performance.benchmarkShortcut(),true);
            if (keys.key==HIWORD(msg->lParam) &&
                keys.mods==UINT(LOWORD(msg->lParam)&(MOD_ALT|MOD_CONTROL|MOD_SHIFT|MOD_WIN)) &&
                gameSelected() && main->isVisible() && !main->isMinimized() &&
                !panel && !settingsOpen && !binding && !phraseCapturing && !closing && foregroundClient())
                QTimer::singleShot(0,this,[this] {performance.toggleBenchmark();});
            if (result) *result=0;
            return true;
        }
        if (msg->wParam!=hotkeyId || !registered) return false;
        if (result) *result=0;
        if (!binding && !phraseCapturing && gameSelected() &&
            foregroundClient()) QTimer::singleShot(0,this,[this] {toggle();});
        return true;
    }

private:
    static constexpr int hotkeyId=0x6a61;
    static constexpr int performanceHotkeyId=0x6a62;
    static constexpr int captureHotkeyId=0x6a63;
    static constexpr int benchmarkHotkeyId=0x6a64;
    inline static QuickMenuController *foregroundController=nullptr;
    static void CALLBACK foregroundChanged(HWINEVENTHOOK,DWORD,HWND foreground,LONG,LONG,DWORD,DWORD) {
        if (auto *controller=foregroundController) {
            controller->sounds.foregroundChanged(foreground);
            QTimer::singleShot(0,controller,[controller] {
                if (controller->panel && !controller->binding && !controller->foregroundClient())
                    controller->close();
                controller->updateRegistration();
            });
        }
    }
    bool foregroundClient() const {
        if (!main) return false;
        const HWND foreground=GetForegroundWindow();
        if (!foreground) return false;
        const auto window=reinterpret_cast<HWND>(main->effectiveWinId());
        if (foreground==window || GetAncestor(foreground,GA_ROOTOWNER)==window) return true;
        DWORD pid=0;
        GetWindowThreadProcessId(foreground,&pid);
        return pid==GetCurrentProcessId();
    }
    static UINT virtualKey(const QKeySequence &key) { return ApologyHotkey::keyboard(key).key; }
    static UINT modifiers(const QKeySequence &key) { return ApologyHotkey::keyboard(key).mods|MOD_NOREPEAT; }
    bool gameSelected() const {
        return tabs && main && tabs->currentIndex()>=0 && !wallpaperHomeTab(tabs);
    }
    bool standoffSelected() const {
        return coreLicensed && gameSelected() && isStandoffTab(tabs->tabText(tabs->currentIndex()));
    }
    void unregisterBind() {
        if (registered) UnregisterHotKey(nullptr,hotkeyId);
        registered=false;
    }
    void unregisterPerformanceBind() {
        if (performanceRegistered) UnregisterHotKey(nullptr,performanceHotkeyId);
        performanceRegistered=false;
    }
    void unregisterBenchmarkBind() {
        if (benchmarkRegistered) UnregisterHotKey(nullptr,benchmarkHotkeyId);
        benchmarkRegistered=false;
    }
    void unregisterCaptureBind() {
        if (captureRegistered) UnregisterHotKey(nullptr,captureHotkeyId);
        captureRegistered=false;
    }
    void toggleCapture() {
        if (capture.active()) capture.stop();
        else if (!captureLicensed) return;
        else if (gameSelected() && main->isVisible() && !main->isMinimized() && !settingsOpen &&
                 foregroundClient() && capture.start(main)) close();
    }
    void editCaptureBind(QWidget *parent) {
        binding=true;
        updateRegistration();
        QDialog dialog(parent);
        dialog.setWindowTitle(QStringLiteral("Бинд записи"));
        auto *layout=new QVBoxLayout(&dialog);
        auto *input=new QKeySequenceEdit(capture.bind(),&dialog);
        input->setMaximumSequenceLength(1);
        layout->addWidget(input);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
        layout->addWidget(buttons);
        connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        if (dialog.exec()==QDialog::Accepted) {
            const auto candidate=input->keySequence();
            const auto keys=ApologyHotkey::keyboard(candidate);
            if (!keys.key || keys.mouse() || keys==ApologyHotkey::keyboard(shortcut) ||
                keys==ApologyHotkey::keyboard(performance.shortcut(),true) ||
                keys==ApologyHotkey::keyboard(performance.benchmarkShortcut(),true) || phrases.uses(candidate) ||
                !RegisterHotKey(nullptr,captureHotkeyId,keys.mods|MOD_NOREPEAT,keys.key)) {
                QMessageBox::warning(parent,QStringLiteral("Бинд записи"),
                    QStringLiteral("Выбери свободный клавиатурный бинд."));
            } else {
                UnregisterHotKey(nullptr,captureHotkeyId);
                capture.setBind(candidate);
            }
        }
        binding=false;
        updateRegistration();
    }
    QString validatePerformanceBind(const QKeySequence &candidate,bool benchmark=false) const {
        if (candidate.isEmpty()) return {};
        const auto keys=ApologyHotkey::keyboard(candidate,true);
        if (!keys.key || keys.mouse()) return QStringLiteral("Выбери клавиатурный бинд.");
        if (keys==ApologyHotkey::keyboard(shortcut) || keys==ApologyHotkey::keyboard(capture.bind()) ||
            keys==ApologyHotkey::keyboard(benchmark?performance.shortcut():performance.benchmarkShortcut(),true) ||
            phrases.uses(keys)) return QStringLiteral("Бинд занят быстрым меню, записью, Performance или Toolza.");
        const int id=benchmark?benchmarkHotkeyId:performanceHotkeyId;
        if (!RegisterHotKey(nullptr,id,keys.mods|MOD_NOREPEAT,keys.key))
            return QStringLiteral("Windows не зарегистрировала этот бинд.");
        UnregisterHotKey(nullptr,id);
        return {};
    }
    void updateSoundContext() {
        if (!sounds.wantsGameContext()) {sounds.setGameWindow(nullptr); return;}
        const bool active=gameSelected() && main->isVisible() && !main->isMinimized() &&
            !panel && !settingsOpen && !soundLaunchBackdrop && !closing && !binding && !phraseCapturing &&
            !QApplication::activeModalWidget() && !QApplication::activePopupWidget();
        sounds.setGameWindow(active ? reinterpret_cast<HWND>(main->effectiveWinId()) : nullptr);
    }
    void updateRegistration() {
        updateSoundContext();
        const bool should=coreLicensed && gameSelected()&&!binding&&!phraseCapturing&&!closing&&foregroundClient();
        if (!should) unregisterBind();
        else if (!registered) registered=RegisterHotKey(nullptr,hotkeyId,modifiers(shortcut),virtualKey(shortcut));
        const bool phrasesActive=should && standoffSelected() && !panel && !closing && main->isVisible() && !main->isMinimized();
        phrases.setGameWindow(phrasesActive ? reinterpret_cast<HWND>(main->effectiveWinId()) : nullptr);
        const bool performanceActive=should && !panel && main->isVisible() && !main->isMinimized();
        if (!performanceActive || !performanceLicensed) unregisterPerformanceBind();
        else if (!performanceRegistered) {
            const auto keys=ApologyHotkey::keyboard(performance.shortcut(),true);
            if (keys.key) performanceRegistered=RegisterHotKey(nullptr,performanceHotkeyId,keys.mods|MOD_NOREPEAT,keys.key);
        }
        const bool captureActive=performanceActive && !settingsOpen;
        if (!captureActive || !performanceLicensed) unregisterBenchmarkBind();
        else if (!benchmarkRegistered) {
            const auto keys=ApologyHotkey::keyboard(performance.benchmarkShortcut(),true);
            if (keys.key) benchmarkRegistered=RegisterHotKey(nullptr,benchmarkHotkeyId,keys.mods|MOD_NOREPEAT,keys.key);
        }
        if (!captureActive || !captureLicensed) unregisterCaptureBind();
        else if (!captureRegistered && virtualKey(capture.bind()))
            captureRegistered=RegisterHotKey(nullptr,captureHotkeyId,modifiers(capture.bind()),virtualKey(capture.bind()));
        capture.context(main,captureActive && captureLicensed);
        performance.setContext(main,performanceActive);
        reticleLayer.setContext(main,performanceActive && !settingsOpen);
    }
    void editBind(QWidget *parent) {
        if (binding) return;
        binding=true;
        unregisterBind();
        QDialog dialog(parent);
        dialog.setWindowTitle(QStringLiteral("Бинд быстрого меню"));
        auto *layout=new QVBoxLayout(&dialog);
        auto *input=new QKeySequenceEdit(shortcut,&dialog);
        input->setMaximumSequenceLength(1);
        layout->addWidget(input);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
        layout->addWidget(buttons);
        connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        if (dialog.exec()==QDialog::Accepted) {
            const auto candidate=input->keySequence();
            if (phrases.uses(candidate) || ApologyHotkey::keyboard(candidate)==ApologyHotkey::keyboard(capture.bind()) ||
                (!performance.benchmarkShortcut().isEmpty() &&
                    ApologyHotkey::keyboard(candidate)==ApologyHotkey::keyboard(performance.benchmarkShortcut(),true)) ||
                (!performance.shortcut().isEmpty() &&
                                            ApologyHotkey::keyboard(candidate)==ApologyHotkey::keyboard(performance.shortcut(),true))) {
                QMessageBox::warning(parent,QStringLiteral("Бинд"),QStringLiteral("Клавиша назначена в Toolza, Performance или записи."));
            } else if (virtualKey(candidate)) {
                // Validate global reservation briefly even if the game is not selected.
                if (RegisterHotKey(nullptr,hotkeyId,modifiers(candidate),virtualKey(candidate))) {
                    UnregisterHotKey(nullptr,hotkeyId);
                    shortcut=candidate;
                    QSettings settings(profileFile(),QSettings::IniFormat);
                    settings.setValue("quickMenu/bind",shortcut.toString(QKeySequence::PortableText));
                    settings.sync();
                } else QMessageBox::warning(parent,QStringLiteral("Бинд"),QStringLiteral("Клавиша уже занята."));
            } else QMessageBox::warning(parent,QStringLiteral("Бинд"),QStringLiteral("Выбери F-клавишу, букву, цифру или сочетание."));
        }
        binding=false;
        if (panel) panel->setBindText(shortcut.toString(QKeySequence::NativeText));
        if (bindButton) bindButton->setText(shortcut.toString(QKeySequence::NativeText));
        updateRegistration();
    }
    void addBindRow(QWidget *page) {
        auto *content=page->findChild<QWidget *>("settingsContent");
        if (!content || !content->layout() || content->findChild<QWidget *>("QuickBindRow")) return;
        auto *row=new QWidget(content);
        row->setObjectName("QuickBindRow");
        auto *layout=new QHBoxLayout(row);
        layout->setContentsMargins(0,0,0,0);
        layout->addWidget(new QLabel(QStringLiteral("Быстрое меню"),row));
        layout->addStretch();
        bindButton=new QPushButton(shortcut.toString(QKeySequence::NativeText),row);
        bindButton->setObjectName("QuickBindKey");
        bindButton->setAccessibleName(QStringLiteral("Бинд быстрого меню"));
        bindButton->setToolTip(QStringLiteral("Изменить бинд быстрого меню"));
        bindButton->setMinimumWidth(88);
        bindButton->setAutoDefault(false);
        layout->addWidget(bindButton);
        connect(bindButton,&QPushButton::clicked,row,[this,row] {editBind(row);});
        if (auto *column=qobject_cast<QBoxLayout *>(content->layout())) column->insertWidget(0,row);
        else content->layout()->addWidget(row);
    }
    QWidget *nativeSettings() const {
        if (!main) return nullptr;
        for (auto *widget : main->findChildren<QWidget *>())
            if (widget->objectName()=="XantaresSettingsOverlay") return widget;
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->objectName()=="XantaresSettingsOverlay" && widget->parentWidget()==main) return widget;
        return nullptr;
    }
    static bool prepareCrosshairPage(QWidget *overlay) {
        if (!overlay || overlay->isVisible() ||
            qstrcmp(overlay->metaObject()->className(),"bs::ui::SettingsOverlay")!=0) return false;
        if (overlay->findChild<QWidget *>("CrosshairPage")) return true;
        if (overlay->findChild<QWidget *>("OriginalSettingsFrame")) return false;

        // This build creates its settings widgets lazily. Call only the builder, before any
        // show/activation or fade-in code. Reject unknown binaries before using the private ABI.
        static const bool supportedClient=[] {
            QFile executable(QCoreApplication::applicationFilePath());
            QCryptographicHash hash(QCryptographicHash::Sha256);
            return executable.open(QIODevice::ReadOnly) && hash.addData(&executable) &&
                hash.result().toHex()=="85e020594419168ce9e9e453c834b7301e4c8b8df9e9eaaa2a713ccf64dd3b80";
        }();
        if (!supportedClient) return false;
        using BuildSettings=void (*)(QWidget *);
        const auto client=reinterpret_cast<quintptr>(GetModuleHandleW(nullptr));
        reinterpret_cast<BuildSettings>(client+0xd7fe0)(overlay);
        return overlay->findChild<QWidget *>("CrosshairPage");
    }
    void launchTraining() {
        if (!coreLicensed || !main) return;
        const QPointer<QWidget> home(main->findChild<QWidget *>("XantaresHome"));
        const auto method = apology_training::launchMethod(home);
        if (method.isValid()) {
            close(false);
            if (home && apology_training::requestLaunch(home,method)) return;
        }
        QMessageBox::warning(panel ? panel.data() : main.data(), QStringLiteral("Тренировки"),
            QStringLiteral("Не удалось открыть Apology Training через эмулятор."));
    }

    void toggle() {
        if (panel) {close(); return;}
        if (!coreLicensed || closing || !gameSelected() || !main->isVisible() || main->isMinimized() ||
            QApplication::activeModalWidget() || QApplication::activePopupWidget()) return;
        if (auto *overlay=nativeSettings(); overlay && overlay->isVisible()) return;

        const RECT desktop{GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_YVIRTUALSCREEN),
            GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN),
            GetSystemMetrics(SM_YVIRTUALSCREEN)+GetSystemMetrics(SM_CYVIRTUALSCREEN)};
        savedClipValid=GetClipCursor(&savedClip) && !EqualRect(&savedClip,&desktop);
        savedWindow=main->frameGeometry();
        savedFocus=QApplication::focusWidget();
        savedNativeFocus=GetFocus();
        sounds.setGameWindow(nullptr);
        phrases.setGameWindow(nullptr);
        unregisterPerformanceBind();
        unregisterBenchmarkBind();
        unregisterCaptureBind();
        capture.context(main,false);
        performance.setContext(main,false);
        reticleLayer.setContext(main,false);

        panel=new QuickSettingsPanel(main,
            [this](const SensitivityValues &values) {return applySensitivity(values);},
            [this] {close();},[this] {if(panel) editBind(panel);},
            [this] {attachCrosshair();},shortcut.toString(QKeySequence::NativeText),
            [this](QWidget *parent) {
                return phrases.createPane(parent,[this] {return shortcut;},[this](bool active) {
                    phraseCapturing=active;
                    updateRegistration();
                },[this] {return performance.shortcut();},[this] {return capture.bind();},[this] {return performance.benchmarkShortcut();});
            },[this](QWidget *parent) {
                if (!performanceLicensed) {
                    if (frameGenerationLicensed) return performance.createFrameGenerationPane(parent);
                    return static_cast<QWidget *>(new QLabel(QStringLiteral("Лицензия не включает Performance."),parent));
                }
                return performance.createPane(parent,
                    [this](bool active) { phraseCapturing=active; updateRegistration(); },
                    [this](const QKeySequence &bind) {return validatePerformanceBind(bind);},
                    [this] {unregisterPerformanceBind(); unregisterBenchmarkBind(); updateRegistration();},
                    [this] {return turnOffStockFps();},
                    [this](const QKeySequence &bind) {return validatePerformanceBind(bind,true);});
            },standoffSelected() ? &response : nullptr,[this](QWidget *parent) {
                if (!captureLicensed)
                    return static_cast<QWidget *>(new QLabel(QStringLiteral("Лицензия не включает запись."),parent));
                return capture.createPane(parent,[this] {toggleCapture();},
                    [this](QWidget *widget) {editCaptureBind(widget);},
                    [this](bool modal) {binding=modal; updateRegistration();});
            },[this](QWidget *parent) {
                if (!soundsLicensed)
                    return static_cast<QWidget *>(new QLabel(QStringLiteral("Лицензия не включает Apology Sounds."),parent));
                return static_cast<QWidget *>(new apology_sounds::Pane(parent,sounds,[this](bool modal) {
                    binding=modal; updateRegistration();
                }));
            },[this] { launchTraining(); });
        position();
        panel->setCursor(Qt::ArrowCursor);
        panel->show();
        const auto window=reinterpret_cast<HWND>(panel->winId());
        SetForegroundWindow(window);
        SetFocus(window);
        panel->setFocus(Qt::OtherFocusReason);
        ClipCursor(nullptr);
    }
    void position() {
        if (!panel || !main) return;
        const QRect area=main->contentsRect();
        const QSize size = QuickSettingsPanel::fittedSize(area.size());
        const QPoint offset((area.width()-size.width())/2,(area.height()-size.height())/2);
        panel->setGeometry(QRect(main->mapToGlobal(area.topLeft()+offset),size));
    }
    SensitivityResult applySensitivity(const SensitivityValues &values) {
        if (!standoffSelected()) return SensitivityResult::Failed;
        if (!editor) editor=cameraEditor(main);
        const auto result=updateSensitivity(editor,values);
        if (result!=SensitivityResult::Failed)
            deferred=result==SensitivityResult::Saved ? values : SensitivityValues{};
        return result;
    }
    QPointer<QWidget> editor;
    SensitivityValues deferred;
    void restoreFpsCheckbox() {
        if (!nativeFps || !apologyFps) return;
        auto *layout=nativeFps->parentWidget()->layout();
        if (!layout) return;
        delete layout->replaceWidget(apologyFps,nativeFps);
        delete apologyFps.data();
        nativeFps->setProperty("apologyFpsReplaced",false);
        nativeFps->show();
        if (nativeFpsWasEnabled && !nativeFps->isChecked()) nativeFps->click();
    }

    void replaceFpsCheckbox(QCheckBox *stock) {
        if (!performanceLicensed) return;
        if (stock->property("apologyFpsReplaced").toBool() || !stock->parentWidget() || !stock->isEnabled()) return;
        auto *parent=stock->parentWidget();
        auto *layout=parent->layout();
        if (!layout) return;
        auto *check=new RenderFpsCheckBox(parent);
        check->setToolTip(QStringLiteral("Показывает FPS рендера Apology. Применяется сразу."));
        check->setSizePolicy(stock->sizePolicy());
        check->setFont(stock->font());
        std::unique_ptr<QLayoutItem> removed(layout->replaceWidget(stock,check));
        if (!removed) {delete check;return;}

        const bool wasEnabled=stock->isChecked();
        if (wasEnabled) stock->click();
        if (stock->isChecked() || (wasEnabled && !performance.setSettingsFps(true))) {
            if (!stock->isChecked()) stock->click();
            delete layout->replaceWidget(check,stock);
            delete check;
            return;
        }
        nativeFps=stock;
        apologyFps=check;
        nativeFpsWasEnabled=wasEnabled;
        stock->setProperty("apologyFpsReplaced",true);
        stock->hide();
        performance.bindSettingsFps(check);
        check->show();
    }

    QString turnOffStockFps() {
        auto *overlay=nativeSettings();
        if (!overlay || (!overlay->findChild<QCheckBox *>("EngineShowFps") && !prepareCrosshairPage(overlay)))
            return QStringLiteral("Отключи «Показывать FPS» в штатных настройках движка.");
        auto *stock=overlay->findChild<QCheckBox *>("EngineShowFps");
        if (!stock || !stock->isEnabled())
            return QStringLiteral("Отключи «Показывать FPS» в штатных настройках движка.");
        if (stock->isChecked()) stock->click();
        return !stock->isChecked()
            ? QStringLiteral("Штатный FPS отключён в настройках движка.")
            : QStringLiteral("Клиент не подтвердил отключение штатного FPS.");
    }
    void attachCrosshair() {
        if (!panel || crossPage) return;
        auto *overlay=nativeSettings();
        if (!prepareCrosshairPage(overlay)) {
            panel->crosshairNotice(QStringLiteral("Редактор прицела недоступен в быстром меню этой версии."));
            return;
        }
        auto *page=overlay->findChild<QWidget *>("CrosshairPage");
        auto *stack=qobject_cast<QStackedWidget *>(page->parentWidget());
        if (!stack) {
            panel->crosshairNotice(QStringLiteral("Не удалось подключить редактор прицела."));
            return;
        }
        nativeStack=stack;
        nativePageIndex=stack->indexOf(page);
        nativeSelectedPage=stack->currentWidget();
        crossPage=page;
        stack->removeWidget(page);
        page->setParent(panel->crosshairContainer());
        panel->attachCrosshair(page);
    }
    void restoreCrosshair() {
        crosshairUpdate.stop();
        if (crossPage && nativeStack) {
            if (panel) panel->crosshairContainer()->layout()->removeWidget(crossPage);
            crossPage->hide();
            crossPage->setParent(nativeStack);
            nativeStack->insertWidget(nativePageIndex,crossPage);
            if (nativeSelectedPage && nativeStack->indexOf(nativeSelectedPage)>=0)
                nativeStack->setCurrentWidget(nativeSelectedPage);
        }
        crossPage=nullptr;
        nativeStack=nullptr;
        nativeSelectedPage=nullptr;
    }
    void close(bool restoreClip=true) {
        if (!panel || closing) return;
        closing=true;
        sounds.stopPreview();
        const bool restoreFocus=main && foregroundClient() && main->isVisible() && !main->isMinimized();
        panel->flushSensitivity(true);
        if (crosshairUpdate.isActive() && crossPage) {
            if (auto *apply=crossPage->findChild<QAbstractButton *>("CrosshairApplyButton");
                apply && apply->isVisible() && apply->isEnabled()) apply->click();
        }
        restoreCrosshair();
        panel->hide();
        panel->deleteLater();
        panel=nullptr;
        phraseCapturing=false;
        if (restoreFocus && main) {
            SetForegroundWindow(reinterpret_cast<HWND>(main->effectiveWinId()));
            if (savedFocus && savedFocus->isVisible() && savedFocus->window()==main)
                savedFocus->setFocus(Qt::OtherFocusReason);
            if (IsWindow(savedNativeFocus) &&
                IsChild(reinterpret_cast<HWND>(main->effectiveWinId()),savedNativeFocus))
                SetFocus(savedNativeFocus);
            if (restoreClip && savedClipValid && gameSelected() && foregroundClient() && main->frameGeometry()==savedWindow)
                ClipCursor(&savedClip);
        }
        savedFocus=nullptr;
        savedNativeFocus=nullptr;
        savedClipValid=false;
        closing=false;
        updateRegistration();
    }

    bool coreLicensed=false, performanceLicensed=false, captureLicensed=false, soundsLicensed=false, frameGenerationLicensed=false;
    QPointer<QCheckBox> nativeFps, apologyFps;
    bool nativeFpsWasEnabled=false;
    apology_sounds::Controller sounds;
    bool soundLaunchBackdrop=false;
    input_response::Controller response;
    bool settingsOpen=false;
    QuickPhrases phrases;
    performance::Controller performance;
    apology_capture::Controller capture;
    QPointer<QTabBar> tabs;
    QPointer<QWidget> main,savedFocus,crossPage,nativeSelectedPage;
    QPointer<QStackedWidget> nativeStack;
    QPointer<QPushButton> bindButton;
    QPointer<QuickSettingsPanel> panel;
    HWINEVENTHOOK foregroundEvents=nullptr;
    QKeySequence shortcut;
    QTimer crosshairUpdate;
    HWND savedNativeFocus=nullptr;
    RECT savedClip{};
    QRect savedWindow;
    bool savedClipValid=false;
    int nativePageIndex=0;
    bool registered=false,performanceRegistered=false,benchmarkRegistered=false,captureRegistered=false,binding=false,closing=false,phraseCapturing=false;
};
