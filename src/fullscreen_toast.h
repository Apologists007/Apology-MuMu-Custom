#pragma once

#include <QCoreApplication>
#include <QPainter>
#include <QScopedValueRollback>
#include <QtMath>
#include <QWidget>

#include <windows.h>
#include <intrin.h>

#include <cstring>
#include <functional>

#include "dragon.h"
#include "gothic_style.h"

namespace apology_toast {

inline bool isFullscreenMessage(const QString &text) {
    const auto localized = QCoreApplication::translate("bs::ui::MainWindow", "Полноэкранный режим");
    return text.compare(localized, Qt::CaseInsensitive) == 0 ||
           text.compare(QStringLiteral("Полноэкранный режим"), Qt::CaseInsensitive) == 0 ||
           text.compare(QStringLiteral("Full screen mode"), Qt::CaseInsensitive) == 0 ||
           text.compare(QStringLiteral("Fullscreen mode"), Qt::CaseInsensitive) == 0;
}

inline bool paintFullscreen(QPainter &painter, const QRectF &bounds, const QString &message,
                            const ApologyPalette &colors) {
    const auto area = bounds.adjusted(1, 1, -1, -1);
    const qreal iconSize = qMin<qreal>(40, area.height() - 20);
    if (area.width() < 100 || iconSize < 16) return false;

    const qreal opacity = painter.opacity();
    painter.save();
    painter.setOpacity(1);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(bounds, Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setOpacity(opacity);
    gothic::plate(painter, area, colors, false, false, false);

    const auto icon = apologyIconPixmap(qRound(iconSize), painter.device()->devicePixelRatioF());
    painter.drawPixmap(QPointF(area.left() + 13, area.center().y() - iconSize / 2), icon);
    const qreal left = area.left() + 24 + iconSize;
    const qreal textWidth = area.right() - left - 10;
    auto title = gothic::heading(17);
    title.setCapitalization(QFont::MixedCase);
    painter.setFont(title);
    painter.setPen(gothic::ink(colors.accent));
    painter.drawText(QRectF(left, area.center().y() - 20, textWidth, 22),
                     Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("Apology"));
    QFont detail(QStringLiteral("Segoe UI"));
    detail.setPixelSize(12);
    painter.setFont(detail);
    painter.setPen(QColor("#d8cfdf"));
    painter.drawText(QRectF(left, area.center().y() + 2, textWidth, 19),
                     Qt::AlignVCenter | Qt::AlignLeft,
                     painter.fontMetrics().elidedText(message, Qt::ElideRight, qFloor(textWidth)));
    painter.restore();
    return true;
}

// This client uses the same Qt painter for its window and for the image it hands to the GPU HUD.
// The plugin substitutes only the fullscreen message draw in this known build of the host.
class FullscreenToast final {
public:
    explicit FullscreenToast(std::function<ApologyPalette()> palette) : colors(std::move(palette)) {
        if (active) return;
        const auto *image = reinterpret_cast<const unsigned char *>(GetModuleHandleW(nullptr));
        if (!image) return;
        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(image);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
        const auto *pe = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(image + dos->e_lfanew);
        if (pe->Signature != IMAGE_NT_SIGNATURE || pe->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            pe->FileHeader.TimeDateStamp != 0x6afa21f7 ||
            (pe->OptionalHeader.SizeOfImage != 0x145e000 && pe->OptionalHeader.SizeOfImage != 0x145c000))
            return;

        constexpr unsigned char messageCall[]{0xff, 0x15, 0x36, 0xd6, 0x18, 0x00};
        constexpr unsigned messageRva = 0xae82c;
        constexpr unsigned painterImportRva = 0x23be68;
        if (std::memcmp(image + messageRva, messageCall, sizeof(messageCall)) != 0) return;
        const auto qtGui = GetModuleHandleW(L"Qt6Gui.dll");
        if (!qtGui) return;
        const auto import = GetProcAddress(qtGui, "?drawText@QPainter@@QEAAXAEBVQPointF@@AEBVQString@@@Z");
        if (!import) return;

        auto *target = reinterpret_cast<void *volatile *>(const_cast<unsigned char *>(image + painterImportRva));
        originalDraw = reinterpret_cast<DrawText>(import);
        messageReturn = image + messageRva + sizeof(messageCall);
        if (replaceImport(target, reinterpret_cast<void *>(import), reinterpret_cast<void *>(&drawText))) {
            slot = target;
            active = this;
        }
    }

    ~FullscreenToast() {
        if (!slot) return;
        replaceImport(slot, reinterpret_cast<void *>(&drawText), reinterpret_cast<void *>(originalDraw));
        active = nullptr;
    }

    bool paintWidget(QWidget *widget, QEvent *event) {
        const QScopedValueRollback context(currentWidget, widget);
        const QScopedValueRollback result(widgetRepainted, false);
        QCoreApplication::sendEvent(widget, event);
        return widgetRepainted;
    }

private:
    using DrawText = void (*)(QPainter *, const QPointF &, const QString &);

    static bool replaceImport(void *volatile *slot, void *before, void *after) {
        DWORD protection{};
        auto *address = const_cast<void **>(slot);
        if (!VirtualProtect(address, sizeof(void *), PAGE_READWRITE, &protection)) return false;
        const auto result = InterlockedCompareExchangePointer(slot, after, before);
        DWORD discard{};
        VirtualProtect(address, sizeof(void *), protection, &discard);
        return result == before;
    }

    static void drawText(QPainter *painter, const QPointF &point, const QString &text) {
        if (_ReturnAddress() != messageReturn || !active || !isFullscreenMessage(text)) {
            originalDraw(painter, point, text);
            return;
        }

        auto *toast = active;
        const auto *device = painter->device();
        const bool widgetPaint = toast->currentWidget && device == toast->currentWidget;
        const qreal scale = device->devType() == QInternal::Widget ? 1 : device->devicePixelRatioF();
        if (!paintFullscreen(*painter, QRectF(0, 0, device->width() / scale, device->height() / scale),
                             text, toast->colors())) {
            originalDraw(painter, point, text);
            return;
        }
        painter->setClipRegion(QRegion(), Qt::ReplaceClip);
        if (widgetPaint) toast->widgetRepainted = true;
    }

    inline static FullscreenToast *active = nullptr;
    inline static DrawText originalDraw = nullptr;
    inline static const void *messageReturn = nullptr;
    void *volatile *slot = nullptr;
    std::function<ApologyPalette()> colors;
    QWidget *currentWidget = nullptr;
    bool widgetRepainted = false;
};

} // namespace apology_toast
