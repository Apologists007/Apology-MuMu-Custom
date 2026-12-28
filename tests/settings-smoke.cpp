#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QStandardPaths>
#include <QThread>
#include <cstdio>

int main(int argc, char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    const auto wait = [&app](auto condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < 11000) {
            app.processEvents();
            QThread::msleep(10);
        }
        return condition();
    };

    QWidget page;
    page.setObjectName("settingsContent");
    page.resize(340, 310);
    page.setAttribute(Qt::WA_DontShowOnScreen);
    QLineEdit w("1280", &page), h("1024", &page);
    w.setObjectName("OriginalResolutionWidth");
    h.setObjectName("OriginalResolutionHeight");
    QRadioButton nativeDpi("200 DPI", &page);
    nativeDpi.setObjectName("ResolutionDpi200");
    nativeDpi.setGeometry(5, 91, 135, 32);
    page.show();
    app.processEvents();

    auto *panel = page.findChild<QWidget *>("ApologyResolutionPanel");
    if (!panel || !panel->isVisible() || nativeDpi.isVisible()) return 1;
    auto *row = panel->findChild<QWidget *>("ApologyAndroidDensity");
    if (!row) return 2;
    auto *custom = row->findChild<QLineEdit *>("CustomDensity");
    auto *apply = row->findChild<QPushButton *>("ApplyDensity");
    if (!custom || !apply || !custom->isVisible() || custom->alignment()!=Qt::AlignCenter) return 3;
    if (!wait([&] { return custom->isEnabled(); })) return 4;
    const QString active = qEnvironmentVariable("APOLOGY_TEST_ACTIVE");
    if (custom->text()!=active) return 5;

    int top = -1;
    int right = -1;
    for (int dpi : {200, 240, 360}) {
        auto *button = row->findChild<QPushButton *>("Density" + QString::number(dpi));
        if (!button) { std::printf("Button %d absent\n", dpi); return 6; }
        if (!button->isVisible() || button->size()!=QSize(96,32)) {
            std::printf("Button %d visible=%d size=%dx%d\n", dpi, button->isVisible(), button->width(), button->height());
            return 6;
        }
        const QRect bounds(button->mapTo(&page, QPoint()), button->size());
        if (!page.rect().contains(bounds) || (top >= 0 && bounds.top()!=top) ||
            (right >= 0 && bounds.left()-right-1!=14)) return 7;
        top = bounds.top();
        right = bounds.right();
        button->click();
        if (!button->isChecked() || custom->text()!=QString::number(dpi) || !custom->isVisible()) return 8;
    }
    if (qEnvironmentVariable("APOLOGY_TEST_PHASE")=="apply") {
        custom->setText("71");
        if (apply->isEnabled()) return 9;
        custom->setText("247");
        if (!apply->isEnabled()) return 10;
        apply->click();
        if (!wait([&] { return custom->isEnabled(); }) || custom->text()!="247") return 11;
        bool confirmed = false;
        for (auto *label : row->findChildren<QLabel *>())
            if (label->property("feedback").toBool())
                confirmed = label->text() == QStringLiteral("Активный DPI  ·  247");
        if (!confirmed) return 12;
    }
    puts("OK: three visible DPI buttons in one row and an editable field filled from Android.");
    return 0;
}