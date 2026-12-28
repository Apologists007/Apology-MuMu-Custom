#pragma once

#include "sounds_audio.h"
#include <QCheckBox>
#include "gothic_style.h"
#include <QComboBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QPointer>
#include <QHideEvent>
#include <QFont>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QMetaObject>
#include <QVBoxLayout>

namespace apology_sounds {
struct Settings {
    bool enabled=false;
    QString pack;
    int volume=70;
    unsigned buttons=31;
};
inline Settings defaults(Device d) {return {false,defaultPack(d),70,31};}
inline QString prefix(Device d) {return "sounds/"+deviceDirectory(d)+"/";}
inline Settings readSettings(QSettings &settings,Device d) {
    auto result=defaults(d);
    const auto base=prefix(d);
    result.enabled=settings.value(base+"enabled",false).toBool();
    result.pack=settings.value(base+"pack",result.pack).toString();
    if (!validPackId(result.pack)) result.pack=defaultPack(d);
    result.volume=qBound(0,settings.value(base+"volume",70).toInt(),100);
    result.buttons=settings.value(base+"buttons",31).toUInt()&31u;
    return result;
}
inline void writeSettings(QSettings &settings,Device d,const Settings &value) {
    const auto base=prefix(d);
    settings.setValue(base+"enabled",value.enabled);
    settings.setValue(base+"pack",value.pack);
    settings.setValue(base+"volume",value.volume);
    if (d==Device::Mouse) settings.setValue(base+"buttons",value.buttons);
    settings.sync();
}

class Controller final : public QObject {
public:
    explicit Controller(const QString &file,bool allowed=true)
        : settings(file,QSettings::IniFormat),root(QFileInfo(file).absolutePath()+"/sounds"),
          options{readSettings(settings,Device::Keyboard),readSettings(settings,Device::Mouse)},licensed(allowed) {
        reload();
    }
    ~Controller() override {shutdown();}
    void setLicensed(bool allowed) {
        if (licensed==allowed) return;
        licensed=allowed;
        stopPreview();
        reload();
    }
    void shutdown() {
        shuttingDown=true;
        stopPreview();
        detachHooks();
        audio.reset();
        context=nullptr;
    }
    void setStatusListener(std::function<void(Device,const QString &)> listener) {statusListener=std::move(listener);}
    const Settings &get(Device d) const {return options[unsigned(d)];}
    QList<PackEntry> catalog(Device d) const {return listPacks(root,d);}
    QString status(Device d) const {
        if (!errors[unsigned(d)].isEmpty()) return errors[unsigned(d)];
        if (!get(d).enabled) return QStringLiteral("Выключено");
        if (!audio || !audio->has(d)) return QStringLiteral("Набор недоступен.");
        if (audio->state()==AudioWorker::Status::Failed) return QStringLiteral("XAudio2 недоступен. Проверь звуковое устройство.");
        if (audio->state()==AudioWorker::Status::Starting) return QStringLiteral("Подключение аудио…");
        return QStringLiteral("Готово · звуки только в игре");
    }
    void set(Device d,Settings value) {
        if (!validPackId(value.pack)) value.pack=defaultPack(d);
        value.volume=qBound(0,value.volume,100);
        value.buttons&=31u;
        auto &old=options[unsigned(d)];
        const bool rebuild=old.enabled!=value.enabled || old.pack!=value.pack;
        const bool maskChanged=old.buttons!=value.buttons;
        old=std::move(value);
        writeSettings(settings,d,old);
        if (rebuild) {stopPreview(); reload();}
        else if (maskChanged && d==Device::Mouse) {detachHooks(); attachHooks();}
    }
    QString import(Device d,const QString &source,QString &error) {
        auto id=importPack(root,source,d,error);
        if (!id.isEmpty()) {
            auto value=get(d);
            value.pack=id;
            set(d,value);
        }
        return id;
    }
    // Preview deliberately works while the simulator is disabled; it has
    // its own short-lived audio engine and never installs any input hooks.
    QString preview(Device d) {
        if (!licensed) return QStringLiteral("Лицензия не включает Apology Sounds.");
        stopPreview();
        QString error;
        auto pack=loadPack(packPath(d,get(d).pack),d,error);
        if (!pack) return error;
        if (!get(d).volume) return QStringLiteral("Громкость 0%.");
        const auto category=d==Device::Keyboard ? Category::Space : Category::Left;
        std::unique_ptr<Pack> keyboard,mouse;
        if (d==Device::Keyboard) keyboard=std::move(pack);
        else mouse=std::move(pack);
        const unsigned generation=previewGeneration;
        previewAudio=std::make_unique<AudioWorker>(std::move(keyboard),std::move(mouse),
            unsigned(get(d).volume),category,[this,d,generation](AudioWorker::Status state) {
                if (state!=AudioWorker::Status::Finished && state!=AudioWorker::Status::Failed) return;
                QMetaObject::invokeMethod(this,[this,d,generation,state] {
                    if (shuttingDown || generation!=previewGeneration) return;
                    stopPreview();
                    if (statusListener) statusListener(d,state==AudioWorker::Status::Failed
                        ? QStringLiteral("XAudio2: прослушивание не удалось.") : status(d));
                },Qt::QueuedConnection);
            });
        if (previewAudio->state()==AudioWorker::Status::Failed) {
            stopPreview(); return QStringLiteral("Не удалось запустить прослушивание.");
        }
        return QStringLiteral("Прослушивание: нажатие / отпускание.");
    }
    void stopPreview() {
        ++previewGeneration;
        previewAudio.reset();
    }
    bool wantsGameContext() const {return !shuttingDown && audio && audio->state()!=AudioWorker::Status::Failed;}
    void setGameWindow(HWND window) {
        if (shuttingDown) return;
        // Main game only (no other owned/process windows, no modal or F6).
        if (window && (GetForegroundWindow()!=window || !IsWindowVisible(window) || IsIconic(window))) window=nullptr;
        if (window==context && !focusInvalidated) return;
        detachHooks();
        context=window;
        focusInvalidated=false;
        attachHooks();
    }
    void foregroundChanged(HWND newForeground) {
        if (context && newForeground!=context) setGameWindow(nullptr);
    }
private:
    bool licensed;
    QString packPath(Device d,const QString &id) const {
        const QString external=QDir(QDir(root).filePath(deviceDirectory(d))).filePath(id);
        // A local directory of the same ID intentionally overrides a bundled
        // pack. Broken overrides are reported rather than silently ignored.
        const auto deviceRoot=QDir(root).filePath(deviceDirectory(d));
        if (!isLinked(QFileInfo(root)) && !isLinked(QFileInfo(deviceRoot)) &&
            (QFileInfo::exists(external) || isLinked(QFileInfo(external)))) return external;
        return QStringLiteral(":/apology/sounds/")+deviceDirectory(d)+"/"+id;
    }
    void reload() {
        const unsigned generation=++audioGeneration;
        detachHooks();
        audio.reset();
        errors={};
        if (shuttingDown || !licensed) return;
        std::array<std::unique_ptr<Pack>,2> packs;
        for (unsigned i=0;i<2;++i) {
            const auto d=Device(i);
            const auto &value=get(d);
            if (value.enabled) packs[i]=loadPack(packPath(d,value.pack),d,errors[i]);
        }
        if (packs[0] || packs[1]) audio=std::make_unique<AudioWorker>(std::move(packs[0]),std::move(packs[1]),
            0,Category::Normal,[this,generation](AudioWorker::Status state) {
                QMetaObject::invokeMethod(this,[this,generation,state] {
                    if (shuttingDown || generation!=audioGeneration) return;
                    if (state==AudioWorker::Status::Failed) detachHooks();
                    if (statusListener) for (unsigned i=0;i<2;++i)
                        statusListener(Device(i),status(Device(i)));
                },Qt::QueuedConnection);
            });
        attachHooks();
    }
    void detachHooks() {
        if (keyboardHook) UnhookWindowsHookEx(keyboardHook);
        if (mouseHook) UnhookWindowsHookEx(mouseHook);
        keyboardHook=mouseHook=nullptr;
        if (listener==this) listener=nullptr;
        keyboardHeld.clear();
        mouseHeld.clear();
        if (audio) audio->cancel();
    }
    static HHOOK install(int type,HOOKPROC callback) {
        HMODULE module=nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(callback),&module)) return nullptr;
        return SetWindowsHookExW(type,callback,module,0);
    }
    void attachHooks() {
        if (!context || !audio || audio->state()==AudioWorker::Status::Failed || GetForegroundWindow()!=context) return;
        focusInvalidated=false;
        if (listener && listener!=this) return;
        listener=this;
        // One snapshot on attachment, not polling: a key/button already down
        // on refocus stays silent through autorepeat and its first release.
        if (audio->has(Device::Keyboard)) {
            errors[0].clear();
            keyboardHook=install(WH_KEYBOARD_LL,keyboardProc);
            if (!keyboardHook) errors[0]=QStringLiteral("Windows не подключила обработчик клавиатуры.");
            else for (unsigned vk=8;vk<255;++vk)
                if (GetAsyncKeyState(int(vk))&0x8000) keyboardHeld.suppress(vk);
        }
        if (audio->has(Device::Mouse) && get(Device::Mouse).buttons) {
            constexpr UINT buttons[]{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2};
            errors[1].clear();
            mouseHook=install(WH_MOUSE_LL,mouseProc);
            if (!mouseHook) errors[1]=QStringLiteral("Windows не подключила обработчик мыши.");
            else for (unsigned i=0;i<5;++i) if (GetAsyncKeyState(buttons[i])&0x8000) mouseHeld.suppress(i);
        }
        if (!keyboardHook && !mouseHook) listener=nullptr;
    }
    bool eligible() {
        if (!focusInvalidated && context && GetForegroundWindow()==context && !IsIconic(context)) return true;
        if (focusInvalidated) return false;
        focusInvalidated=true;
        // Out-of-context event may reach us after the first physical edge.
        // Never play it or retain transient key state from the old context.
        keyboardHeld.clear();
        mouseHeld.clear();
        if (audio) audio->cancel();
        return false;
    }
    static Category keyCategory(UINT vk) {
        switch (vk) {
        case VK_SPACE: return Category::Space;
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return Category::Shift;
        case VK_RETURN: return Category::Enter;
        case VK_BACK: return Category::Backspace;
        default: return Category::Normal;
        }
    }
    static LRESULT CALLBACK keyboardProc(int code,WPARAM message,LPARAM data) {
        if (code==HC_ACTION && listener && data &&
            (message==WM_KEYDOWN || message==WM_SYSKEYDOWN || message==WM_KEYUP || message==WM_SYSKEYUP)) {
            const auto *event=reinterpret_cast<const KBDLLHOOKSTRUCT *>(data);
            auto &self=*listener;
            if (!(event->flags&LLKHF_INJECTED) && self.eligible()) {
                const bool down=message==WM_KEYDOWN || message==WM_SYSKEYDOWN;
                if (self.keyboardHeld.transition(event->vkCode,down))
                    self.audio->play(keyCategory(event->vkCode),down ? Edge::Down : Edge::Up,
                                     unsigned(self.get(Device::Keyboard).volume));
            }
        }
        return CallNextHookEx(nullptr,code,message,data);
    }
    static LRESULT CALLBACK mouseProc(int code,WPARAM message,LPARAM data) {
        if (code==HC_ACTION && listener && data) {
            // Mouse motion and wheel are not sound events and do not even
            // query foreground or touch the audio queue.
            unsigned index=5;
            bool down=false;
            const auto *event=reinterpret_cast<const MSLLHOOKSTRUCT *>(data);
            switch (message) {
            case WM_LBUTTONDOWN: case WM_LBUTTONUP: index=0; down=message==WM_LBUTTONDOWN; break;
            case WM_RBUTTONDOWN: case WM_RBUTTONUP: index=1; down=message==WM_RBUTTONDOWN; break;
            case WM_MBUTTONDOWN: case WM_MBUTTONUP: index=2; down=message==WM_MBUTTONDOWN; break;
            case WM_XBUTTONDOWN: case WM_XBUTTONUP:
                index=HIWORD(event->mouseData)==XBUTTON1 ? 3 : 4; down=message==WM_XBUTTONDOWN; break;
            }
            auto &self=*listener;
            if (index<5 && !(event->flags&LLMHF_INJECTED) && self.eligible() &&
                self.mouseHeld.transition(index,down) && (self.get(Device::Mouse).buttons&(1u<<index))) {
                self.audio->play(Category(5+index),down ? Edge::Down : Edge::Up,unsigned(self.get(Device::Mouse).volume));
            }
        }
        return CallNextHookEx(nullptr,code,message,data);
    }
    QSettings settings;
    const QString root;
    std::array<Settings,2> options;
    std::array<QString,2> errors;
    std::unique_ptr<AudioWorker> audio,previewAudio;
    HWND context=nullptr;
    HHOOK keyboardHook=nullptr,mouseHook=nullptr;
    HeldKeys keyboardHeld,mouseHeld;
    bool shuttingDown=false,focusInvalidated=false;
    unsigned previewGeneration=0,audioGeneration=0;
    std::function<void(Device,const QString &)> statusListener;
    inline static Controller *listener=nullptr;
};

class Pane final : public QScrollArea {
public:
    Pane(QWidget *parent,Controller &controller,std::function<void(bool)> modal={})
        : QScrollArea(parent),controller(&controller),modalState(std::move(modal)) {
        setObjectName("QuickSoundsScroll");
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        viewport()->setObjectName("QuickSoundsViewport");
        setStyleSheet("QScrollArea#QuickSoundsScroll, QWidget#QuickSoundsViewport, QWidget#QuickSounds {background:transparent;}");
        auto *body=new QWidget(this);
        body->setObjectName("QuickSounds");
        auto *layout=new QVBoxLayout(body);
        layout->setContentsMargins(12,10,12,8);
        layout->setSpacing(8);
        addSection(body,layout,Device::Keyboard,QStringLiteral("Клавиатура"));
        layout->addWidget(gothic::separator(body));
        addSection(body,layout,Device::Mouse,QStringLiteral("Мышь"));
        layout->addStretch();
        setWidget(body);
        controller.setStatusListener([guard=QPointer<Pane>(this)](Device d,const QString &message) {
            if (guard) guard->controls[unsigned(d)].status->setText(message);
        });
    }
protected:
    void hideEvent(QHideEvent *event) override {
        if (controller) controller->stopPreview();
        QScrollArea::hideEvent(event);
    }
private:
    struct Controls {
        QCheckBox *enabled=nullptr;
        QComboBox *pack=nullptr;
        QSlider *volume=nullptr;
        QLabel *number=nullptr,*status=nullptr;
        std::array<QCheckBox *,5> buttons{};
    };
    void refresh(Device d) {
        auto &c=controls[unsigned(d)];
        const auto value=controller->get(d);
        const QSignalBlocker blockEnabled(c.enabled),blockPack(c.pack),blockVolume(c.volume);
        c.enabled->setChecked(value.enabled);
        c.pack->clear();
        for (const auto &entry:controller->catalog(d)) c.pack->addItem(entry.name,entry.id);
        if (c.pack->findData(value.pack)<0) c.pack->addItem(QStringLiteral("%1 (недоступен)").arg(value.pack),value.pack);
        c.pack->setCurrentIndex(c.pack->findData(value.pack));
        c.volume->setValue(value.volume);
        c.number->setText(QStringLiteral("%1%").arg(value.volume));
        if (d==Device::Mouse) for (unsigned i=0;i<5;++i) {
            const QSignalBlocker block(c.buttons[i]);
            c.buttons[i]->setChecked(bool(value.buttons&(1u<<i)));
        }
        c.status->setText(controller->status(d));
    }
    void refreshStatus(Device d) {
        auto *status=controls[unsigned(d)].status;
        status->setText(controller->status(d));
    }
    void addSection(QWidget *body,QVBoxLayout *layout,Device d,const QString &title) {
        auto &c=controls[unsigned(d)];
        auto *heading=new QHBoxLayout;
        auto *label=new QLabel(title,body);
        label->setProperty("apologyHeading", true);
        heading->addWidget(label);
        heading->addStretch();
        c.enabled=new QCheckBox(QStringLiteral("Включить"),body);
        c.enabled->setProperty("apologySwitch", true);
        c.enabled->setObjectName(d==Device::Keyboard ? "SoundsKeyboardEnabled" : "SoundsMouseEnabled");
        heading->addWidget(c.enabled);
        layout->addLayout(heading);
        auto *grid=new QGridLayout;
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(6);
        grid->addWidget(new QLabel(QStringLiteral("Набор"),body),0,0);
        c.pack=new QComboBox(body);
        c.pack->setObjectName(d==Device::Keyboard ? "SoundsKeyboardPack" : "SoundsMousePack");
        grid->addWidget(c.pack,0,1,1,2);
        auto *previewButton=new QPushButton(QStringLiteral("Прослушать"),body);
        previewButton->setAutoDefault(false);
        grid->addWidget(previewButton,0,3);
        grid->addWidget(new QLabel(QStringLiteral("Громкость"),body),1,0);
        c.volume=new QSlider(Qt::Horizontal,body);
        c.volume->setRange(0,100);
        c.volume->setObjectName(d==Device::Keyboard ? "SoundsKeyboardVolume" : "SoundsMouseVolume");
        grid->addWidget(c.volume,1,1);
        c.number=new QLabel(body);
        c.number->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        c.number->setMinimumWidth(44);
        grid->addWidget(c.number,1,2);
        auto *importButton=new QPushButton(QStringLiteral("Импорт…"),body);
        importButton->setAutoDefault(false);
        grid->addWidget(importButton,1,3);
        grid->setColumnStretch(1,1);
        layout->addLayout(grid);
        if (d==Device::Mouse) {
            auto *buttons=new QHBoxLayout;
            const QString names[]{QStringLiteral("ЛКМ"),QStringLiteral("ПКМ"),QStringLiteral("СКМ"),"X1","X2"};
            for (unsigned i=0;i<5;++i) {
                c.buttons[i]=new QCheckBox(names[i],body);
                c.buttons[i]->setObjectName(QStringLiteral("SoundsMouseButton%1").arg(i));
                buttons->addWidget(c.buttons[i]);
                connect(c.buttons[i],&QCheckBox::toggled,this,[this,i](bool checked) {
                    auto value=controller->get(Device::Mouse);
                    if (checked) value.buttons|=1u<<i;
                    else value.buttons&=~(1u<<i);
                    controller->set(Device::Mouse,value);
                    refreshStatus(Device::Mouse);
                });
            }
            buttons->addStretch();
            layout->addLayout(buttons);
        }
        auto *bottom=new QHBoxLayout;
        c.status=new QLabel(body);
        c.status->setObjectName(d==Device::Keyboard ? "SoundsKeyboardStatus" : "SoundsMouseStatus");
        c.status->setWordWrap(true);
        c.status->setTextFormat(Qt::PlainText);
        bottom->addWidget(c.status,1);
        auto *reset=new QPushButton(QStringLiteral("Сбросить"),body);
        reset->setAutoDefault(false);
        bottom->addWidget(reset);
        layout->addLayout(bottom);
        connect(c.enabled,&QCheckBox::toggled,this,[this,d](bool checked) {
            auto value=controller->get(d); value.enabled=checked;
            controller->set(d,value);
            refreshStatus(d);
        });
        connect(c.pack,&QComboBox::currentIndexChanged,this,[this,d](int index) {
            if (index<0) return;
            auto value=controller->get(d); value.pack=controls[unsigned(d)].pack->itemData(index).toString();
            controller->set(d,value);
            refreshStatus(d);
        });
        connect(c.volume,&QSlider::valueChanged,this,[this,d](int volume) {
            auto value=controller->get(d); value.volume=volume;
            controller->set(d,value);
            controls[unsigned(d)].number->setText(QStringLiteral("%1%").arg(volume));
        });
        connect(previewButton,&QPushButton::clicked,this,[this,d] {
            controls[unsigned(d)].status->setText(controller->preview(d));
        });
        connect(importButton,&QPushButton::clicked,this,[this,d] {
            controller->stopPreview();
            if (modalState) modalState(true);
            const auto source=QFileDialog::getExistingDirectory(this,QStringLiteral("Выбери папку звукового набора"),
                QString(),QFileDialog::ShowDirsOnly|QFileDialog::DontUseNativeDialog);
            if (modalState) modalState(false);
            if (source.isEmpty() || !controller) return;
            QString error;
            if (controller->import(d,source,error).isEmpty()) controls[unsigned(d)].status->setText(error);
            else refresh(d);
        });
        connect(reset,&QPushButton::clicked,this,[this,d] {
            controller->stopPreview();
            controller->set(d,defaults(d)); refresh(d);
        });
        refresh(d);
    }
    QPointer<Controller> controller;
    std::function<void(bool)> modalState;
    std::array<Controls,2> controls;
};
} // namespace apology_sounds
