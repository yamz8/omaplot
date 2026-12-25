#include "app.h"

#include <QFile>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <memory>

#include "backend.h"
#include "graphitem.h"
#include "instance.h"
#include "portalfilepicker.h"
#include "session.h"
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

// Brings the window to the front, as far as the compositor lets it. On Wayland a
// window gets the focus with a token from whoever the user was last using, such as
// a launcher. Qt's public API takes one only from its own environment.
void bringToFront(QWindow *window, const QString &activationToken) {
    if (!activationToken.isEmpty()) {
        qputenv("XDG_ACTIVATION_TOKEN", activationToken.toUtf8());
        window->requestActivate();
        // It is good for one use, and not for the programs we start.
        qunsetenv("XDG_ACTIVATION_TOKEN");
    }
    // Without one Qt asks the compositor for a token itself. Hyprland honors that if
    // the user has done something in this window since the last time it did, and
    // otherwise marks the window urgent. Also after using one, which can turn out to
    // be spent, as in a terminal that still has the token it was started with. If it
    // was good, the window has the focus and this changes nothing.
    window->requestActivate();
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
    // `omarchy agent look app` wants a picture of a window of its own, whatever is
    // open. That window works on a copy of the session, because it doesn't own it.
    const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
    std::unique_ptr<QTemporaryDir> copy;
    QString sessionPath = Session::defaultPath();
    // Outlives the backend, which saves the session a last time as it goes.
    Instance instance(sessionPath);
    if (shot.isEmpty()) {
        switch (instance.claim({expressions, qEnvironmentVariable("XDG_ACTIVATION_TOKEN")})) {
        case Instance::Owner:
            break;
        case Instance::HandedOver:
            return 0;
        case Instance::Unreachable:
            // English, as everything on the command line is.
            fputs("omaplot: Omaplot is already open, but it can't be reached. Close it and try again.\n", stderr);
            return 1;
        }
    } else {
        copy = std::make_unique<QTemporaryDir>();
        QFile::copy(sessionPath, copy->filePath("session.json"));
        sessionPath = copy->filePath("session.json");
    }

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
    Backend backend(&theme, &picker, sessionPath);
    backend.addExpressions(expressions);

    QQmlApplicationEngine engine;
    prepareEngine(engine, translator, theme, backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    if (shot.isEmpty()) {
        instance.serve([&backend, window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())](const Instance::Request &request) {
            // On its way out. The launch that asked opens a new window once this
            // one has saved.
            if (!window || !window->isVisible())
                return false;
            if (!request.expressions.isEmpty()) {
                // The new function gets selected, and what the user types next must
                // not land in it because the cursor was in another one's field.
                QMetaObject::invokeMethod(window, "finish");
                backend.addExpressions(request.expressions);
            }
            bringToFront(window, request.activationToken);
            return true;
        });
    }

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (!shot.isEmpty()) {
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
