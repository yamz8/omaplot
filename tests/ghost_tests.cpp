#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

#include "app.h"
#include "backend.h"
#include "filepicker.h"
#include "graphitem.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QQuickItem *find(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = find(child, name))
            return found;
    }
    return nullptr;
}

// The same picture. Painted twice, a few pixels on the edge of a steep curve can
// come out a shade or two apart, depending on where in memory the picture is.
bool alike(const QImage &a, const QImage &b) {
    if (a.size() != b.size())
        return false;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const QColor one = a.pixelColor(x, y), other = b.pixelColor(x, y);
            if (std::max({qAbs(one.red() - other.red()), qAbs(one.green() - other.green()), qAbs(one.blue() - other.blue())}) > 4)
                return false;
        }
    }
    return true;
}

class FakeFilePicker : public FilePicker {
public:
    void exportImage(const QUrl &) override {}
};

const QByteArray kLatte = "mode = \"light\"\n"
                          "background = \"#eff1f5\"\nforeground = \"#4c4f69\"\naccent = \"#1e66f5\"\n"
                          "red = \"#d20f39\"\ngreen = \"#40a02b\"\nyellow = \"#df8e1d\"\nblue = \"#1e66f5\"\n"
                          "magenta = \"#ea76cb\"\ncyan = \"#179299\"\n";

} // namespace

// The dimmed curve there is while what is being typed can't be read: what the
// graph shows of it, and everything that must not.
class GhostTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(QDir(m_dir->path()).mkpath("theme"));
        m_translator.reset(new Translator(m_dir->filePath("language")));
        QCoreApplication::installTranslator(m_translator.get());
        m_theme.reset(new Theme(m_dir->path()));
        m_picker.reset(new FakeFilePicker);
        m_warnings.clear();
    }

    void cleanup() {
        m_engine.reset();
        m_window = nullptr;
        m_backend.reset();
        m_picker.reset();
        m_theme.reset();
        m_translator.reset();
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    // Every pixel is that much of the way from no curve to the whole curve, with
    // no darker beads where strokes join and no blur on a finer screen.
    void aGhostIsTheCurveEvenlyDimmed_data() {
        QTest::addColumn<qreal>("scale");
        QTest::newRow("1") << 1.;
        QTest::newRow("1.25") << 1.25;
        QTest::newRow("1.5") << 1.5;
        QTest::newRow("2") << 2.;
    }
    void aGhostIsTheCurveEvenlyDimmed() {
        QFETCH(qreal, scale);
        const QSize size(401, 301);
        PlotScene scene;
        scene.view = PlotView::initial(size);
        scene.style = PlotStyle::dark();
        scene.style.font.setPixelSize(13);
        const QImage without = renderPlot(size, scene, scale);
        // Its middle is steep enough to be drawn as a band.
        scene.curves.append({[](double x) { return 5 * std::sin(x * x * x); }, scene.style.curveColors.first(), true});
        const QImage solid = renderPlot(size, scene, scale);
        scene.curves.first().ghost = true;
        const QImage ghost = renderPlot(size, scene, scale);
        int worst = 0, dimmed = 0;
        for (int y = 0; y < ghost.height(); ++y) {
            for (int x = 0; x < ghost.width(); ++x) {
                const QColor a = without.pixelColor(x, y), b = solid.pixelColor(x, y), c = ghost.pixelColor(x, y);
                worst = std::max({worst, qAbs(qRound(a.red() + .4 * (b.red() - a.red())) - c.red()),
                                  qAbs(qRound(a.green() + .4 * (b.green() - a.green())) - c.green()),
                                  qAbs(qRound(a.blue() + .4 * (b.blue() - a.blue())) - c.blue())});
                dimmed += a != c;
            }
        }
        QVERIFY2(worst <= 3, qPrintable(QString::number(worst)));
        QVERIFY(dimmed > 500);
    }

    void theSceneHasTheGhostLast() {
        backend({"2x", "x^2"});
        m_backend->select(0);
        QSignalSpy repaint(m_backend.get(), &Backend::graphChanged);
        m_backend->functions()->setText(0, "2x +");
        PlotScene scene = m_backend->scene();
        QCOMPARE(scene.curves.size(), 2);
        QVERIFY(!scene.curves.at(0).ghost);
        QCOMPARE(scene.curves.at(0).function(3), 9.);
        QVERIFY(scene.curves.at(1).ghost);
        QVERIFY(scene.curves.at(1).selected);
        QCOMPARE(scene.curves.at(1).function(3), 6.);
        QCOMPARE(scene.curves.at(1).color, m_backend->curveColors().first().value<QColor>());
        // There is no trace on a ghost, and the others keep their places.
        QCOMPARE(m_backend->selectedCurve(), -1);
        m_backend->select(1);
        QCOMPARE(m_backend->selectedCurve(), 0);

        m_backend->toggleFunction(0);
        QCOMPARE(m_backend->scene().curves.size(), 1);
        m_backend->toggleFunction(0);
        QCOMPARE(m_backend->scene().curves.size(), 2);

        repaint.clear();
        m_backend->functions()->endEdit();
        QCOMPARE(repaint.count(), 1);
        scene = m_backend->scene();
        QCOMPARE(scene.curves.size(), 1);
        QVERIFY(!scene.curves.at(0).ghost);
    }

    void fitIgnoresTheGhost() {
        backend({"100", "x / 5"});
        m_backend->functions()->setText(0, "100 +");
        m_backend->fitFunctions();
        QVERIFY(m_backend->view().yMax < 5);
        // With nothing else to fit, nothing moves.
        m_backend->toggleFunction(1);
        QCOMPARE(m_backend->scene().curves.size(), 1);
        const PlotView view = m_backend->view();
        m_backend->fitFunctions();
        QVERIFY(m_backend->view() == view);
    }

    void exportIgnoresTheGhost() {
        backend({"x", "x^2"});
        m_backend->functions()->setText(1, "x^");
        QCOMPARE(m_backend->scene().curves.size(), 2);
        for (const char *suffix : {"png", "svg"}) {
            const QString during = m_dir->filePath(QString("during.") + suffix);
            const QString after = m_dir->filePath(QString("after.") + suffix);
            m_backend->functions()->setText(1, "x^2");
            m_backend->functions()->setText(1, "x^");
            QCOMPARE(m_backend->scene().curves.size(), 2);
            m_backend->exportImage();
            emit m_picker->exportSelected(QUrl::fromLocalFile(during));
            m_backend->functions()->endEdit();
            m_backend->exportImage();
            emit m_picker->exportSelected(QUrl::fromLocalFile(after));
            QVERIFY(!read(during).isEmpty());
            QCOMPARE(read(during), read(after));
        }
    }

    void theSessionHasNoGhost() {
        backend({"x"});
        m_backend->functions()->setText(0, "x^");
        m_backend->flush();
        const QJsonObject state = QJsonDocument::fromJson(read(m_dir->filePath("session.json"))).object();
        QCOMPARE(state["functions"].toArray(),
                 (QJsonArray{QJsonObject{{"text", "x^"}, {"color", 0}, {"visible", true}}}));
        backend({});
        QCOMPARE(m_backend->functions()->count(), 1);
        QVERIFY(m_backend->scene().curves.isEmpty());
    }

    // The command line has no edit to have a ghost of: what can't be read is
    // refused, as ever, and no picture is made.
    void renderHasNoGhost() {
        const QString path = m_dir->filePath("a.png");
        QProcess process;
        process.start(OMAPLOT_BINARY, {"render", "x", "x^", "-o", path});
        QVERIFY(process.waitForFinished());
        QVERIFY(process.exitCode() != 0);
        QVERIFY(!QFile::exists(path));
    }

    // A preview is a ghost like any other to all of the above.
    void nothingElseSeesThePreview() {
        backend({"x / 5"});
        const int row = m_backend->addFunction();
        const QString before = m_dir->filePath("before.svg"), during = m_dir->filePath("during.svg");
        m_backend->exportImage();
        emit m_picker->exportSelected(QUrl::fromLocalFile(before));
        m_backend->functions()->setText(row, "100|x");
        const PlotScene scene = m_backend->scene();
        QCOMPARE(scene.curves.size(), 2);
        QVERIFY(scene.curves.last().ghost);
        QVERIFY(scene.curves.last().selected);
        QCOMPARE(scene.curves.last().function(-3), 300.);
        QCOMPARE(scene.curves.last().color, m_backend->curveColors().at(1).value<QColor>());
        QCOMPARE(m_backend->selectedCurve(), -1);

        m_backend->exportImage();
        emit m_picker->exportSelected(QUrl::fromLocalFile(during));
        QVERIFY(!read(during).isEmpty());
        QCOMPARE(read(during), read(before));

        m_backend->fitFunctions();
        QVERIFY(m_backend->view().yMax < 5);

        m_backend->flush();
        const QJsonObject state = QJsonDocument::fromJson(read(m_dir->filePath("session.json"))).object();
        QCOMPARE(state["functions"].toArray(),
                 (QJsonArray{QJsonObject{{"text", "x / 5"}, {"color", 0}, {"visible", true}},
                             QJsonObject{{"text", "100|x"}, {"color", 1}, {"visible", true}}}));
        backend({});
        QCOMPARE(m_backend->functions()->count(), 2);
        QCOMPARE(m_backend->scene().curves.size(), 1);

        const QString rendered = m_dir->filePath("a.png");
        QProcess process;
        process.start(OMAPLOT_BINARY, {"render", "x", "100|x", "-o", rendered});
        QVERIFY(process.waitForFinished());
        QVERIFY(process.exitCode() != 0);
        QVERIFY(!QFile::exists(rendered));
    }

    // The most common thing there is to type draws itself before its last key.
    void typingANewFunctionInTheWindow_data() { typingInTheWindow_data(); }
    void typingANewFunctionInTheWindow() {
        QFETCH(QByteArray, palette);
        if (!palette.isEmpty()) {
            QVERIFY(write(m_dir->filePath("theme/colors.toml"), palette));
            m_theme.reset(new Theme(m_dir->path()));
        }
        window({"x^2 / 5 - 3"});
        key(Qt::Key_Space);
        type("sin(");
        QCOMPARE(ghosts(), 0);
        type("x");
        QCOMPARE(text(1), QString("sin(x"));
        QCOMPARE(ghosts(), 1);
        const QImage dimmed = graph();
        look("preview");
        type(")");
        QCOMPARE(ghosts(), 0);
        QVERIFY(!alike(graph(), dimmed));
        look("previewed");
        key(Qt::Key_Backspace);
        QVERIFY(alike(graph(), dimmed));
        key(Qt::Key_Return);
        QCOMPARE(ghosts(), 0);
        QCOMPARE(m_backend->scene().curves.size(), 1);
    }

    void typingInTheWindow_data() {
        QTest::addColumn<QByteArray>("palette");
        QTest::newRow("dark") << QByteArray();
        QTest::newRow("light") << kLatte;
    }
    void typingInTheWindow() {
        QFETCH(QByteArray, palette);
        if (!palette.isEmpty()) {
            QVERIFY(write(m_dir->filePath("theme/colors.toml"), palette));
            m_theme.reset(new Theme(m_dir->path()));
            QVERIFY(m_theme->light());
        }
        window({"x^2 / 5 - 3", "cos(x) * 3", "4sin(x)"});
        key(Qt::Key_Return);
        const QImage whole = graph();
        look("whole");
        key(Qt::Key_Backspace);
        QCOMPARE(text(2), QString("4sin(x"));
        QCOMPARE(ghosts(), 1);
        const QImage dimmed = graph();
        QVERIFY(!alike(dimmed, whole));
        look("ghost");
        key(Qt::Key_ParenRight);
        QCOMPARE(ghosts(), 0);
        QVERIFY(alike(graph(), whole));

        // Broken again, it is the same ghost again.
        key(Qt::Key_Backspace);
        QVERIFY(alike(graph(), dimmed));

        // The end of the edit takes it away, and says what is wrong.
        key(Qt::Key_Return);
        QCOMPARE(ghosts(), 0);
        QCOMPARE(m_backend->scene().curves.size(), 2);
        QVERIFY(!alike(graph(), dimmed));
        look("ended");
        m_backend->functions()->undo();
        QCOMPARE(text(2), QString("4sin(x)"));
        QCOMPARE(m_backend->scene().curves.size(), 3);
        QCOMPARE(ghosts(), 0);
    }

    void everyWayOutOfTheFieldEndsIt() {
        window({"x", "x^2"});
        for (const Qt::Key out : {Qt::Key_Return, Qt::Key_Escape, Qt::Key_Up, Qt::Key_Tab}) {
            m_backend->select(1);
            key(Qt::Key_Return);
            QVERIFY(m_window->property("typing").toBool());
            key(Qt::Key_Backspace);
            QCOMPARE(text(1), QString("x^"));
            QCOMPARE(ghosts(), 1);
            key(out);
            QCOMPARE(ghosts(), 0);
            key(Qt::Key_Escape);
            m_backend->functions()->undo();
            QCOMPARE(text(1), QString("x^2"));
        }
    }

    void clearingTheFieldInTheWindow() {
        window({"x"});
        key(Qt::Key_Return);
        key(Qt::Key_Backspace);
        QCOMPARE(text(0), QString());
        QVERIFY(m_backend->scene().curves.isEmpty());
        key(Qt::Key_S);
        QVERIFY(m_backend->scene().curves.isEmpty());
    }

private:
    void backend(const QStringList &expressions) {
        m_backend.reset();
        m_backend.reset(new Backend(m_theme.get(), m_picker.get(), m_dir->filePath("session.json")));
        m_backend->setGraphSize({600, 400});
        m_backend->addExpressions(expressions);
    }

    void window(const QStringList &expressions) {
        backend(expressions);
        m_engine.reset(new QQmlApplicationEngine);
        connect(m_engine.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                m_warnings << error.toString();
        });
        prepareEngine(*m_engine, *m_translator, *m_theme, *m_backend);
        m_engine->load(QUrl("qrc:/Main.qml"));
        QVERIFY2(!m_engine->rootObjects().isEmpty(), qPrintable(m_warnings.join('\n')));
        m_window = qobject_cast<QQuickWindow *>(m_engine->rootObjects().first());
        QVERIFY(m_window);
        QVERIFY(QTest::qWaitForWindowExposed(m_window));
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
        // The content shows once the size has settled.
        QTRY_VERIFY(find(m_window->contentItem(), "sidebar")->parentItem()->parentItem()->opacity() == 1);
    }

    void key(Qt::Key key) { QTest::keyClick(m_window, key); }
    void type(const QByteArray &text) {
        for (const char c : text)
            QTest::keyClick(m_window, c);
    }
    QString text(int row) const { return m_backend->functions()->functions().at(row).text(); }
    int ghosts() const {
        const QList<PlotCurve> curves = m_backend->scene().curves;
        return int(std::count_if(curves.cbegin(), curves.cend(), [](const PlotCurve &curve) { return curve.ghost; }));
    }

    QImage graph() const {
        auto *graph = find(m_window->contentItem(), "graphItem");
        const qreal ratio = m_window->effectiveDevicePixelRatio();
        const QRectF at = graph->mapRectToScene(QRectF({}, graph->size()));
        return m_window->grabWindow().copy(QRectF(at.topLeft() * ratio, at.size() * ratio).toRect());
    }

    // With OMAPLOT_LOOKS set to a directory, saves the window as it is now.
    void look(const QString &name) const {
        const QString directory = qEnvironmentVariable("OMAPLOT_LOOKS");
        if (directory.isEmpty())
            return;
        QTest::qWait(700); // Past the pause before an error is shown.
        m_window->grabWindow().save(directory + "/" + QTest::currentDataTag() + "-" + name + ".png");
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Translator> m_translator;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<FakeFilePicker> m_picker;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow *m_window = nullptr;
    QStringList m_warnings;
};

QTEST_MAIN(GhostTests)
#include "ghost_tests.moc"
