#include <QDir>
#include <QElapsedTimer>
#include <QFile>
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
#include "viewease.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

void collect(QQuickItem *from, const QString &name, QList<QQuickItem *> &found) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            found << child;
        collect(child, name, found);
    }
}

class FakeFilePicker : public FilePicker {
public:
    void exportImage(const QUrl &) override {}
};

const QSizeF kSize(600, 400); // 30 pixels to a unit, so y goes to 6.67

} // namespace

// The line below a function the graph shows nothing of: when it is true, when
// it is found out, and what that costs.
class HintsTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(QDir(m_dir->path()).mkpath("theme"));
        m_theme.reset(new Theme(m_dir->path()));
        m_now = 1000;
    }

    void cleanup() {
        m_item.reset();
        m_engine.reset();
        m_window = nullptr;
        m_backend.reset();
        m_translator.reset();
        m_theme.reset();
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
        m_warnings.clear();
    }

    // ---- What counts as in view

    void isWhatTheGraphShows_data() {
        QTest::addColumn<bool>("outOfView");
        for (const char *text : {"x", "6.6", "-6.6", "x^2 + 6.66", "sqrt(x - 9.99)", "sqrt(-9.99 - x)", "sqrt(x - 9.99) - 6.6",
                                 "tan(x)", "100tan(x)", "1/sin(x)", "1/x", "ln(sin(x))", "sqrt(sin(x) - 0.999)", "1000x",
                                 "1000000(x - 3.0001)", "100sin(1000x)", "10 - 1/(100(x - 3.001)^2)", "sin(x)/x"})
            QTest::newRow(text) << false;
        for (const char *text : {"sqrt(x - 50)", "sqrt(-1)", "1/0", "0/0", "50", "-50", "x^2 + 7", "-x^2 - 7", "sqrt(x - 10.2)",
                                 // On both sides of the view, and never through it.
                                 "7/sin(x)", "20floor(x) + 10", "1/x^2 + 7", "e^(x + 20)", "ln(-x^2)"})
            QTest::newRow(text) << true;
    }
    void isWhatTheGraphShows() {
        QFETCH(bool, outOfView);
        create({QTest::currentDataTag()});
        QCOMPARE(hints(), QList<bool>{outOfView});
        // Looking closer at the picture finds the same.
        PlotScene scene = m_backend->scene();
        const QImage with = renderPlot(kSize.toSize(), scene);
        scene.curves.clear();
        QCOMPARE(renderPlot(kSize.toSize(), scene) == with, outOfView);
    }

    void onlyForWhatShouldBeSeen() {
        create({"50", "x"});
        m_backend->addFunction();
        m_backend->functions()->add("50 +");
        m_backend->functions()->add("y =");
        m_backend->comeToRest();
        QCOMPARE(hints(), (QList<bool>{true, false, false, false, false}));
        // Hidden, it is nowhere to be seen for another reason.
        m_backend->toggleFunction(0);
        QCOMPARE(hints().first(), false);
        m_backend->comeToRest();
        QCOMPARE(hints().first(), false);
        m_backend->toggleFunction(0);
        m_backend->comeToRest();
        QCOMPARE(hints().first(), true);
    }

    // ---- When it is found out

    void isKnownBeforeTheWindowShows() {
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
        m_backend->addExpressions({"x", "50"});
        m_backend->setGraphSize({300, 200});
        // Not at a size that isn't the window's own yet.
        m_backend->comeToRest();
        QCOMPARE(hints(), (QList<bool>{false, false}));
        m_backend->setGraphSize(kSize);
        m_backend->settleView();
        QCOMPARE(hints(), (QList<bool>{false, true}));
    }

    void followsTheView() {
        create({"x", "sqrt(x - 50)"});
        QCOMPARE(hints(), (QList<bool>{false, true}));
        m_backend->drag(-50 * 30, 0);
        m_backend->comeToRest();
        QCOMPARE(hints(), (QList<bool>{true, false}));
        m_backend->resetView();
        m_backend->comeToRest();
        QCOMPARE(hints(), (QList<bool>{false, true}));
        // More room shows more.
        m_backend->setGraphSize({3600, 400});
        m_backend->comeToRest();
        QCOMPARE(hints(), (QList<bool>{false, false}));
    }

    void comesByItself() {
        create({"x"});
        m_backend->drag(0, 3000);
        QCOMPARE(hints().first(), false);
        QTRY_COMPARE(hints().first(), true);
        m_backend->drag(0, -3000);
        QTRY_COMPARE(hints().first(), false);
        m_backend->functions()->setText(0, "x + 500");
        QCOMPARE(hints().first(), false);
        QTRY_COMPARE(hints().first(), true);
    }

    // The backend is at the new view at once and the picture is not: the line
    // waits for the picture.
    void waitsForAnEasedKey() {
        QVERIFY(Backend::kRestDelay >= ViewEase::kDuration);
        create({"x + 10"});
        m_item.reset(new GraphItem);
        m_item->setClock([this] { return m_now; });
        m_item->setSize(kSize);
        m_item->setBackend(m_backend.get());
        m_backend->comeToRest();
        const int before = m_backend->lookups();
        for (int i = 0; i < 6; ++i) {
            m_backend->pan(-60, 0);
            m_now += 30;
            m_item->advance();
            QVERIFY(m_item->shownView() != m_backend->view());
            QCOMPARE(hints().first(), false);
        }
        QCOMPARE(m_backend->lookups(), before);
        m_now += ViewEase::kDuration;
        m_item->advance();
        QVERIFY(m_item->shownView() == m_backend->view());
        QCOMPARE(hints().first(), false);
        m_backend->comeToRest();
        QCOMPARE(m_backend->lookups(), before + 1);
        QCOMPARE(hints().first(), true);
        m_backend->resetView();
        m_backend->comeToRest();
        QCOMPARE(hints().first(), false);
    }

    void costsNothingWhileDragging() {
        create({"x", "sin(x)", "50"});
        const int before = m_backend->lookups();
        for (int i = 0; i < 500; ++i)
            m_backend->drag(i % 2 ? 40 : -39, 1);
        QCOMPARE(m_backend->lookups(), before);

        // Nor in a slow drag, through many more frames than fit in the delay. Held
        // up for longer than that, this test has paused too, so it goes again.
        bool smooth = false;
        for (int tries = 0; tries < 10 && !smooth; ++tries) {
            m_backend->comeToRest();
            const int start = m_backend->lookups();
            smooth = true;
            QElapsedTimer total, gap;
            total.start();
            gap.start();
            while (total.elapsed() < 3 * Backend::kRestDelay) {
                m_backend->drag(1, 0);
                smooth &= gap.restart() < Backend::kRestDelay / 2;
                QTest::qWait(10);
            }
            smooth &= gap.elapsed() < Backend::kRestDelay / 2;
            if (smooth)
                QCOMPARE(m_backend->lookups(), start);
        }
        QVERIFY(smooth);
        // Once for each function, once it is over.
        const int during = m_backend->lookups();
        QTRY_COMPARE(m_backend->lookups(), during + 3);
        QTest::qWait(2 * Backend::kRestDelay);
        QCOMPARE(m_backend->lookups(), during + 3);
    }

    void typingIntoViewIsSeenAtOnce() {
        create({"50"});
        auto *functions = m_backend->functions();
        QCOMPARE(hints().first(), true);
        // Still out of view, it stays without a blink.
        QSignalSpy told(functions, &QAbstractItemModel::dataChanged);
        functions->setText(0, "500");
        QCOMPARE(hints().first(), true);
        QCOMPARE(told.count(), 1);
        functions->setText(0, "500x");
        QCOMPARE(hints().first(), false);
        // And out of view it takes a pause to say so.
        functions->setText(0, "500");
        QCOMPARE(hints().first(), false);
        m_backend->comeToRest();
        QCOMPARE(hints().first(), true);
        functions->setText(0, "500 +");
        QCOMPARE(hints().first(), false);
        m_backend->comeToRest();
        QCOMPARE(hints().first(), false);
        functions->undo();
        m_backend->comeToRest();
        QCOMPARE(hints().first(), true);
        functions->setText(0, "5");
        QCOMPARE(hints().first(), false);
        functions->undo();
        m_backend->comeToRest();
        QCOMPARE(hints().first(), true);
        functions->redo();
        QCOMPARE(hints().first(), false);
    }

    void isNothingToSave() {
        create({"50"});
        m_backend->flush();
        QFile file(m_dir->filePath("session.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("outOfView"));
        file.close();
        QVERIFY(file.remove());
        m_backend->functions()->setOutOfView(0, false);
        m_backend->comeToRest();
        m_backend->flush();
        QVERIFY(!file.exists());
    }

    // ---- In the window

    void theRowSaysSo() {
        open({"x", "sqrt(x - 500)"});
        QVERIFY(!lines().at(0)->isVisible());
        auto *line = lines().at(1);
        QVERIFY(line->isVisible());
        QCOMPARE(line->property("text").toString(), QString("Nothing in view"));
        QCOMPARE(line->property("color"), items("hint").first()->property("color"));

        // Never together with an error.
        key(Qt::Key_Return);
        QVERIFY(line->isVisible());
        key(Qt::Key_Backspace);
        QCOMPARE(m_backend->functions()->functions().at(1).text(), QString("sqrt(x - 500"));
        QVERIFY(!line->isVisible());
        QTRY_VERIFY(items("error").at(1)->isVisible());
        QVERIFY(!line->isVisible());
        QTest::keyClick(m_window, ')');
        QVERIFY(!items("error").at(1)->isVisible());
        QTRY_VERIFY(line->isVisible());
        QVERIFY(!items("error").at(1)->isVisible());

        QVERIFY(write(m_dir->filePath("language"), "da\n"));
        QTRY_COMPARE(line->property("text").toString(), QString("Intet i visningen"));
    }

    void theLineIsSeenInTheSmallestWindow() {
        QStringList many;
        for (int i = 1; i <= 7; ++i)
            many << QString("x + %1").arg(i);
        open(many << "x + 8");
        m_window->resize(640, 460);
        QTRY_VERIFY(items("list").first()->height() < 340);
        QTRY_VERIFY(selectedRowSeen());
        QCOMPARE(m_backend->selected(), 7);

        // Only the selected one goes out of view.
        m_backend->functions()->setText(7, "x + 800");
        QTRY_VERIFY(lines().last()->isVisible());
        QTRY_VERIFY(selectedRowSeen());
        look("small");
        m_backend->functions()->setText(7, "x + 8");
        QTRY_VERIFY(!lines().last()->isVisible());
        QTRY_VERIFY(selectedRowSeen());

        // All of them do, and those above push it down.
        m_backend->drag(0, 30000);
        QTRY_VERIFY(lines().last()->isVisible());
        settle();
        QVERIFY(selectedRowSeen());
        look("small-all");
        m_backend->resetView();
        QTRY_VERIFY(!lines().last()->isVisible());
        QTRY_VERIFY(selectedRowSeen());
    }

    // The rows above the selected one can grow without it.
    void rowsAboveDoNotPushTheSelectedOneAway() {
        QStringList many;
        for (int i = 1; i <= 6; ++i)
            many << QString("x / 100 + %1").arg(i);
        open(many << "1000000x");
        m_window->resize(640, 460);
        QTRY_VERIFY(items("list").first()->height() < 340);
        QTRY_VERIFY(selectedRowSeen());
        m_backend->drag(0, 30000);
        QTRY_VERIFY(lines().first()->isVisible());
        settle();
        QVERIFY(!lines().last()->isVisible());
        QVERIFY(selectedRowSeen());
        look("small-above");
    }

    // Someone reading the other end of a long list stays there, whether the rows
    // near them grow or the selected one does.
    void theOtherEndOfALongListStaysPut_data() {
        QTest::addColumn<QString>("selected");
        QTest::newRow("out of view all along") << "x + 30";
        QTest::newRow("going out of view") << "x";
    }
    void theOtherEndOfALongListStaysPut() {
        QFETCH(QString, selected);
        QStringList many;
        for (int i = 1; i < 30; ++i)
            many << QString("x + %1").arg(i);
        open(many << selected);
        QTRY_VERIFY(selectedRowSeen());
        auto *list = items("list").first();
        list->setProperty("contentY", list->property("originY"));
        QVERIFY(!selectedRowSeen());
        m_backend->drag(0, 30000);
        QTRY_VERIFY(lines().first()->isVisible());
        QTRY_VERIFY(lines().last()->isVisible());
        settle();
        QCOMPARE(list->property("contentY").toReal(), list->property("originY").toReal());
    }

private:
    void create(const QStringList &expressions) {
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
        m_backend->addExpressions(expressions);
        m_backend->setGraphSize(kSize);
        m_backend->settleView();
    }

    QList<bool> hints() const {
        auto *list = m_backend->functions();
        QList<bool> hints;
        for (int row = 0; row < list->count(); ++row)
            hints << list->data(list->index(row), FunctionList::OutOfViewRole).toBool();
        return hints;
    }

    void open(const QStringList &expressions) {
        m_translator.reset(new Translator(m_dir->filePath("language")));
        QCoreApplication::installTranslator(m_translator.get());
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
        m_backend->addExpressions(expressions);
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
        QTRY_VERIFY(items("sidebar").first()->parentItem()->parentItem()->opacity() == 1);
    }

    // From the top down: a list view's own order is the one it made them in.
    QList<QQuickItem *> items(const QString &name) const {
        QList<QQuickItem *> found;
        collect(m_window->contentItem(), name, found);
        std::stable_sort(found.begin(), found.end(),
                         [](QQuickItem *a, QQuickItem *b) { return a->mapToScene({}).y() < b->mapToScene({}).y(); });
        return found;
    }
    QList<QQuickItem *> lines() const { return items("outOfView"); }
    void key(Qt::Key key) { QTest::keyClick(m_window, key); }

    // Gives rows that have something new to show their new height, as the next
    // frame would whenever it came, and lets the list answer to that.
    void settle() const {
        m_window->grabWindow();
        QCoreApplication::processEvents();
        m_window->grabWindow();
    }

    // With the line below it, if it has one.
    bool selectedRowSeen() const {
        auto *list = items("list").first(), *current = list->property("currentItem").value<QQuickItem *>();
        const QRectF at = current->mapRectToItem(list, QRectF({}, current->size()));
        return list->property("currentIndex").toInt() == m_backend->selected() && at.top() >= -1
               && at.bottom() <= list->height() + 1;
    }

    // With OMAPLOT_LOOKS set to a directory, saves the window as it is now.
    void look(const QString &name) const {
        const QString directory = qEnvironmentVariable("OMAPLOT_LOOKS");
        if (!directory.isEmpty())
            m_window->grabWindow().save(directory + "/" + name + ".png");
    }

    qint64 m_now = 0;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<Translator> m_translator;
    FakeFilePicker m_picker;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    std::unique_ptr<GraphItem> m_item;
    QQuickWindow *m_window = nullptr;
    QStringList m_warnings;
};

QTEST_MAIN(HintsTests)
#include "hints_tests.moc"
