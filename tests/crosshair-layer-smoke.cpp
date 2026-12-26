#include <QApplication>
#include <QTemporaryDir>
#include <cstdio>
#include "../src/crosshair_layer.h"

int main(int argc,char **argv) {
    // Keep the test window and synthetic game canvas on a private, inactive desktop.
    const auto name=QStringLiteral("ApologyReticleTest%1").arg(GetCurrentProcessId()).toStdWString();
    HDESK desk=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desk || !SetThreadDesktop(desk)) return 1;
    QApplication app(argc,argv);
    QTemporaryDir temp;
    if (!temp.isValid()) return 2;
    QWidget owner;
    owner.resize(820,640);
    owner.show();
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=DefWindowProcW;
    wc.lpszClassName=L"EtherealCanvas";
    if (!RegisterClassW(&wc)) return 3;
    const HWND canvas=CreateWindowW(wc.lpszClassName,L"",WS_CHILD|WS_VISIBLE,15,42,750,540,
                                   reinterpret_cast<HWND>(owner.winId()),nullptr,wc.hInstance,nullptr);
    if (!canvas) return 4;
    ShowWindow(reinterpret_cast<HWND>(owner.winId()),SW_SHOWNOACTIVATE);
    ShowWindow(canvas,SW_SHOWNOACTIVATE);
    reticle::Layer layer(temp.filePath("selection.ini"));
    bool cleared=false;
    layer.nativeOff=[&]{return cleared;};
    reticle::Style style;
    style.mode=reticle::Rainbow;
    layer.setStyle(style);
    layer.select({{"Enabled",true},{"Length",5.8},{"Thickness",.63},{"Gap",-8.57}});
    layer.setContext(&owner,true);
    app.processEvents();
    if (owner.findChild<QWidget *>("ApologyCrosshairSurface")) return 5;
    cleared=true;
    layer.position();
    app.processEvents();
    auto *surface=owner.findChild<QWidget *>("ApologyCrosshairSurface");
    if (!surface || !surface->isVisible()) {
        fprintf(stderr,"owner %d minimized %d canvas visible %d surface %p\n",owner.isVisible(),owner.isMinimized(),
                IsWindowVisible(canvas),surface);
        return 6;
    }
    auto centered=[&] {
        RECT a{},b{};
        GetWindowRect(canvas,&a);
        GetWindowRect(reinterpret_cast<HWND>(surface->winId()),&b);
        return std::abs(a.left+a.right-b.left-b.right)<=2 && std::abs(a.top+a.bottom-b.top-b.bottom)<=2;
    };
    if (!centered()) return 7;
    if (!surface->testAttribute(Qt::WA_TransparentForMouseEvents) ||
        !surface->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus)) return 8;
    MoveWindow(canvas,3,4,600,480,TRUE);
    layer.position();
    app.processEvents();
    if (!centered()) return 9;
    layer.setContext(&owner,false);
    if (surface->isVisible()) return 10;
    layer.setContext(&owner,true);
    if (!surface->isVisible()) return 11;
    layer.select({});
    if (surface->isVisible()) return 12;
    fprintf(stderr,"Native handoff, canvas centre, resizing, focus flags, visibility and off OK.\n");
    return 0;
}
