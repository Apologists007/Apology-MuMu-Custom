#pragma once

#include <QApplication>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QTabBar>
#include <QUuid>
#include <windows.h>

class DiagnosticTrace final : public QObject {
public:
    explicit DiagnosticTrace(QObject *parent) : QObject(parent) {}

    void start(const QString &launcher)
    {
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (auto *candidate = widget->findChild<QTabBar *>(QStringLiteral("XantaresTabs"))) {
                tabs = candidate;
                break;
            }
        }
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.remove(QStringLiteral("APOLOGY_DIAGNOSTIC_TRACE"));
        if (tabs) {
            const auto name = QStringLiteral("Local\\Apology.InputTrace.") + QUuid::createUuid().toString(QUuid::WithoutBraces);
            mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Counters),
                reinterpret_cast<const wchar_t *>(name.utf16()));
            if (mapping) counters = static_cast<Counters *>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(Counters)));
            if (counters) {
                environment.insert(QStringLiteral("APOLOGY_DIAGNOSTIC_TRACE"), name);
                qApp->installEventFilter(this);
            }
        }
        process.setProcessEnvironment(environment);
        connect(&process, &QProcess::finished, this, &QObject::deleteLater);
        connect(&process, &QProcess::errorOccurred, this, &QObject::deleteLater);
        process.start(launcher, {QStringLiteral("--diagnostics")});
    }
    ~DiagnosticTrace() override
    {
        if (qApp) qApp->removeEventFilter(this);
        if (counters) UnmapViewOfFile(counters);
        if (mapping) CloseHandle(mapping);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (!counters || !counters->armed || !tabs) return false;
        const auto type = event->type();
        if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease) return false;
        const auto *widget = qobject_cast<QWidget *>(object);
        if (widget && widget->window() == tabs->window() && QApplication::activeWindow() == tabs->window() &&
            !tabs->tabText(tabs->currentIndex()).contains(QStringLiteral("STANDOFF"), Qt::CaseInsensitive) &&
            static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
            InterlockedIncrement(type == QEvent::MouseButtonPress ? &counters->down : &counters->up);
        }
        return false;
    }

private:
    struct Counters { volatile LONG armed, down, up; };
    HANDLE mapping = nullptr;
    Counters *counters = nullptr;
    QPointer<QTabBar> tabs;
    QProcess process;
};
