#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QTimer>
#include <QTemporaryDir>
#include <QEventLoop>
#include <QPointer>
#include <cstdio>
#include <windows.h>
static HWND active=reinterpret_cast<HWND>(1);
static HWND fakeForeground() {return active;}
static SHORT fakeKeyState(int) {return 0;}
static QList<INPUT> sent;
static UINT fakeInput(UINT count,LPINPUT input,int) {
    for (UINT i=0;i<count;++i) sent.append(input[i]);
    return count;
}
#include "../src/crosshair.h"
#define SendInput fakeInput
#define GetForegroundWindow fakeForeground
#define GetAsyncKeyState fakeKeyState
#define private public
#include "../src/quickphrases.h"
#undef private

static void waitFor(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms,&loop,&QEventLoop::quit);
    loop.exec();
}

static int phrases() {
    QTemporaryDir fixture;
    const auto file=fixture.filePath("phrases.json");
    QFile bank(file);
    if (!bank.open(QIODevice::WriteOnly) || bank.write("[\"fixture one\",\"fixture two\"]")<0) return 10;
    bank.close();
    QuickPhrases tool;
    if (tool.options.profiles.size()<2) return 11;
    tool.sourceRoot=fixture.path();
    tool.options.profiles.clear();
    tool.options.profiles.append({"Fixture",file,"Mouse5","Mouse4","Mouse3","",true});
    tool.options.window.clear();
    tool.options.chat={"Enter","U","","Enter","J"};
    tool.options.delay={8,6,0,6,6};
    tool.options.hold=10;
    tool.options.repeatMin=tool.options.repeatMax=60;
    tool.gameWindow=active;
    using Action=QuickPhrases::Action;
    tool.apply({{VK_XBUTTON2,0},0,Action::Once});
    waitFor(160);
    if (tool.sending || sent.size()!=12 || sent[0].ki.wVk!=VK_RETURN || sent[2].ki.wVk!='U' ||
        sent[4].ki.wVk!=VK_CONTROL || sent[5].ki.wVk!='V' || sent[8].ki.wVk!=VK_RETURN ||
        sent[10].ki.wVk!='J' || !(sent[11].ki.dwFlags&KEYEVENTF_KEYUP)) return 12;
    if (tool.readJson(file+".state").object().value("last").toString()!="fixture one") return 13;
    sent.clear();
    tool.apply({{VK_XBUTTON1,0},0,Action::Repeat});
    waitFor(215);
    if (sent.size()<12 || tool.repeatProfile!=0) return 14;
    tool.apply({{VK_XBUTTON1,0},0,Action::Repeat});
    const auto count=sent.size();
    waitFor(125);
    if (sent.size()!=count || tool.repeatProfile!=-1) return 15;

    tool.apply({{VK_XBUTTON2,0},0,Action::Once});
    waitFor(2);
    active=nullptr;
    tool.setGameWindow(nullptr);
    const auto released=sent.size();
    waitFor(100);
    if (tool.heldKey || tool.sending || sent.size()!=released) return 16;

    QWidget parent;
    auto *pane=tool.createPane(&parent,[] {return QKeySequence(Qt::Key_F6);},[](bool) {});
    const auto *tabs=pane->findChild<QTabWidget *>("QuickPhraseOptions");
    auto *save=pane->findChild<QPushButton *>("QuickPhraseSave");
    if (!tabs || tabs->count()!=2 || !save || pane->findChildren<QSpinBox *>().size()!=8) return 17;
    auto numbers=pane->findChildren<QSpinBox *>();
    numbers.first()->setValue(133);
    save->click();
    const QSettings settings(profileFile(),QSettings::IniFormat);
    const auto json=QJsonDocument::fromJson(settings.value("toolza/options").toByteArray()).object();
    if (json.value("delays_ms").toObject().value("after_open").toInt()!=133) return 18;
    numbers.first()->setValue(134);
    if (tool.options.delay[0]!=133) return 19;
    const auto equalsKey=ApologyHotkey::parse("Ctrl+=");
    if (!(equalsKey==ApologyHotkey{VK_OEM_PLUS,MOD_CONTROL})) return 20;
    QPushButton *bind=nullptr;
    for (auto *button : tabs->findChildren<QPushButton *>())
        if (button->text()=="Mouse5") bind=button;
    if (!bind) return 21;
    bind->click();
    QKeyEvent event(QEvent::KeyPress,Qt::Key_K,Qt::AltModifier,0,'K',0);
    QApplication::sendEvent(bind,&event);
    if (bind->text()!="Alt+K") {fprintf(stderr,"captured %s (vk %u)\n",qPrintable(bind->text()),event.nativeVirtualKey());return 22;}
    return 0;
}

int main(int argc,char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    const QSettings settings(profileFile(),QSettings::IniFormat);
    const auto backup=settings.value("toolza/options");
    const int result=phrases();
    QSettings restore(profileFile(),QSettings::IniFormat);
    if (backup.isValid()) restore.setValue("toolza/options",backup);
    else restore.remove("toolza/options");
    restore.sync();
    fprintf(stderr,"Toolza options, capture, send, repeat/stop and focus test: %d\n",result);
    return result;
}
