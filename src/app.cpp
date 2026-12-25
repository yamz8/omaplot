#include "app.h"

#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "graphitem.h"
#include "portalfilepicker.h"
#include "theme.h"
#include "translator.h"

namespace {

// Whether one of a QML Shortcut's key sequences is this one. They are strings,
// or the numbers of standard keys.
bool answers(const QObject *shortcut, const QKeySequence &key) {
    const QVariantList sequences = shortcut->property("sequences").toList() << shortcut->property("sequence");
    for (const QVariant &sequence : sequences) {
        if (sequence.typeId() == QMetaType::QString ? QKeySequence(sequence.toString()) == key
                                                    : QKeySequence::keyBindings(QKeySequence::StandardKey(sequence.toInt())).contains(key))
            return true;
    }
    return false;
}

} // namespace

void prepareEngine(QQmlEngine &engine, Translator &translator, Theme &theme, Backend &backend) {
    qmlRegisterType<GraphItem>("Omaplot", 1, 0, "GraphItem");
    // Every qsTr() binding is re-evaluated when the Omarchy language changes,
    // and then what C++ has translated.
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
}

int runWindow(QGuiApplication &app, const QStringList &expressions) {
    // Matches the window to omaplot.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omaplot");
    app.setWindowIcon(QIcon::fromTheme("omaplot", QIcon(":/omaplot.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    PortalFilePicker picker;
    Backend backend(&theme, &picker);
    backend.addExpressions(expressions);

    QQmlApplicationEngine engine;
    prepareEngine(engine, translator, theme, backend);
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
                        && answers(shortcut, key)) {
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
