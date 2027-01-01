#pragma once

#include "defaults_path.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QComboBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QTabWidget>
#include <QStackedWidget>
#include <QToolButton>
#include <array>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QTimer>
#include <algorithm>
#include <functional>
#include <windows.h>

struct ApologyHotkey {
    UINT key = 0;
    UINT mods = 0;

    static QString name(UINT key) {
        if ((key>='A' && key<='Z') || (key>='0' && key<='9')) return QChar(ushort(key));
        if (key>=VK_F1 && key<=VK_F24) return QStringLiteral("F%1").arg(key-VK_F1+1);
        if (key>=VK_NUMPAD0 && key<=VK_NUMPAD9) return QStringLiteral("Num%1").arg(key-VK_NUMPAD0);
        for (const auto &entry : names) if (entry.key==key) return QString::fromLatin1(entry.text);
        return {};
    }

    static UINT virtualKey(QString key) {
        key=key.trimmed().toLower();
        if (key.size()==1 && ((key[0]>=u'0' && key[0]<=u'9') ||
            (key[0]>=u'a' && key[0]<=u'z'))) return key[0].toUpper().unicode();
        bool ok=false;
        if (key.startsWith('f') && key.size()>1) {
            const int f=key.mid(1).toInt(&ok);
            if (ok && f>=1 && f<=24) return VK_F1+f-1;
        }
        if (key.startsWith("num") && key.size()==4 && key[3]>=u'0' && key[3]<=u'9')
            return VK_NUMPAD0+key[3].digitValue();
        if (key=="return") key="enter";
        if (key=="escape") key="esc";
        if (key=="ins") key="insert";
        if (key=="del") key="delete";
        if (key=="pgup") key="pageup";
        if (key=="pgdown") key="pagedown";
        for (const auto &entry : names)
            if (key.compare(QLatin1String(entry.text),Qt::CaseInsensitive)==0) return entry.key;
        return 0;
    }

    static UINT modifiers(Qt::KeyboardModifiers mods) {
        return (mods.testFlag(Qt::ShiftModifier)?MOD_SHIFT:0) |
            (mods.testFlag(Qt::ControlModifier)?MOD_CONTROL:0) |
            (mods.testFlag(Qt::AltModifier)?MOD_ALT:0) | (mods.testFlag(Qt::MetaModifier)?MOD_WIN:0);
    }

    static ApologyHotkey keyboard(const QKeySequence &sequence,bool keypadDigits=false) {
        if (sequence.count()!=1) return {};
        const auto key=sequence[0];
        if (keypadDigits && key.keyboardModifiers().testFlag(Qt::KeypadModifier) &&
            key.key()>=Qt::Key_0 && key.key()<=Qt::Key_9)
            return {UINT(VK_NUMPAD0+key.key()-Qt::Key_0),modifiers(key.keyboardModifiers())};
        return parse(sequence.toString(QKeySequence::PortableText));
    }

    static ApologyHotkey parse(const QString &text) {
        const auto parts=text.split('+');
        UINT mods=0;
        for (qsizetype i=0;i+1<parts.size();++i) {
            const auto part=parts[i].trimmed().toLower();
            if (part=="ctrl") mods|=MOD_CONTROL;
            else if (part=="shift") mods|=MOD_SHIFT;
            else if (part=="alt") mods|=MOD_ALT;
            else if (part=="win" || part=="meta") mods|=MOD_WIN;
            else return {};
        }
        const UINT key=virtualKey(parts.constLast());
        return {key,mods};
    }

    QString text() const {
        QString result;
        if (mods&MOD_CONTROL) result+="Ctrl+";
        if (mods&MOD_ALT) result+="Alt+";
        if (mods&MOD_SHIFT) result+="Shift+";
        if (mods&MOD_WIN) result+="Win+";
        return result+name(key);
    }

    bool operator==(const ApologyHotkey &other) const { return key==other.key && mods==other.mods; }
    bool mouse() const { return key==VK_MBUTTON || key==VK_XBUTTON1 || key==VK_XBUTTON2; }

private:
    struct KeyName { const char *text; UINT key; };
    static constexpr KeyName names[]={
        {"Enter",VK_RETURN},{"Space",VK_SPACE},{"Tab",VK_TAB},{"Esc",VK_ESCAPE},
        {"Backspace",VK_BACK},{"Insert",VK_INSERT},{"Delete",VK_DELETE},{"Home",VK_HOME},
        {"End",VK_END},{"PageUp",VK_PRIOR},{"PageDown",VK_NEXT},{"Left",VK_LEFT},
        {"Up",VK_UP},{"Right",VK_RIGHT},{"Down",VK_DOWN},{"Pause",VK_PAUSE},
        {"CapsLock",VK_CAPITAL},{"ScrollLock",VK_SCROLL},{"Shift",VK_SHIFT},
        {"Ctrl",VK_CONTROL},{"Alt",VK_MENU},{";",VK_OEM_1},{"=",VK_OEM_PLUS},
        {",",VK_OEM_COMMA},{"-",VK_OEM_MINUS},{".",VK_OEM_PERIOD},{"/",VK_OEM_2},
        {"`",VK_OEM_3},{"[",VK_OEM_4},{"\\",VK_OEM_5},{"]",VK_OEM_6},{"'",VK_OEM_7},
        {"Mouse3",VK_MBUTTON},{"Mouse4",VK_XBUTTON1},{"Mouse5",VK_XBUTTON2}
    };
};

class PhraseBindButton final : public QPushButton {
public:
    PhraseBindButton(QString binding,bool hotkey,std::function<void(bool)> captureChanged,QWidget *parent,
                     bool allowMouse=true)
        : QPushButton(parent), binding(std::move(binding)), hotkey(hotkey), allowMouse(allowMouse),
          captureChanged(std::move(captureChanged)) {
        setAutoDefault(false);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setMinimumHeight(32);
        setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);
        setMinimumWidth(104);
        refresh();
        connect(this,&QPushButton::clicked,this,[this] {
            if (capturing) return;
            setFocus(Qt::MouseFocusReason);
            capturing=true;
            setText(QStringLiteral("Нажми…"));
            qApp->installEventFilter(this);
            this->captureChanged(true);
        });
    }

    ~PhraseBindButton() override { finish(); }
    QString value() const { return binding; }
    std::function<void(const QString &)> onAssign;
    void clear() { binding.clear(); if (onAssign) onAssign(binding); finish(); refresh(); }

protected:
    bool eventFilter(QObject *target,QEvent *event) override {
        if (!capturing) return false;
        if ((event->type()==QEvent::Hide && target==this) ||
            (event->type()==QEvent::WindowDeactivate && target==window())) {
            finish();
            return false;
        }
        const auto *widget=qobject_cast<QWidget *>(target);
        if (!widget || widget->window()!=window()) return false;
        if (event->type()==QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (event->type()==QEvent::KeyPress || event->type()==QEvent::KeyRelease) {
            const auto *key=static_cast<QKeyEvent *>(event);
            if (key->isAutoRepeat()) return true;
            UINT vk=key->nativeVirtualKey();
            if (!vk) vk=ApologyHotkey::keyboard(QKeySequence(key->key()),true).key;
            const bool modifier=key->key()==Qt::Key_Shift || key->key()==Qt::Key_Control || key->key()==Qt::Key_Alt;
            if (hotkey && key->key()==Qt::Key_Escape && key->modifiers()==Qt::NoModifier) {
                finish();
            } else if (hotkey && key->key()==Qt::Key_Backspace && key->modifiers()==Qt::NoModifier &&
                       event->type()==QEvent::KeyPress) {
                clear();
            } else if (event->type()==QEvent::KeyPress && !modifier && key->key()!=Qt::Key_Meta &&
                       !ApologyHotkey::name(vk).isEmpty()) {
                assign({vk,hotkey ? ApologyHotkey::modifiers(key->modifiers()) : 0});
            } else if (!hotkey && modifier && event->type()==QEvent::KeyRelease) {
                assign({UINT(key->key()==Qt::Key_Shift ? VK_SHIFT : key->key()==Qt::Key_Alt ? VK_MENU : VK_CONTROL),0});
            }
            return true;
        }
        if (event->type()==QEvent::MouseButtonPress) {
            const auto *mouse=static_cast<QMouseEvent *>(event);
            UINT vk=0;
            if (mouse->button()==Qt::MiddleButton) vk=VK_MBUTTON;
            else if (mouse->button()==Qt::BackButton) vk=VK_XBUTTON1;
            else if (mouse->button()==Qt::ForwardButton) vk=VK_XBUTTON2;
            if (vk && hotkey && allowMouse) {
                assign({vk,ApologyHotkey::modifiers(mouse->modifiers())});
                return true;
            }
            finish();
            return widget==this;
        }
        return false;
    }

private:
    void finish() {
        if (!capturing) return;
        capturing=false;
        qApp->removeEventFilter(this);
        refresh();
        captureChanged(false);
    }
    void refresh() {
        const auto parsed=ApologyHotkey::parse(binding);
        setText(binding.isEmpty() ? QStringLiteral("Назначить") : parsed.key ? parsed.text() : binding);
    }
    void assign(ApologyHotkey key) { binding=key.text(); if (onAssign) onAssign(binding); finish(); }

    QString binding;
    bool hotkey,allowMouse;
    std::function<void(bool)> captureChanged;
    bool capturing=false;
};
class QuickPhrases final : public QObject {
public:
    QuickPhrases() {
        const QSettings settings(profileFile(),QSettings::IniFormat);
        enabled=settings.value("toolza/enabled",false).toBool();
        loadOptions(settings);
        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
        connect(&timer,&QTimer::timeout,this,[this] {advance();});
        connect(qApp,&QCoreApplication::aboutToQuit,this,[this] {setGameWindow(nullptr);});
    }

    ~QuickPhrases() override { stopListening(); }

    void resolveDefaultRepeat(const QKeySequence &recording) {
        // A stock F9 once conflicted with the recorder and blocked saving every field.
        if (options.profiles.isEmpty() || !stockRepeat ||
            !(ApologyHotkey::keyboard(recording)==ApologyHotkey{VK_F9,0})) return;
        auto &repeat=options.profiles.first().repeat;
        if (!(ApologyHotkey::parse(repeat)==ApologyHotkey{VK_F9,0})) return;
        repeat=uses(ApologyHotkey{VK_F9,MOD_SHIFT}) ? QString{} : QStringLiteral("Shift+F9");
    }

    QWidget *createPane(QWidget *parent,std::function<QKeySequence()> menuBind,
                        std::function<void(bool)> captureChanged,std::function<QKeySequence()> overlayBind={},
                        std::function<QKeySequence()> captureBind={},std::function<QKeySequence()> benchmarkBind={}) {
        auto *pane=new QWidget(parent);
        pane->setObjectName("QuickPhrases");
        auto *layout=new QVBoxLayout(pane);
        layout->setContentsMargins(12,8,12,8);
        auto *toggle=new QCheckBox(QStringLiteral("Включить быстрые фразы"),pane);
        toggle->setObjectName("QuickPhrasesEnabled");
        toggle->setProperty("apologySwitch", true);
        toggle->setChecked(enabled);
        toggle->setEnabled(!options.profiles.isEmpty());
        toggle->setMinimumHeight(32);
        toggle->setCursor(Qt::PointingHandCursor);
        toggle->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);
        layout->addWidget(toggle);
        auto *status=new QLabel(pane);
        status->setObjectName("QuickPhrasesStatus");
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        status->setText(hotkeyProblem.isEmpty() ? lastAction : hotkeyProblem);
        if (options.profiles.isEmpty()) {
            status->setText(QStringLiteral("Не найдены установленные наборы фраз Spammer."));
            layout->addWidget(status);
            layout->addStretch();
            return pane;
        }

        auto proposed=std::make_shared<Options>(options);
        auto *tabs=new QTabWidget(pane);
        tabs->setObjectName("QuickPhraseOptions");
        auto *sets=addPage(tabs,QStringLiteral("Кнопки"));
        auto *sequence=addPage(tabs,QStringLiteral("Чат и задержки"));
        layout->addWidget(tabs,1);
        auto *fields=sets->parentWidget();
        auto *help=new QLabel(QStringLiteral("Выбери кнопку, нажми клавишу или Mouse3–5 и сохрани. Esc отменяет назначение."),fields);
        help->setWordWrap(true);
        sets->addWidget(help,0,0,1,2);
        auto *selector=new QComboBox(fields);
        selector->setObjectName("QuickPhraseProfile");
        selector->setAccessibleName(QStringLiteral("Набор фраз"));
        sets->addWidget(new QLabel(QStringLiteral("Набор фраз"),fields),1,0);
        sets->addWidget(selector,1,1);
        auto *profiles=new QStackedWidget(fields);
        sets->addWidget(profiles,2,0,1,2);
        const QString labels[]{QStringLiteral("Отправить один раз"),QStringLiteral("Повтор вкл. / выкл."),
                               QStringLiteral("Начать сначала"),QStringLiteral("Доп. клавиша чата")};
        for (auto &profile : proposed->profiles) {
            selector->addItem(profile.name);
            auto *page=new QWidget(profiles);
            auto *form=new QGridLayout(page);
            form->setContentsMargins(0,4,0,4);
            form->setVerticalSpacing(7);
            form->setColumnStretch(0,1);
            form->setColumnStretch(1,2);
            QString *binds[]{&profile.once,&profile.repeat,&profile.reset,&profile.extraKey};
            for (int i=0;i<4;++i) {
                form->addWidget(new QLabel(labels[i],page),i,0);
                auto *button=addBind(form,i,1,*binds[i],i!=3,captureChanged,status);
                button->setAccessibleName(profile.name+" · "+labels[i]);
                button->setObjectName(QStringLiteral("QuickPhraseBind%1_%2").arg(profiles->count()).arg(i));
            }
            form->addWidget(new QLabel(QStringLiteral("Порядок фраз"),page),4,0);
            auto *order=new QComboBox(page);
            order->addItems({QStringLiteral("Случайный"),QStringLiteral("По порядку")});
            order->setCurrentIndex(profile.sequential ? 1 : 0);
            connect(order,&QComboBox::currentIndexChanged,order,[&profile](int i) {profile.sequential=i==1;});
            form->addWidget(order,4,1);
            profiles->addWidget(page);
        }
        connect(selector,&QComboBox::currentIndexChanged,profiles,&QStackedWidget::setCurrentIndex);
        sets->addWidget(new QLabel(QStringLiteral("Выключить спаммер"),fields),3,0);
        addBind(sets,3,1,proposed->stop,true,captureChanged,status);
        sets->setRowStretch(4,1);
        sets->setColumnStretch(0,1);
        sets->setColumnStretch(1,2);
        auto *hook=new QCheckBox(QStringLiteral("Перехватывать клавиатурные бинды"),sequence->parentWidget());
        hook->setChecked(options.hook);
        connect(hook,&QCheckBox::toggled,hook,[proposed](bool value) {proposed->hook=value;});
        sequence->addWidget(hook,11,0,1,3);

        sequence->addWidget(new QLabel(QStringLiteral("Шаг"),sequence->parentWidget()),0,0);
        sequence->addWidget(new QLabel(QStringLiteral("Клавиша"),sequence->parentWidget()),0,1);
        sequence->addWidget(new QLabel(QStringLiteral("Пауза после, мс"),sequence->parentWidget()),0,2);
        const QString steps[]{QStringLiteral("Открыть чат"),QStringLiteral("Кнопка чата 1"),
            QStringLiteral("Кнопка чата 2"),QStringLiteral("Вставить / ввести фразу"),
            QStringLiteral("Отправить"),QStringLiteral("Выйти из чата")};
        const int keyIndex[]{0,1,2,-1,3,4};
        for (int i=0;i<6;++i) {
            sequence->addWidget(new QLabel(steps[i],sequence->parentWidget()),i+1,0);
            const int k=keyIndex[i];
            if (k>=0) addBind(sequence,i+1,1,proposed->chat[k],false,captureChanged,status);
            if (i<5) addNumber(sequence,i+1,2,proposed->delay[i],60000);
        }
        sequence->addWidget(new QLabel(QStringLiteral("Удержание клавиши, мс"),sequence->parentWidget()),7,0);
        addNumber(sequence,7,1,proposed->hold,60000);
        sequence->addWidget(new QLabel(QStringLiteral("Интервал повтора, от / до, мс"),sequence->parentWidget()),8,0);
        addNumber(sequence,8,1,proposed->repeatMin,3600000);
        addNumber(sequence,8,2,proposed->repeatMax,3600000);
        sequence->addWidget(new QLabel(QStringLiteral("Ввод текста"),sequence->parentWidget()),9,0);
        auto *method=new QComboBox(sequence->parentWidget());
        method->addItems({QStringLiteral("Вставка Ctrl+V"),QStringLiteral("Посимвольный ввод")});
        method->setCurrentIndex(options.typeText ? 1 : 0);
        connect(method,&QComboBox::currentIndexChanged,method,[proposed](int i) {proposed->typeText=i==1;});
        sequence->addWidget(method,9,1,1,2);
        sequence->addWidget(new QLabel(QStringLiteral("Часть заголовка окна"),sequence->parentWidget()),10,0);
        auto *title=new QLineEdit(options.window,sequence->parentWidget());
        title->setPlaceholderText(QStringLiteral("Фильтр по заголовку выключен"));
        connect(title,&QLineEdit::textChanged,title,[proposed](const QString &value) {proposed->window=value.trimmed();});
        sequence->addWidget(title,10,1,1,2);
        sequence->setRowStretch(12,1);
        sequence->setColumnStretch(1,1);
        sequence->setColumnStretch(2,1);

        auto *footer=new QHBoxLayout;
        auto *save=new QPushButton(QStringLiteral("Сохранить"),pane);
        save->setObjectName("QuickPhraseSave");
        save->setMinimumHeight(34);
        save->setProperty("accent",true);
        save->setCursor(Qt::PointingHandCursor);
        save->setAutoDefault(false);
        footer->addWidget(save);
        footer->addWidget(status,1);
        layout->addLayout(footer);
        connect(toggle,&QCheckBox::toggled,pane,[this,toggle,status](bool checked) {
            if (!setEnabled(checked)) {
                const QSignalBlocker blocker(toggle);
                toggle->setChecked(enabled);
                status->setText(QStringLiteral("Не удалось сохранить переключатель."));
            } else {
                status->setText(checked ? QStringLiteral("Бинды активируются после закрытия меню.")
                                        : QStringLiteral("Фразы выключены."));
            }
        });
        connect(save,&QPushButton::clicked,pane,[this,proposed,status,menuBind=std::move(menuBind),overlayBind=std::move(overlayBind),captureBind=std::move(captureBind),benchmarkBind=std::move(benchmarkBind)] {
            status->setText(saveOptions(*proposed,ApologyHotkey::keyboard(menuBind()),
                overlayBind ? ApologyHotkey::keyboard(overlayBind(),true) : ApologyHotkey{},
                captureBind ? ApologyHotkey::keyboard(captureBind()) : ApologyHotkey{},
                benchmarkBind ? ApologyHotkey::keyboard(benchmarkBind(),true) : ApologyHotkey{}));
        });
        return pane;
    }

    void setGameWindow(HWND window) {
        const auto active=enabled && eligible(window) ? window : nullptr;
        if (active==gameWindow) return;
        stopListening();
        gameWindow=active;
        if (!active) return;
        hotkeyProblem.clear();
        for (qsizetype i=0;i<options.profiles.size();++i) {
            const auto &profile=options.profiles[i];
            addBinding(profile.once,i,Action::Once);
            addBinding(profile.repeat,i,Action::Repeat);
            addBinding(profile.reset,i,Action::Reset);
        }
        addBinding(options.stop,-1,Action::Stop);
        if (!mouseBindings.isEmpty()) mouseHook=startHook(WH_MOUSE_LL,mouseEvent);
        if (options.hook && !keyboardBindings.isEmpty()) keyboardHook=startHook(WH_KEYBOARD_LL,keyEvent);
    }

    bool nativeHotkey(WPARAM id,LPARAM code) {
        if (options.hook || id<firstId || id>=firstId+WPARAM(keyboardBindings.size())) return false;
        const auto binding=keyboardBindings[qsizetype(id-firstId)];
        if (binding.keys==ApologyHotkey{HIWORD(code),UINT(LOWORD(code)&(MOD_ALT|MOD_CONTROL|MOD_SHIFT|MOD_WIN))} &&
            eligible(gameWindow)) apply(binding);
        return true;
    }

    bool uses(const QKeySequence &sequence) const {
        return uses(ApologyHotkey::keyboard(sequence));
    }

    bool uses(const ApologyHotkey &candidate) const {
        if (!candidate.key) return false;
        if (candidate==ApologyHotkey::parse(options.stop)) return true;
        if (!options.typeText && candidate==ApologyHotkey{'V',MOD_CONTROL}) return true;
        if (!candidate.mods) {
            for (const auto &key : options.chat)
                if (candidate.key==ApologyHotkey::virtualKey(key)) return true;
            for (const auto &profile : options.profiles)
                if (candidate.key==ApologyHotkey::virtualKey(profile.extraKey)) return true;
        }
        for (const auto &profile : options.profiles)
            for (const auto &key : {profile.once,profile.repeat,profile.reset})
                if (candidate==ApologyHotkey::parse(key)) return true;
        return false;
    }

private:
    static constexpr int firstId=0x6a80;
    static constexpr int trialId=0x6a7f;
    static constexpr ULONG_PTR ownInput=0x544f4f4c;
    static constexpr const char *chatNames[]{"open_chat","chat_1","chat_2","send","exit_chat"};
    static constexpr const char *pauseNames[]{"after_open","after_chat_1","after_chat_2","after_paste","after_send"};
    enum class Action { Once, Repeat, Reset, Stop };
    enum class Phase { ReleaseTrigger, Next, ReleaseKey, Repeat };
    struct Profile {
        QString name,file,once,repeat,reset,extraKey;
        bool sequential;
    };
    struct Options {
        QList<Profile> profiles;
        std::array<QString,5> chat;
        std::array<int,5> delay{};
        int hold=20,repeatMin=800,repeatMax=1500;
        QString stop,window;
        bool hook=false,typeText=false;
    };
    struct Binding {
        ApologyHotkey keys;
        qsizetype profile;
        Action action;
    };
    struct ChatStep { UINT key; bool text; int delay; };


    static QGridLayout *addPage(QTabWidget *tabs,const QString &name) {
        auto *scroll=new QScrollArea(tabs);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setStyleSheet(QStringLiteral("QScrollArea, QWidget#PhraseFields {background:transparent;border:0;}"));
        auto *fields=new QWidget(scroll);
        fields->setObjectName("PhraseFields");
        auto *grid=new QGridLayout(fields);
        grid->setContentsMargins(8,8,10,8);
        grid->setVerticalSpacing(5);
        scroll->setWidget(fields);
        scroll->viewport()->setAutoFillBackground(false);
        tabs->addTab(scroll,name);
        return grid;
    }

    static PhraseBindButton *addBind(QGridLayout *grid,int row,int column,QString &value,
                        bool hotkey,const std::function<void(bool)> &capture,QLabel *status) {
        auto *holder=new QWidget(grid->parentWidget());
        auto *line=new QHBoxLayout(holder);
        line->setContentsMargins(0,0,0,0);
        line->setSpacing(4);
        auto *button=new PhraseBindButton(value,hotkey,capture,holder);
        button->onAssign=[&value,status](const QString &binding) {
            value=binding;
            status->setText(QStringLiteral("Нажми «Сохранить», чтобы применить кнопки."));
        };
        line->addWidget(button,1);
        auto *clear=new QToolButton(holder);
        clear->setText(QStringLiteral("×"));
        clear->setFixedSize(32,32);
        clear->setCursor(Qt::PointingHandCursor);
        clear->setAccessibleName(QStringLiteral("Очистить клавишу"));
        line->addWidget(clear);
        QObject::connect(clear,&QToolButton::clicked,button,&PhraseBindButton::clear);
        grid->addWidget(holder,row,column);
        return button;
    }

    static void addNumber(QGridLayout *grid,int row,int column,int &value,int max) {
        auto *field=new QSpinBox(grid->parentWidget());
        field->setRange(0,max);
        field->setValue(value);
        field->setAlignment(Qt::AlignCenter);
        field->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field->setKeyboardTracking(false);
        QObject::connect(field,&QSpinBox::valueChanged,field,[&value](int n) {value=n;});
        grid->addWidget(field,row,column);
    }

    static QJsonDocument readJson(const QString &path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size()>1024*1024) return {};
        return QJsonDocument::fromJson(file.readAll());
    }

    void loadOptions(const QSettings &settings) {
        const QDir legacy(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)+"/so2_spammer/dist");
        const QDir installed(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)+"/Apology/Spammer");
        const QDir shipped(defaultAsset("Spammer"));
        for (const auto &source : {legacy,installed,shipped}) {
            if (!QFileInfo::exists(source.filePath("config.json"))) continue;
            options=Options{};
            loadSource(settings,source);
            if (!options.profiles.isEmpty()) return;
        }
    }

    void loadSource(const QSettings &settings,const QDir &source) {
        const auto root=source.canonicalPath();
        if (root.isEmpty()) return;
        const auto defaults=readJson(source.filePath("config.json")).object();
        const auto stored=settings.value("toolza/options");
        const auto saved=stored.metaType().id()==QMetaType::QVariantMap
            ? QJsonObject::fromVariantMap(stored.toMap()) : QJsonDocument::fromJson(stored.toByteArray()).object();
        auto config=defaults;
        for (auto it=saved.constBegin();it!=saved.constEnd();++it) config.insert(it.key(),it.value());

        const auto keys=config.value("keys").toObject();
        const auto delays=config.value("delays_ms").toObject();
        const int fallback[]{100,200,150,80,100};
        for (int i=0;i<5;++i) {
            options.chat[i]=keys.value(chatNames[i]).toString();
            options.delay[i]=qBound(0,delays.value(pauseNames[i]).toInt(fallback[i]),60000);
        }
        const auto limits=config.value("spam").toObject().value("interval_ms").toArray();
        if (limits.size()==2) {
            options.repeatMin=qBound(0,limits[0].toInt(800),3600000);
            options.repeatMax=qBound(options.repeatMin,limits[1].toInt(1500),3600000);
        }
        options.hold=qBound(0,config.value("key_hold_ms").toInt(20),60000);
        options.stop=config.value("quit_hotkey").toString();
        options.window=config.value("only_when_window_contains").toString();
        options.hook=config.value("hotkey_mode").toString()=="hook";
        options.typeText=config.value("input_method").toString()=="type";

        const auto overrides=saved.value("profiles").toObject();
        for (const auto &entry : defaults.value("profiles").toArray()) {
            const auto cfg=entry.toObject();
            const auto name=cfg.value("name").toString();
            const QString relative=QDir::cleanPath(cfg.value("phrases_file").toString());
            const auto file=QFileInfo(source.filePath(relative)).canonicalFilePath();
            if (name.isEmpty() || !file.startsWith(root+'/',Qt::CaseInsensitive) || !QFileInfo(file).isFile()) continue;
            const auto key=QStringLiteral("toolza/profile%1/").arg(options.profiles.size());
            const auto custom=overrides.value(QDir(root).relativeFilePath(file)).toObject();
            if (options.profiles.isEmpty()) stockRepeat=!custom.contains("repeat");
            options.profiles.append(Profile{name,file,
                custom.value("once").toString(settings.value(key+"copy",cfg.value("once").toString()).toString()),
                custom.value("repeat").toString(cfg.value("spam").toString()),
                custom.value("reset").toString(settings.value(key+"reset",cfg.value("reset").toString()).toString()),
                custom.value("extra_key").toString(cfg.value("extra_key").toString()),
                custom.value("order").toString(cfg.value("order").toString())=="sequential"});
        }
        sourceRoot=root;
    }

    QString statePath(const Profile &profile) const {
        if (sourceRoot != QDir(defaultAsset("Spammer")).canonicalPath()) return profile.file + ".state";
        const auto directory = QFileInfo(profileFile()).absolutePath() + "/SpammerState";
        QDir().mkpath(directory);
        return QDir(directory).filePath(QFileInfo(profile.file).fileName() + ".state");
    }

    bool setEnabled(bool value) {
        QSettings settings(profileFile(),QSettings::IniFormat);
        settings.setValue("toolza/enabled",value);
        settings.sync();
        if (settings.status()!=QSettings::NoError) return false;
        enabled=value;
        if (!enabled) setGameWindow(nullptr);
        return true;
    }

    QString saveOptions(const Options &proposed,ApologyHotkey menuBind,ApologyHotkey overlayBind,ApologyHotkey captureBind={},ApologyHotkey benchmarkBind={}) {
        if (proposed.repeatMin>proposed.repeatMax)
            return QStringLiteral("Начало интервала повтора больше конца.");
        QSet<UINT> chatKeys;
        for (const auto &value : proposed.chat) if (!value.isEmpty()) chatKeys.insert(ApologyHotkey::virtualKey(value));
        for (const auto &profile : proposed.profiles)
            if (!profile.extraKey.isEmpty()) chatKeys.insert(ApologyHotkey::virtualKey(profile.extraKey));
        if (chatKeys.contains(0)) return QStringLiteral("Не распознана клавиша в последовательности чата.");
        for (const auto reserved : {menuBind,overlayBind,captureBind,benchmarkBind})
            if ((!proposed.typeText && reserved==ApologyHotkey{'V',MOD_CONTROL}) ||
                (reserved.mods==0 && chatKeys.contains(reserved.key)))
                return QStringLiteral("Клавиша быстрого меню, записи или оверлея занята в последовательности чата.");

        QStringList bindings{proposed.stop};
        for (const auto &profile : proposed.profiles) bindings << profile.once << profile.repeat << profile.reset;
        QList<ApologyHotkey> seen{menuBind,overlayBind,captureBind,benchmarkBind};
        for (const auto &text : bindings) {
            if (text.isEmpty()) continue;
            const auto keys=ApologyHotkey::parse(text);
            if (!keys.key) return QStringLiteral("Не распознано: %1").arg(text);
            if (keys==captureBind) return QStringLiteral("%1 занята записью. Выбери другую клавишу.").arg(text);
            if (seen.contains(keys)) return QStringLiteral("Бинд уже используется: %1").arg(text);
            if (!proposed.typeText && keys==ApologyHotkey{'V',MOD_CONTROL})
                return QStringLiteral("Ctrl+V нужен для вставки фразы.");
            if (!proposed.hook && !keys.mouse()) {
                if (keys.mods==0 && chatKeys.contains(keys.key))
                    return QStringLiteral("Клавиша %1 используется в последовательности чата.").arg(text);
                if (!RegisterHotKey(nullptr,trialId,keys.mods|MOD_NOREPEAT,keys.key))
                    return QStringLiteral("Windows не зарегистрировала клавишу %1.").arg(text);
                UnregisterHotKey(nullptr,trialId);
            }
            seen.append(keys);
        }

        QJsonObject keys,delays,sets;
        for (int i=0;i<5;++i) {
            keys.insert(chatNames[i],proposed.chat[i]);
            delays.insert(pauseNames[i],proposed.delay[i]);
        }
        for (const auto &profile : proposed.profiles) {
            sets.insert(QDir(sourceRoot).relativeFilePath(profile.file),
                QJsonObject{{"once",profile.once},{"repeat",profile.repeat},{"reset",profile.reset},
                            {"extra_key",profile.extraKey},{"order",profile.sequential?"sequential":"random"}});
        }
        const QJsonObject settingsData{{"keys",keys},{"delays_ms",delays},{"key_hold_ms",proposed.hold},
            {"spam",QJsonObject{{"interval_ms",QJsonArray{proposed.repeatMin,proposed.repeatMax}}}},
            {"quit_hotkey",proposed.stop},{"only_when_window_contains",proposed.window},
            {"hotkey_mode",proposed.hook?"hook":"register"},{"input_method",proposed.typeText?"type":"paste"},
            {"profiles",sets}};
        QSettings settings(profileFile(),QSettings::IniFormat);
        settings.setValue("toolza/options",QJsonDocument(settingsData).toJson(QJsonDocument::Compact));
        settings.sync();
        if (settings.status()!=QSettings::NoError) return QStringLiteral("Не удалось сохранить настройки.");
        stockRepeat=false;
        options=proposed;
        options.profiles.detach();
        hotkeyProblem.clear();
        lastAction=QStringLiteral("Настройки сохранены.");
        return lastAction;
    }

    bool eligible(HWND window) const {
        if (!window || GetForegroundWindow()!=window) return false;
        if (options.window.isEmpty()) return true;
        wchar_t title[512]{};
        const int size=GetWindowTextW(window,title,512);
        return QString::fromWCharArray(title,size).contains(options.window,Qt::CaseInsensitive);
    }

    void addBinding(const QString &text,qsizetype profile,Action action) {
        const auto keys=ApologyHotkey::parse(text);
        if (!keys.key) return;
        const Binding binding{keys,profile,action};
        if (keys.mouse()) {
            mouseBindings.append(binding);
        } else if (options.hook ||
                   RegisterHotKey(nullptr,firstId+int(keyboardBindings.size()),keys.mods|MOD_NOREPEAT,keys.key)) {
            keyboardBindings.append(binding);
        } else {
            hotkeyProblem=QStringLiteral("Клавиша занята: %1").arg(text);
        }
    }

    HHOOK startHook(int type,HOOKPROC callback) {
        HMODULE module=nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(callback),&module);
        listener=this;
        const auto hook=SetWindowsHookExW(type,callback,module,0);
        if (!hook) hotkeyProblem=QStringLiteral("Windows не подключила перехват биндов Toolza.");
        return hook;
    }

    void stopListening() {
        if (!options.hook)
            for (qsizetype i=0;i<keyboardBindings.size();++i) UnregisterHotKey(nullptr,firstId+int(i));
        if (mouseHook) UnhookWindowsHookEx(mouseHook);
        if (keyboardHook) UnhookWindowsHookEx(keyboardHook);
        mouseHook=keyboardHook=nullptr;
        if (listener==this) listener=nullptr;
        keyboardBindings.clear();
        mouseBindings.clear();
        swallowed.clear();
        ++bindingGeneration;
        cancelSend();
    }

    static bool down(UINT key) { return (GetAsyncKeyState(key)&0x8000)!=0; }
    static UINT modsDown() {
        return (down(VK_SHIFT)?MOD_SHIFT:0)|(down(VK_CONTROL)?MOD_CONTROL:0)|
            (down(VK_MENU)?MOD_ALT:0)|((down(VK_LWIN)||down(VK_RWIN))?MOD_WIN:0);
    }

    static LRESULT CALLBACK mouseEvent(int code,WPARAM message,LPARAM data) {
        if (code==HC_ACTION && listener && GetForegroundWindow()==listener->gameWindow) {
            UINT key=0;
            if (message==WM_MBUTTONDOWN) key=VK_MBUTTON;
            else if (message==WM_XBUTTONDOWN) {
                const auto *event=reinterpret_cast<const MSLLHOOKSTRUCT *>(data);
                key=HIWORD(event->mouseData)==XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
            }
            if (key) listener->queueBinding(listener->mouseBindings,key);
        }
        return CallNextHookEx(nullptr,code,message,data);
    }

    static LRESULT CALLBACK keyEvent(int code,WPARAM message,LPARAM data) {
        if (code==HC_ACTION && listener) {
            const auto *event=reinterpret_cast<const KBDLLHOOKSTRUCT *>(data);
            const UINT vk=event->vkCode;
            if (event->dwExtraInfo!=ownInput) {
                if (message==WM_KEYUP || message==WM_SYSKEYUP) {
                    if (listener->swallowed.remove(vk)) return 1;
                } else if (GetForegroundWindow()==listener->gameWindow &&
                           (message==WM_KEYDOWN || message==WM_SYSKEYDOWN)) {
                    if (listener->swallowed.contains(vk)) return 1;
                    if (listener->queueBinding(listener->keyboardBindings,vk)) {
                        listener->swallowed.insert(vk);
                        return 1;
                    }
                }
            }
        }
        return CallNextHookEx(nullptr,code,message,data);
    }

    bool queueBinding(const QList<Binding> &bindings,UINT key) {
        const ApologyHotkey pressed{key,modsDown()};
        for (const auto &binding : bindings) {
            if (!(binding.keys==pressed)) continue;
            const auto generation=bindingGeneration;
            QMetaObject::invokeMethod(this,[this,binding,generation] {
                if (generation==bindingGeneration && eligible(gameWindow)) apply(binding);
            },Qt::QueuedConnection);
            return true;
        }
        return false;
    }

    static INPUT keyInput(UINT key,bool up,bool unicode=false) {
        INPUT event{};
        event.type=INPUT_KEYBOARD;
        event.ki.dwExtraInfo=ownInput;
        if (unicode) event.ki.wScan=WORD(key);
        else event.ki.wVk=WORD(key);
        event.ki.dwFlags=(up?KEYEVENTF_KEYUP:0) |
            (unicode?KEYEVENTF_UNICODE:(((key>=VK_PRIOR && key<=VK_DOWN) || key==VK_INSERT || key==VK_DELETE) ? KEYEVENTF_EXTENDEDKEY : 0));
        return event;
    }

    static bool emitKey(UINT key,bool up,bool ctrl) {
        INPUT inputs[2]{};
        UINT count=0;
        if (!up && ctrl) inputs[count++]=keyInput(VK_CONTROL,false);
        inputs[count++]=keyInput(key,up);
        if (up && ctrl) inputs[count++]=keyInput(VK_CONTROL,true);
        return SendInput(count,inputs,sizeof(INPUT))==count;
    }

    bool releaseKey() {
        if (!heldKey) return true;
        const bool sent=emitKey(heldKey,true,heldCtrl);
        heldKey=0;
        heldCtrl=false;
        return sent;
    }

    void cancelSend() {
        timer.stop();
        releaseKey();
        repeatProfile=-1;
        sending=false;
        chatSteps.clear();
        pendingState={};
    }

    void failSend(const QString &reason) {
        cancelSend();
        lastAction=reason;
    }

    void advance() {
        if (!eligible(gameWindow)) {
            failSend(QStringLiteral("Отправка остановлена после смены окна."));
            return;
        }

        switch (phase) {
        case Phase::ReleaseTrigger:
            if (modsDown() || (waitForKey && (down(waitForKey) || swallowed.contains(waitForKey)))) {
                if (releaseWait.elapsed()<1500) {timer.start(10); return;}
                failSend(QStringLiteral("Отпусти клавишу бинда и повтори."));
                return;
            }
            phase=Phase::Next;
            break;
        case Phase::ReleaseKey:
            if (!releaseKey()) {
                failSend(QStringLiteral("Не удалось отпустить клавишу чата."));
                return;
            }
            phase=Phase::Next;
            timer.start(stepDelay);
            return;
        case Phase::Repeat:
            if (repeatProfile>=0 && !startPhrase(repeatProfile,{})) cancelSend();
            return;
        case Phase::Next:
            break;
        }

        if (chatSteps.isEmpty()) {
            sending=false;
            if (writeState(pendingFile,pendingState))
                lastAction=QStringLiteral("Команда отправки выполнена · %1").arg(chatProfile);
            pendingState={};
            if (repeatProfile>=0) {
                phase=Phase::Repeat;
                const int spread=options.repeatMax-options.repeatMin+1;
                timer.start(options.repeatMin+QRandomGenerator::global()->bounded(spread));
            }
            return;
        }
        const auto step=chatSteps.takeFirst();
        if (step.text && options.typeText) {
            QList<INPUT> inputs;
            inputs.reserve(chatPhrase.size()*2);
            for (const auto ch : chatPhrase) {
                inputs.append(keyInput(ch.unicode(),false,true));
                inputs.append(keyInput(ch.unicode(),true,true));
            }
            const UINT count=UINT(inputs.size());
            if (SendInput(count,inputs.data(),sizeof(INPUT))!=count) {
                failSend(QStringLiteral("Windows не передала текст."));
                return;
            }
            timer.start(step.delay);
            return;
        }
        if (step.text) QApplication::clipboard()->setText(chatPhrase);
        heldKey=step.key;
        heldCtrl=step.text;
        if (!emitKey(heldKey,false,heldCtrl)) {
            failSend(QStringLiteral("Windows не передала нажатие."));
            return;
        }
        stepDelay=step.delay;
        phase=Phase::ReleaseKey;
        timer.start(options.hold);
    }

    void schedulePhrase(const Profile &profile,const QString &phrase,ApologyHotkey trigger) {
        chatSteps.clear();
        const auto append=[this](const QString &key,int delay) {
            if (const UINT vk=ApologyHotkey::virtualKey(key)) chatSteps.append({vk,false,delay});
        };
        append(options.chat[0],options.delay[0]);
        append(profile.extraKey,options.delay[0]);
        append(options.chat[1],options.delay[1]);
        append(options.chat[2],options.delay[2]);
        chatSteps.append({'V',true,options.delay[3]});
        append(options.chat[3],options.delay[4]);
        append(options.chat[4],0);

        chatPhrase=phrase;
        chatProfile=profile.name;
        sending=true;
        waitForKey=trigger.key;
        releaseWait.start();
        phase=Phase::ReleaseTrigger;
        timer.start(0);
    }

    void apply(const Binding &binding) {
        switch (binding.action) {
        case Action::Stop:
            cancelSend();
            if (!setEnabled(false)) lastAction=QStringLiteral("Не удалось выключить Toolza.");
            else lastAction=QStringLiteral("Toolza выключена биндом.");
            return;
        case Action::Reset: {
            const auto &profile=options.profiles[binding.profile];
            if (sending && pendingFile==statePath(profile)) cancelSend();
            if (writeState(statePath(profile),QJsonObject{{"order",orderName(profile)}}))
                lastAction=QStringLiteral("Порядок сброшен · %1").arg(profile.name);
            return;
        }
        case Action::Repeat: {
            const bool stop=repeatProfile==binding.profile;
            cancelSend();
            if (stop) {
                lastAction=QStringLiteral("Повтор выключен.");
            } else {
                repeatProfile=binding.profile;
                if (!startPhrase(binding.profile,binding.keys)) cancelSend();
            }
            return;
        }
        case Action::Once:
            if (!sending && repeatProfile<0) startPhrase(binding.profile,binding.keys);
            return;
        }
    }

    static QString orderName(const Profile &profile) { return profile.sequential ? "sequential" : "random"; }

    bool writeState(const QString &path,const QJsonObject &data) {
        const auto bytes=QJsonDocument(data).toJson(QJsonDocument::Compact);
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit()) return true;
        lastAction=QStringLiteral("Не удалось сохранить позицию набора.");
        return false;
    }

    bool startPhrase(qsizetype index,ApologyHotkey trigger) {
        const auto &profile=options.profiles[index];
        const auto order=orderName(profile);
        const auto stateFile=statePath(profile);
        auto state=readJson(stateFile).object();
        if (state.value("order").toString()!=order) state={};

        int position=qMax(0,state.value("pos").toInt());
        QString last=state.value("last").toString();
        QSet<QString> used;
        for (const auto &entry : state.value("used").toArray())
            if (entry.isString()) used.insert(entry.toString());

        const auto data=readJson(profile.file);
        const auto phrases=data.isArray() ? data.array() : data.object().value("phrases").toArray();
        QStringList available;
        for (const auto &item : phrases) {
            const auto phrase=item.toString().trimmed();
            if (!phrase.isEmpty()) available.append(phrase);
        }
        available.removeDuplicates();
        if (available.isEmpty()) {
            lastAction=QStringLiteral("В наборе «%1» нет доступных фраз.").arg(profile.name);
            return false;
        }
        if (profile.sequential) {
            position%=int(available.size());
            last=available[position];
            position=(position+1)%int(available.size());
        } else {
            QStringList remaining;
            for (const auto &phrase : available)
                if (!used.contains(phrase)) remaining.append(phrase);
            if (remaining.isEmpty()) {
                used.clear();
                remaining=available;
                if (remaining.size()>1) remaining.removeAll(last);
            }
            last=remaining[QRandomGenerator::global()->bounded(int(remaining.size()))];
            used.insert(last);
        }

        QJsonArray usedJson;
        for (const auto &phrase : used) usedJson.append(phrase);
        pendingFile=stateFile;
        pendingState=QJsonObject{{"order",order},{"used",usedJson},
            {"pos",position},{"last",last}};
        schedulePhrase(profile,last.simplified(),trigger);
        return true;
    }

    Options options;
    QString sourceRoot;
    QList<Binding> keyboardBindings,mouseBindings;
    QSet<UINT> swallowed;
    inline static QuickPhrases *listener=nullptr;
    HHOOK mouseHook=nullptr,keyboardHook=nullptr;
    QTimer timer;
    QElapsedTimer releaseWait;
    QList<ChatStep> chatSteps;
    QJsonObject pendingState;
    QString chatPhrase,chatProfile,pendingFile;
    Phase phase=Phase::Next;
    UINT heldKey=0,waitForKey=0;
    int stepDelay=0;
    qsizetype repeatProfile=-1;
    bool heldCtrl=false,sending=false;
    HWND gameWindow=nullptr;
    quint64 bindingGeneration=0;
    bool enabled=false,stockRepeat=false;
    QString hotkeyProblem,lastAction;
};
