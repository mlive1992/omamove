// omamove — move your setup to a new Omarchy install.

#include <QCoreApplication>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "askpass.h"
#include "backend.h"
#include "restoreflow.h"
#include "diagnosticlog.h"
#include "portalfilepicker.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // Run by sudo, under the helper's name, for the password the window holds.
    if (argc > 0 && QFileInfo(QString::fromLocal8Bit(argv[0])).fileName() == QLatin1String(Askpass::helperName)) {
        QCoreApplication helper(argc, argv);
        return Askpass::answer();
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("omamove");
    app.setApplicationVersion("0.3.0");

    // Matches the window to omamove.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omamove");
    app.setWindowIcon(QIcon::fromTheme("omamove", QIcon(":/omamove.svg")));

    QQuickStyle::setStyle("Material");

    // A private log of what the app did, for diagnosing a pack or restore.
    DiagnosticLog::initialize();

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);
    // Omamove is English only, so numbers, dates and the layout stay English
    // whatever language Omarchy is set to; the Translator would follow it.
    const auto keepEnglish = [] {
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
    };
    keepEnglish();
    QObject::connect(&translator, &Translator::changed, &app, keepEnglish);

    Theme theme;
    PortalFilePicker picker;
    Backend backend(&picker);
    RestoreFlow restore(&picker);

    // The interface uses the Omarchy font: `omarchy font set` points the
    // fontconfig monospace family at the chosen font, so asking for that family
    // follows it. The size follows the shell's text size, live; Main.qml binds
    // the window's font to the same values for the controls.
    const auto applyFont = [&app, &theme] {
        QFont font(QStringLiteral("monospace"));
        font.setStyleHint(QFont::Monospace);
        font.setPixelSize(theme.textSize());
        app.setFont(font);
    };
    applyFont();
    QObject::connect(&theme, &Theme::changed, &app, applyFont);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("packModel", backend.model());
    engine.rootContext()->setContextProperty("restore", &restore);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && (QKeySequence(shortcut->property("sequence").toString()) == key
                            || shortcut->property("sequences").toStringList().contains(key.toString()))) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
