#pragma once

#include <QCheckBox>
#include <QCryptographicHash>
#include <QComboBox>
#include <QDesktopServices>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFormLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <functional>
#include "gothic_style.h"
#include "apology_capture_digest.h"

namespace apology_capture {

class Controller final : public QObject {
public:
    Controller() : settings(QFileInfo(profileFile()).absolutePath()+"/capture.ini", QSettings::IniFormat) {
        shortcut=QKeySequence::fromString(settings.value("bind","F9").toString(),QKeySequence::PortableText);
        fps=settings.value("fps",60).toInt();
        if (fps!=30 && fps!=60 && fps!=120) fps=60;
        resolution=settings.value("resolution",0).toInt();
        if (resolution!=720 && resolution!=1080) resolution=0;
        bitrate=qBound(1,settings.value("bitrate",20).toInt(),100);
        audio=settings.value("audio",false).toBool();
        folder=settings.value("folder").toString();
        if (folder.isEmpty()) folder=QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).filePath("Apology");

        process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags|=CREATE_NO_WINDOW;
        });
        connect(&process,&QProcess::started,this,[this] { releaseWorkerImage(); });
        connect(&process,&QProcess::readyReadStandardOutput,this,[this] {readWorker();});
        connect(&process,&QProcess::readyReadStandardError,this,[this] {
            diagnostic=(diagnostic+process.readAllStandardError()).right(2048);
        });
        connect(&process,&QProcess::finished,this,[this](int code,QProcess::ExitStatus status) {
            readWorker();
            diagnostic=(diagnostic+process.readAllStandardError()).right(2048);
            if (status==QProcess::CrashExit) message=emergency.isEmpty() ? tr("Процесс записи завершился аварийно.") : emergency;
            else if (code==13 && QFileInfo::exists(output))
                message=tr("Разрешение на запись истекло. Сохранено: %1").arg(QFileInfo(output).fileName());
            else if (code==0 || (code==10 && QFileInfo::exists(output)))
                message=(code==10 ? tr("Игровая область изменилась. Сохранено: %1") : tr("Сохранено: %1"))
                    .arg(QFileInfo(output).fileName());
            else message=errorText(code);
            reset();
        });
        connect(&process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
            if (error==QProcess::FailedToStart) {
                message=tr("Не удалось запустить Apology Capture.");
                diagnostic=process.errorString().toUtf8();
                reset();
            }
        });
        watchdog.setSingleShot(true);
        connect(&watchdog,&QTimer::timeout,this,[this] {
            emergency=state==Starting ? tr("Истекло время ожидания первого кадра.") :
                                        tr("Истекло время сохранения MP4.");
            if (state==Starting) stop();
            else if (process.state()!=QProcess::NotRunning) process.kill();
        });
        connect(&clock,&QTimer::timeout,this,[this] {refresh();});
    }

    ~Controller() override {shutdown(); releaseWorkerImage();}

    QKeySequence bind() const {return shortcut;}
    void normalizeBind(bool valid) {if (!valid) shortcut=QKeySequence(Qt::Key_F9);}

    void setLicensed(bool allowed) {
        licensed=allowed;
        if (!licensed) stop();
        refresh();
    }

    bool start(QWidget *main) {
        if (!licensed) return fail(tr("Лицензия не включает запись."));
        if (state!=Idle) return false;
        diagnostic.clear();
        HWND root=reinterpret_cast<HWND>(main->effectiveWinId());
        HWND canvas=nullptr;
        EnumChildWindows(root,[](HWND window,LPARAM param)->BOOL {
            wchar_t name[32]{};
            GetClassNameW(window,name,32);
            RECT rect{};
            if (_wcsicmp(name,L"EtherealCanvas") || !IsWindowVisible(window) ||
                !GetClientRect(window,&rect) || IsRectEmpty(&rect)) return TRUE;
            *reinterpret_cast<HWND *>(param)=window;
            return FALSE;
        },reinterpret_cast<LPARAM>(&canvas));
        if (!canvas) return fail(tr("Игровая область ещё не готова."));
        if (!QDir().mkpath(folder)) return fail(tr("Не удалось создать папку для записей."));
        const auto helper=QCoreApplication::applicationDirPath()+"/generic/ApologyCapture.exe";
        if (!QFileInfo::exists(helper)) return fail(tr("Не найден ApologyCapture.exe."));
        if (!verifyWorkerImage(helper)) return fail(tr("ApologyCapture.exe не соответствует этой сборке Apology."));

        const QString token=QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString eventName="Local\\ApologyCapture-"+token;
        stopEvent=CreateEventW(nullptr,TRUE,FALSE,reinterpret_cast<LPCWSTR>(eventName.utf16()));
        if (!stopEvent) {
            releaseWorkerImage();
            return fail(tr("Не удалось подготовить остановку записи."));
        }

        const QString stamp=QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss-zzz");
        output=QDir(folder).absoluteFilePath("Apology_"+stamp+".mp4");
        if (QFileInfo::exists(output) || QFileInfo::exists(output+".partial.mp4"))
            output=QDir(folder).absoluteFilePath("Apology_"+stamp+"_"+token.left(8)+".mp4");

        state=Starting;
        emergency.clear();
        workerOutput.clear();
        message=tr("Подготовка записи…");
        process.setProgram(helper);
        process.setArguments({QString::number(quintptr(root),16),QString::number(quintptr(canvas),16),
            QString::number(GetCurrentProcessId()),eventName,QString::number(fps),QString::number(resolution),
            QString::number(bitrate),audio ? "1" : "0",QDir::toNativeSeparators(output)});
        watchdog.start(45000);
        process.start();
        refresh();
        return true;
    }

    bool active() const {return state!=Idle;}
    void stop() {
        if (state==Idle || state==Stopping) return;
        state=Stopping;
        if (stopEvent) SetEvent(stopEvent);
        closeIndicator();
        clock.stop();
        watchdog.start(12000);
        message=tr("Сохранение MP4…");
        refresh();
    }
    void shutdown() {
        if (process.state()==QProcess::NotRunning) return;
        stop();
        if (!process.waitForFinished(12000)) {
            process.kill();
            process.waitForFinished(3000);
        }
    }
    void context(QWidget *main,bool visible) {
        game=main;
        showIndicator=visible;
        if (indicator) positionIndicator();
        else if (state==Recording && showIndicator) refresh();
    }

    QWidget *createPane(QWidget *parent, std::function<void()> toggle,
                        std::function<void(QWidget *)> editBind, std::function<void(bool)> modal) {
        auto *pane=new QWidget(parent);
        pane->setObjectName("QuickCapture");
        auto *body=new QVBoxLayout(pane);
        body->setContentsMargins(12,14,12,8);
        body->setSpacing(9);

        auto *controls=new QHBoxLayout;
        startButton=new QPushButton(pane);
        startButton->setObjectName("CaptureToggle");
        startButton->setProperty("accent", true);
        bindButton=new QPushButton(pane);
        bindButton->setObjectName("CaptureBind");
        bindButton->setToolTip(tr("Изменить бинд записи"));
        controls->addWidget(startButton);
        controls->addStretch();
        controls->addWidget(new QLabel(tr("Бинд записи"),pane));
        controls->addWidget(bindButton);
        body->addLayout(controls);
        connect(startButton,&QPushButton::clicked,pane,std::move(toggle));
        connect(bindButton,&QPushButton::clicked,pane,[pane,editBind=std::move(editBind)] {editBind(pane);});

        auto *form=new QFormLayout;
        auto *rate=new QComboBox(pane);
        rate->setObjectName("CaptureFps");
        for (int value : {30,60,120}) rate->addItem(QString::number(value),value);
        rate->setCurrentIndex(rate->findData(fps));
        auto *size=new QComboBox(pane);
        size->setObjectName("CaptureResolution");
        size->addItem(tr("Исходное"),0);
        size->addItem("1080p",1080);
        size->addItem("720p",720);
        size->setCurrentIndex(size->findData(resolution));
        size->setToolTip(tr("Масштабирование с сохранением пропорций"));
        auto *bits=new QSpinBox(pane);
        bits->setObjectName("CaptureBitrate");
        bits->setRange(1,100);
        bits->setSuffix(tr(" Мбит/с"));
        bits->setValue(bitrate);
        auto *sound=new QCheckBox(tr("Запись звука игры"),pane);
        sound->setObjectName("CaptureAudio");
        sound->setProperty("apologySwitch", true);
        sound->setChecked(audio);
        form->addRow(tr("FPS"),rate);
        form->addRow(tr("Разрешение"),size);
        form->addRow(tr("Битрейт"),bits);
        form->addRow(sound);
        body->addLayout(form);

        location=new QLabel(pane);
        location->setWordWrap(true);
        location->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->addWidget(location);
        auto *folders=new QHBoxLayout;
        auto *choose=new QPushButton(tr("Выбрать папку…"),pane);
        auto *open=new QPushButton(tr("Открыть папку с записями"),pane);
        choose->setObjectName("CaptureChooseFolder");
        open->setObjectName("CaptureOpenFolder");
        folders->addWidget(choose);
        folders->addWidget(open);
        folders->addStretch();
        body->addLayout(folders);

        statusLabel=new QLabel(pane);
        statusLabel->setObjectName("CaptureStatus");
        statusLabel->setWordWrap(true);
        body->addWidget(statusLabel);
        body->addStretch();
        options={rate,size,bits,sound,choose,bindButton.data()};
        connect(rate,&QComboBox::currentIndexChanged,pane,[this,rate](int) {
            save("fps",fps=rate->currentData().toInt());
        });
        connect(size,&QComboBox::currentIndexChanged,pane,[this,size](int) {
            save("resolution",resolution=size->currentData().toInt());
        });
        connect(bits,&QSpinBox::valueChanged,pane,[this](int value) {save("bitrate",bitrate=value);});
        connect(sound,&QCheckBox::toggled,pane,[this](bool value) {save("audio",audio=value);});
        connect(choose,&QPushButton::clicked,pane,[this,pane,modal=std::move(modal)] {
            modal(true);
            const QString initial=QDir(folder).exists() ? folder : QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
            const QString selected=QFileDialog::getExistingDirectory(pane,tr("Папка для записей"),initial,
                QFileDialog::ShowDirsOnly|QFileDialog::DontUseNativeDialog);
            if (!selected.isEmpty()) save("folder",folder=selected);
            modal(false);
            refresh();
        });
        connect(open,&QPushButton::clicked,pane,[this] {
            if (!QDir().mkpath(folder) || !QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
                fail(tr("Не удалось открыть папку записей."));
        });
        refresh();
        return pane;
    }

    void setBind(const QKeySequence &value) {
        shortcut=value;
        save("bind",value.toString(QKeySequence::PortableText));
        refresh();
    }

private:
    bool licensed=false;
    HANDLE workerImage=INVALID_HANDLE_VALUE;

    void releaseWorkerImage() {
        if (workerImage == INVALID_HANDLE_VALUE) return;
        CloseHandle(workerImage);
        workerImage=INVALID_HANDLE_VALUE;
    }

    bool verifyWorkerImage(const QString &path) {
        const auto native=QDir::toNativeSeparators(path);
        workerImage=CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),GENERIC_READ,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
        if (workerImage == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        if (GetFileSizeEx(workerImage,&size) && size.QuadPart == apologyCaptureBytes) {
            QCryptographicHash hash(QCryptographicHash::Sha256);
            char buffer[16384];
            DWORD count=0;
            while (ReadFile(workerImage,buffer,sizeof(buffer),&count,nullptr)) {
                if (!count) {
                    if (hash.result().toHex() == apologyCaptureSha256) return true;
                    break;
                }
                hash.addData(QByteArrayView(buffer,count));
            }
        }
        releaseWorkerImage();
        return false;
    }
    enum State { Idle, Starting, Recording, Stopping };

    void save(const QString &key,const QVariant &value) {
        settings.setValue(key,value);
        settings.sync();
        if (settings.status()!=QSettings::NoError) fail(tr("Не удалось сохранить настройки записи."));
    }
    bool fail(const QString &error) {
        message=error;
        refresh();
        return false;
    }
    QString errorText(int code) const {
        if (!emergency.isEmpty()) return emergency;
        switch (code) {
        case 3: return tr("Игровая область недоступна.");
        case 4: return tr("Windows не удалось начать захват игрового окна.");
        case 5: return tr("Не удалось создать файл записи.");
        case 6: return tr("Аппаратный H.264 недоступен с этими параметрами.");
        case 7: return tr("Не удалось открыть звук игры.");
        case 9: return tr("Запись остановлена до первого кадра.");
        case 10: return tr("Игровая область изменилась до первого кадра.");
        case 11: return tr("Кодировщик прервал запись.");
        case 13: return tr("Доступ к записи не подтверждён. Проверьте интернет и лицензию Apology, затем повторите запуск записи.");
        case 12: return tr("Не удалось завершить MP4. Проверьте папку записей.");
        default: return tr("Не удалось запустить запись.");
        }
    }
    void readWorker() {
        workerOutput+=process.readAllStandardOutput();
        for (qsizetype eol; (eol=workerOutput.indexOf('\n'))>=0;) {
            const QByteArray line=workerOutput.first(eol).trimmed();
            workerOutput.remove(0,eol+1);
            if (line=="RECORDING" && state==Starting) {
                state=Recording;
                watchdog.stop();
                elapsed.start();
                clock.start(1000);
                refresh();
            }
        }
    }
    QString recordTime() const {
        const qint64 seconds=elapsed.elapsed()/1000;
        return QStringLiteral("%1:%2:%3").arg(seconds/3600,2,10,QChar('0'))
            .arg((seconds/60)%60,2,10,QChar('0')).arg(seconds%60,2,10,QChar('0'));
    }
    void reset() {
        releaseWorkerImage();
        if (stopEvent) CloseHandle(stopEvent);
        stopEvent=nullptr;
        state=Idle;
        watchdog.stop();
        clock.stop();
        closeIndicator();
        refresh();
    }
    void closeIndicator() {
        if (indicator) delete indicator.data();
    }
    void positionIndicator() {
        if (!indicator) return;
        if (!game || !showIndicator || !game->isVisible() || game->isMinimized()) {
            indicator->hide();
            return;
        }
        indicator->adjustSize();
        indicator->move(game->mapToGlobal(QPoint(16,16)));
        indicator->show();
    }
    void refresh() {
        const QString text=state==Recording ? tr("● Запись  %1").arg(recordTime()) : message;
        if (statusLabel) {
            statusLabel->setText(text.isEmpty() ? tr("Готово к записи") : text);
            statusLabel->setToolTip(QString::fromUtf8(diagnostic));
        }
        if (startButton) {
            startButton->setText(state==Idle ? tr("Начать запись") : tr("Остановить запись"));
            startButton->setEnabled(state!=Stopping);
        }
        if (bindButton) bindButton->setText(shortcut.toString(QKeySequence::NativeText));
        if (location) location->setText(QDir::toNativeSeparators(folder));
        for (const auto &widget : options) if (widget) widget->setEnabled(state==Idle);
        if (state!=Recording) return;
        if (!indicator && game && showIndicator) {
            indicator=new QLabel(game,Qt::Tool|Qt::FramelessWindowHint|Qt::WindowTransparentForInput|
                Qt::WindowDoesNotAcceptFocus|Qt::WindowStaysOnTopHint);
            indicator->setAttribute(Qt::WA_ShowWithoutActivating);
            indicator->setAttribute(Qt::WA_TransparentForMouseEvents);
            indicator->setStyleSheet("QLabel { color:#ffb4b4; background:#231b22; padding:5px 9px;"
                                     " border:1px solid #8f3848; border-radius:0; }");
            SetWindowDisplayAffinity(reinterpret_cast<HWND>(indicator->winId()),WDA_EXCLUDEFROMCAPTURE);
        }
        if (indicator) {
            indicator->setText(text);
            positionIndicator();
        }
    }

    QSettings settings;
    QKeySequence shortcut;
    QProcess process;
    QTimer watchdog,clock;
    QElapsedTimer elapsed;
    QPointer<QWidget> game;
    QPointer<QLabel> location,statusLabel,indicator;
    QPointer<QPushButton> startButton,bindButton;
    QList<QPointer<QWidget>> options;
    HANDLE stopEvent=nullptr;
    State state=Idle;
    int fps, resolution, bitrate;
    bool audio,showIndicator=false;
    QString folder,output,message,emergency;
    QByteArray workerOutput,diagnostic;
};

} // namespace apology_capture

