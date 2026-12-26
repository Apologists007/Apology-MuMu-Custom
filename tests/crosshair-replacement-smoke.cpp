#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QPointer>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstdio>
#include "../src/crosshair.h"

static int test(int argc,char **argv) {
    const auto branch=QStringLiteral("Software\\XantaresSettingsLabTest_%1").arg(GetCurrentProcessId());
    const auto keyName=branch.toStdWString();
    HKEY key=nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER,keyName.c_str(),0,nullptr,REG_OPTION_NON_VOLATILE,KEY_ALL_ACCESS,nullptr,&key,nullptr)!=ERROR_SUCCESS)
        return 1;
    if (RegOverridePredefKey(HKEY_CURRENT_USER,key)!=ERROR_SUCCESS) return 2;
    struct Restore {
        HKEY key;
        const std::wstring &name;
        ~Restore() {
            RegOverridePredefKey(HKEY_CURRENT_USER,nullptr);
            RegCloseKey(key);
            RegDeleteTreeW(HKEY_CURRENT_USER,name.c_str());
        }
    } restore{key,keyName};
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    QSettings testSettings(profileFile(),QSettings::IniFormat);
    const auto saved=testSettings.value("crosshairs");
    struct RestoreGallery {
        QSettings &settings;
        QVariant saved;
        ~RestoreGallery() {
            if (saved.isValid()) settings.setValue("crosshairs",saved);
            else settings.remove("crosshairs");
            settings.sync();
        }
    } restoreGallery{testSettings,saved};

    const auto config=[](const char *color) {
        return QJsonDocument(QJsonObject{{"Color",color},{"Thickness",1.},{"Length",4.},
            {"Enabled",true},{"ShowCross",true},{"ShowCenterDot",true},{"OutlineEnabled",true}});
    };
    const auto current=config("#ff111111");
    const auto second=config("#ff222222");
    const auto third=config("#ff333333");
    auto offObject=third.object();
    offObject.insert("Enabled",false);
    const QJsonDocument off(offObject);
    const auto encoded=[](const QJsonDocument &v) {return v.toJson(QJsonDocument::Compact);};
    testSettings.setValue("crosshairs",QVariantMap{{"B",QString::fromUtf8(encoded(second))},
                                                 {"C",QString::fromUtf8(encoded(third))},
                                                 {"Off",QString::fromUtf8(encoded(off))}});
    testSettings.sync();
    QSettings native(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\XANTARES\\NativeCppPreferences"),
                     QSettings::NativeFormat);
    native.setValue("crosshair/config",encoded(current));
    native.sync();


    QWidget page;
    auto *layout=new QVBoxLayout(&page);
    auto *exportButton=new QPushButton("Export",&page);
    auto *importButton=new QPushButton("Import",&page);
    auto *applyButton=new QPushButton("Apply",&page);
    layout->addWidget(exportButton);
    layout->addWidget(importButton);
    layout->addWidget(applyButton);
    QList<QJsonDocument> operations;
    QJsonDocument pending;
    QObject::connect(importButton,&QPushButton::clicked,[&] {
        pending=QJsonDocument::fromJson(app.clipboard()->text().toUtf8());
    });
    QElapsedTimer elapsed;
    QList<qint64> times;
    QObject::connect(applyButton,&QPushButton::clicked,[&] {
        operations.append(pending);
        times.append(elapsed.elapsed());
        native.setValue("crosshair/config",encoded(pending));
        native.sync();
    });
    bool blankMayPresent=false;
    QList<QJsonObject> checks;
    QTemporaryDir temp;
    if (!temp.isValid()) return 10;
    const QString file=temp.filePath("layer.ini");
    reticle::Layer layer(file);
    auto *gallery=new CrosshairProfiles(&page,exportButton,importButton,applyButton,layer,[&](const QJsonObject &config) {
        checks.append(config);
        if (!config.value("Enabled").toBool() && config.value("Opacity").toDouble(1)==0)
            return blankMayPresent?1:0;
        return config==third.object()?0:1;
    });
    page.resize(620,430);
    page.show();
    app.processEvents();
    const auto cards=gallery->findChildren<QToolButton *>("ApplyCrosshairProfile");
    if (cards.size()!=3) return 3;
    auto click=[&](const char *name) {
        for (auto *card:cards) if (card->accessibleName().endsWith(name)) {card->click();return;}
    };
    elapsed.start();
    click("B");
    if (operations.size()!=1 || operations.last()!=second) return 4;
    click("C");
    if (operations.size()!=2 || operations.last().object().value("Enabled").toBool() ||
        operations.last().object().value("Opacity").toDouble(1)!=0) return 5;

    QEventLoop initial;
    QTimer::singleShot(120,&initial,&QEventLoop::quit);
    initial.exec();
    if (operations.size()!=2) return 6;
    blankMayPresent=true;
    QEventLoop confirmed;
    QTimer::singleShot(160,&confirmed,&QEventLoop::quit);
    confirmed.exec();
    if (operations.size()!=3 || operations.last()!=third) return 7;
    click("Off");
    if (operations.size()!=4 || operations.last()!=off) return 8;
    fprintf(stderr,"No enabled target before renderer cleared the previous profile. Off used a single native update.\n");
    click("B");
    auto *mode=gallery->findChild<QComboBox *>("CrosshairColorMode");
    if (!mode || mode->currentIndex()!=reticle::Original) return 11;
    mode->setCurrentIndex(reticle::Rainbow);
    if (layer.current()!=second.object() || reticle::nativeConfig().value("Enabled").toBool()) return 12;
    const auto changes=operations.size();
    mode->setCurrentIndex(reticle::Multiple);
    app.processEvents();
    for (auto *card:gallery->findChildren<QToolButton *>("ApplyCrosshairProfile"))
        if (card->isVisible() && card->accessibleName().endsWith("C")) card->click();
    if (layer.current()!=third.object() || operations.size()!=changes) return 13;
    reticle::Layer reopened(file);
    if (reopened.current()!=third.object() || reopened.appearance().mode!=reticle::Multiple) return 14;
    auto *add=gallery->findChild<QPushButton *>("AddCrosshairProfile");
    auto *back=gallery->findChild<QPushButton *>("BackToCrosshairGallery");
    add->click();
    if (!layer.current().isEmpty() || reticle::nativeConfig()!=third.object()) return 15;
    back->click();
    if (layer.current()!=third.object() || reticle::nativeConfig().value("Enabled").toBool()) return 16;
    mode->setCurrentIndex(reticle::Original);
    if (!layer.current().isEmpty() || reticle::nativeConfig()!=third.object()) return 17;
    mode->setCurrentIndex(reticle::Rainbow);
    gallery->findChild<QPushButton *>("DisableCrosshair")->click();
    if (!layer.current().isEmpty() || reticle::nativeConfig().value("Enabled").toBool()) return 18;

    const auto pixels=[](QJsonObject cfg,reticle::Mode mode,int hue) {
        reticle::Style style;
        style.mode=mode;
        QImage image(48,48,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.translate(24,24);
        reticle::draw(painter,cfg,style,hue);
        return image;
    };
    auto shape=third.object();
    shape.insert("Length",6.);
    shape.insert("Gap",3.);
    shape.insert("Thickness",4.);
    const auto arms=pixels(shape,reticle::Multiple,0);
    if (arms.pixelColor(18,24)==arms.pixelColor(29,24) ||
        arms.pixelColor(24,18)==arms.pixelColor(24,29)) return 19;
    if (pixels(shape,reticle::Rainbow,10)==pixels(shape,reticle::Rainbow,180)) return 20;
    reticle::Surface surface(&page);
    reticle::Style style;
    style.mode=reticle::Multiple;
    surface.replace(shape,style);
    const auto drawSurface=[](reticle::Surface &widget) {
        QImage image(widget.size(),QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::red);
        widget.render(&image);
        return image;
    };
    const auto first=drawSurface(surface);
    shape.insert("Length",0.);
    surface.replace(shape,style);
    const auto dot=drawSurface(surface);
    reticle::Surface clean(&page);
    clean.replace(shape,style);
    if (dot!=drawSurface(clean) || dot==first || dot.pixelColor(10,16).alpha()!=0 ||
        dot.pixelColor(15,16)==dot.pixelColor(17,16)) return 21;
    fprintf(stderr,"RGB, multiple colors, clean dot, native handoff, editor, persistence and Off passed.\n");
    return 0;
}


int main(int argc,char **argv) {
    const int result=test(argc,argv);
    fprintf(stderr,"Crosshair test result: %d\n",result);
    return result;
}

