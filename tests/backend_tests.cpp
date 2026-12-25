#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

// Remembers what it was asked, and answers when the test says so.
class FakeFilePicker : public FilePicker {
public:
    QList<QUrl> asked;
    void exportImage(const QUrl &suggestedUrl) override { asked << suggestedUrl; }
};

const QSizeF kSize(600, 400);

} // namespace

class BackendTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(QDir(m_dir->path()).mkpath("theme"));
        m_theme.reset(new Theme(m_dir->path()));
        m_picker.reset(new FakeFilePicker);
    }

    void selectionFollowsTheList() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        QCOMPARE(backend.selected(), -1);
        backend.step(1);
        QCOMPARE(backend.selected(), -1);
        backend.addExpressions({"x", "x^2", "x^3"});
        QCOMPARE(backend.selected(), 2);
        backend.step(1);
        QCOMPARE(backend.selected(), 0);
        backend.step(-1);
        QCOMPARE(backend.selected(), 2);
        backend.removeFunction(0);
        QCOMPARE(backend.selected(), 1);
        QCOMPARE(backend.functions()->functions().at(1).text(), QString("x^3"));
        backend.removeFunction(1);
        QCOMPARE(backend.selected(), 0);
        backend.functions()->undo();
        QCOMPARE(backend.selected(), 1);
        backend.removeFunction(1);
        backend.removeFunction(0);
        QCOMPARE(backend.selected(), -1);
    }

    void theSceneHasWhatCanBeDrawn() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.addExpressions({"x", "sin(", "x^2", "2"});
        backend.toggleFunction(0);
        backend.select(2);
        const PlotScene scene = backend.scene();
        QCOMPARE(scene.curves.size(), 2);
        QVERIFY(scene.curves.at(0).selected);
        QVERIFY(!scene.curves.at(1).selected);
        QCOMPARE(scene.curves.at(0).function(3), 9.);
        QCOMPARE(backend.selectedCurve(), 0);
        QVERIFY(!scene.trace);
        backend.select(1);
        QCOMPARE(backend.selectedCurve(), -1);
        backend.select(0);
        QCOMPARE(backend.selectedCurve(), -1);
        backend.select(3);
        QCOMPARE(backend.selectedCurve(), 1);
    }

    void theViewMoves() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.pan(10, 10); // Nothing to move yet.
        backend.setGraphSize(kSize);
        backend.settleView();
        QVERIFY(backend.view() == PlotView::initial(kSize));

        QSignalSpy moved(&backend, &Backend::viewChanged);
        backend.pan(60, 0);
        QCOMPARE(moved.count(), 1);
        QCOMPARE(backend.view().xMin, -12.);

        const QPointF anchor(150, 100);
        const QPointF before = backend.view().toValue(anchor, kSize);
        backend.zoomAt(2, anchor.x(), anchor.y());
        const QPointF after = backend.view().toValue(anchor, kSize);
        QVERIFY(qAbs(before.x() - after.x()) < 1e-9 && qAbs(before.y() - after.y()) < 1e-9);
        QCOMPARE(backend.view().xMax - backend.view().xMin, 10.);

        const PlotView zoomed = backend.view();
        backend.zoomAt(2, 0, 0, true, false);
        QCOMPARE(backend.view().yMin, zoomed.yMin);
        QVERIFY(backend.view().xMax != zoomed.xMax);

        backend.resetView();
        QVERIFY(backend.view() == PlotView::initial(kSize));
    }

    void theViewFitsTheFunctions() {
        const PlotView home = PlotView::initial(kSize);
        PlotView fitted;
        {
            Backend backend(m_theme.get(), m_picker.get(), session());
            backend.addExpressions({"x^2 + 20"});
            backend.fitFunctions(); // No graph to fit them in yet.
            backend.setGraphSize(kSize);
            backend.settleView();
            QVERIFY(backend.view() == home);

            QSignalSpy moved(&backend, &Backend::viewChanged);
            QSignalSpy repainted(&backend, &Backend::graphChanged);
            backend.fitFunctions();
            QCOMPARE(moved.count(), 1);
            QCOMPARE(repainted.count(), 1);
            fitted = backend.view();
            QCOMPARE(fitted.xMin, home.xMin);
            QCOMPARE(fitted.xMax, home.xMax);
            // From its lowest point to where it leaves the view at the sides.
            QVERIFY(fitted.yMin <= 20 && fitted.yMin > -20);
            QVERIFY(fitted.yMax >= 120 && fitted.yMax < 160);
        }

        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.setGraphSize(kSize);
        QVERIFY(backend.view() == fitted);
        backend.resetView();
        QVERIFY(backend.view() == home);
    }

    void onlyWhatIsDrawnIsFitted() {
        const PlotView home = PlotView::initial(kSize);
        {
            Backend backend(m_theme.get(), m_picker.get(), session());
            backend.setGraphSize(kSize);
            backend.settleView();
            backend.fitFunctions();
            backend.addExpressions({"x^2 + 20", "sin("});
            backend.toggleFunction(0);
            backend.fitFunctions();
            QVERIFY(backend.view() == home);
            // Drawn, but without a value to show.
            backend.addExpressions({"sqrt(-1 - x^2)"});
            backend.fitFunctions();
            QVERIFY(backend.view() == home);
            QVERIFY(backend.message().isEmpty());
        }
        // None of that was a view the user chose.
        QFile file(session());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!QJsonDocument::fromJson(file.readAll()).object().contains("view"));
    }

    void theViewKeepsItsScaleOnceSettled() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        // The size a tiling window opens with, and the one it gets.
        backend.setGraphSize({300, 300});
        backend.setGraphSize(kSize);
        QVERIFY(backend.view() == PlotView::initial(kSize));
        backend.settleView();

        const PlotView before = backend.view();
        backend.setGraphSize(kSize * 2);
        QCOMPARE(backend.view().xMax, 20.);
        backend.setGraphSize({});
        backend.setGraphSize({17, 1300});
        backend.setGraphSize(kSize);
        QVERIFY(backend.view() == before);
    }

    void everythingComesBack() {
        PlotView view;
        {
            Backend backend(m_theme.get(), m_picker.get(), session());
            backend.setGraphSize(kSize);
            backend.addExpressions({"sin(x)", "x^", "cos(x)"});
            backend.toggleFunction(2);
            backend.pan(33, -12);
            backend.zoom(1.7);
            view = backend.view();
            QVERIFY(!QFile::exists(session()));
            backend.exportImage();
            emit m_picker->exportSelected(QUrl::fromLocalFile(m_dir->filePath("theme/one.svg")));
        }
        // Written on the way out, without waiting for the delay.
        QVERIFY(QFile::exists(session()));

        Backend backend(m_theme.get(), m_picker.get(), session());
        const auto &functions = backend.functions()->functions();
        QCOMPARE(functions.size(), 3);
        QCOMPARE(functions.at(1).text(), QString("x^"));
        QCOMPARE(functions.at(2).text(), QString("cos(x)"));
        QVERIFY(!functions.at(2).visible);
        QCOMPARE(backend.selected(), 0);

        backend.setGraphSize({300, 300});
        QVERIFY(backend.view() != view);
        backend.setGraphSize(kSize);
        QVERIFY(backend.view() == view);

        backend.exportImage();
        QCOMPARE(m_picker->asked.last(), QUrl::fromLocalFile(m_dir->filePath("theme/graph.png")));
    }

    void aSessionFromAnotherSizeKeepsItsScale() {
        QVERIFY(write(session(), R"({"version": 1, "view": {"xMin": 0, "xMax": 6, "yMin": 0, "yMax": 4,
                                                            "width": 600, "height": 400}})"));
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.setGraphSize({1200, 400});
        QCOMPARE(backend.view().xMin, -3.);
        QCOMPARE(backend.view().xMax, 9.);
        QCOMPARE(backend.view().yMax, 4.);
    }

    void aBrokenViewIsIgnored() {
        for (const QByteArray view : {R"({"xMin": 5, "xMax": 5, "yMin": 0, "yMax": 1})", R"({"xMin": 0})", "7"}) {
            QVERIFY(write(session(), R"({"version": 1, "view": )" + view + "}"));
            Backend backend(m_theme.get(), m_picker.get(), session());
            backend.setGraphSize(kSize);
            QVERIFY(backend.view() == PlotView::initial(kSize));
        }
        // Without the size it was seen at, it is taken as it is.
        QVERIFY(write(session(), R"({"version": 1, "view": {"xMin": 0, "xMax": 6, "yMin": 0, "yMax": 4}})"));
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.setGraphSize(kSize);
        QCOMPARE(backend.view().xMax, 6.);
    }

    void changesAreSavedAfterAMoment() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.addExpressions({"x"});
        QVERIFY(!QFile::exists(session()));
        QTRY_VERIFY(QFile::exists(session()));
    }

    void nothingIsWrittenWhenNothingChanged() {
        { Backend backend(m_theme.get(), m_picker.get(), session()); backend.setGraphSize(kSize); }
        QVERIFY(!QFile::exists(session()));
    }

    void expressionsAreAddedOnce() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.addExpressions({"x", "x^2"});
        backend.addExpressions({"x^3", "", " x ", "x^3", "x"});
        QStringList texts;
        for (const auto &function : backend.functions()->functions())
            texts << function.text();
        QCOMPARE(texts, (QStringList{"x", "x^2", "x^3"}));
        // The last one given, though it was there already.
        QCOMPARE(backend.selected(), 0);
    }

    void exportsAPicture() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.setGraphSize(kSize);
        backend.setPixelRatio(2);
        backend.addExpressions({"x"});
        backend.exportImage();
        QCOMPARE(m_picker->asked, QList<QUrl>{QUrl::fromLocalFile("graph.png")});

        const QString png = m_dir->filePath("one.png"), svg = m_dir->filePath("two.svg");
        emit m_picker->exportSelected(QUrl::fromLocalFile(png));
        QCOMPARE(backend.message(), QString("Exported one.png"));
        QVERIFY(!backend.messageIsError());
        QImage image(png);
        QCOMPARE(image.size(), QSize(1200, 800));
        image.setDevicePixelRatio(2); // Which a file doesn't carry.
        const PlotScene scene = backend.scene();
        QCOMPARE(image.convertToFormat(QImage::Format_ARGB32),
                 renderPlot(kSize.toSize(), scene, 2).convertToFormat(QImage::Format_ARGB32));

        emit m_picker->exportSelected(QUrl::fromLocalFile(svg));
        QCOMPARE(backend.message(), QString("Exported two.svg"));
        QVERIFY(QSvgRenderer(svg).isValid());
        backend.dismissMessage();
        QVERIFY(backend.message().isEmpty());
    }

    void anExportIsWhatWasAskedFor() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.setGraphSize(kSize);
        backend.setPixelRatio(2);
        backend.settleView();
        backend.addExpressions({"x^2", "sin(x)"});
        backend.pan(40, 10);
        const PlotScene scene = backend.scene();
        backend.exportImage();

        // The dialog tiles beside the window, and the graph changes meanwhile.
        backend.setGraphSize({200, 400});
        backend.setPixelRatio(1);
        backend.pan(-300, 50);
        backend.zoom(3);
        backend.toggleFunction(0);
        backend.functions()->setText(1, "cos(x)");
        backend.select(0);
        QVERIFY(write(m_dir->filePath("theme/colors.toml"), "background = \"#fafafa\"\nforeground = \"#202020\"\n"));
        QTRY_COMPARE(backend.scene().style.background, QColor("#fafafa"));

        const QString png = m_dir->filePath("one.png");
        emit m_picker->exportSelected(QUrl::fromLocalFile(png));
        QImage image(png);
        QCOMPARE(image.size(), QSize(1200, 800));
        image.setDevicePixelRatio(2);
        QCOMPARE(image.convertToFormat(QImage::Format_ARGB32),
                 renderPlot(kSize.toSize(), scene, 2).convertToFormat(QImage::Format_ARGB32));

        // Asked again, it is what the graph has become.
        backend.exportImage();
        emit m_picker->exportSelected(QUrl::fromLocalFile(png));
        QCOMPARE(QImage(png).size(), QSize(200, 400));
    }

    void aFailedExportSaysWhy() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.addExpressions({"x"});
        const auto choose = [&](const QString &name) {
            backend.exportImage();
            emit m_picker->exportSelected(QUrl::fromLocalFile(m_dir->filePath(name)));
        };

        choose("early.png"); // The graph has no size yet.
        QCOMPARE(backend.message(), QString("Could not export early.png: the graph is too large"));
        backend.setGraphSize(kSize);
        choose("graph.gif");
        QCOMPARE(backend.message(), QString("Could not export graph.gif: the name has to end in .png or .svg"));
        choose("missing/graph.png");
        QVERIFY2(backend.message().startsWith("Could not save graph.png: "), qPrintable(backend.message()));
        QVERIFY(backend.messageIsError());
        emit m_picker->failed("No portal");
        QCOMPARE(backend.message(), QString("Could not ask where to save the image: No portal"));
        emit m_picker->canceled();
        QVERIFY(backend.messageIsError());
        backend.dismissMessage();
        QVERIFY(backend.message().isEmpty());
        QVERIFY(!backend.messageIsError());
    }

    void aFailedSaveSaysSoOnce() {
        // A file where the session's folder should be.
        QVERIFY(write(m_dir->filePath("blocked"), "x"));
        Backend backend(m_theme.get(), m_picker.get(), m_dir->filePath("blocked/session.json"));
        backend.addExpressions({"x"});
        backend.flush();
        QVERIFY2(backend.message().startsWith("Could not remember your functions for next time: "), qPrintable(backend.message()));
        QVERIFY(backend.messageIsError());
        backend.dismissMessage();
        QVERIFY(backend.message().isEmpty());
        backend.addExpressions({"x^2"});
        backend.flush();
        QVERIFY(backend.message().isEmpty());

        // Works again, and then fails again: that is news.
        QVERIFY(QFile::remove(m_dir->filePath("blocked")));
        backend.flush();
        QVERIFY(QFile::exists(m_dir->filePath("blocked/session.json")));
        QVERIFY(QDir(m_dir->filePath("blocked")).removeRecursively());
        QVERIFY(write(m_dir->filePath("blocked"), "x"));
        backend.addExpressions({"x^3"});
        backend.flush();
        QVERIFY(!backend.message().isEmpty());
    }

    void curvesFollowTheTheme() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.addExpressions({"x"});
        const QColor before = backend.scene().curves.at(0).color;
        QCOMPARE(backend.curveColors().first().value<QColor>(), before);
        QCOMPARE(backend.functions()->colorCount(), int(backend.curveColors().size()));

        QSignalSpy styled(&backend, &Backend::styleChanged);
        QVERIFY(write(m_dir->filePath("theme/colors.toml"),
                      "mode = \"light\"\naccent = \"#8811aa\"\nbackground = \"#fafafa\"\nforeground = \"#202020\"\n"));
        QTRY_VERIFY(styled.count() > 0);
        const PlotScene scene = backend.scene();
        QVERIFY(scene.curves.at(0).color != before);
        QCOMPARE(scene.curves.at(0).color, backend.curveColors().first().value<QColor>());
        QCOMPARE(scene.style.background, QColor("#fafafa"));
    }

    void messagesFollowTheLanguage() {
        Backend backend(m_theme.get(), m_picker.get(), session());
        backend.setGraphSize(kSize);
        backend.exportImage();
        emit m_picker->exportSelected(QUrl::fromLocalFile(m_dir->filePath("one.png")));
        QCOMPARE(backend.message(), QString("Exported one.png"));
        QVERIFY(write(m_dir->filePath("language"), "da\n"));
        Translator translator(m_dir->filePath("language"));
        QCoreApplication::installTranslator(&translator);
        QSignalSpy told(&backend, &Backend::messageChanged);
        backend.retranslate();
        QCOMPARE(told.count(), 1);
        QCOMPARE(backend.message(), QString("Eksporterede one.png"));
        QLocale::setDefault(QLocale::c());
    }

private:
    QString session() const { return m_dir->filePath("session.json"); }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<FakeFilePicker> m_picker;
};

QTEST_MAIN(BackendTests)
#include "backend_tests.moc"
