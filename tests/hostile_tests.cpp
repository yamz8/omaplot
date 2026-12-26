// What no one would type on purpose: noise, damaged files, and views at the edge
// of what a double can hold. Seeded, so a failure comes back on the next run.

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QProcess>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <ctime>
#include <limits>
#include <memory>

#include "backend.h"
#include "curvepick.h"
#include "expression.h"
#include "filepicker.h"
#include "fit.h"
#include "functionlist.h"
#include "plot.h"
#include "session.h"
#include "theme.h"

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();
const QSizeF kSize(600, 400);

// The processor time spent, in milliseconds. By the clock on the wall a test would
// fail whenever enough else is running.
class WorkTimer {
public:
    void start() { m_start = std::clock(); }
    qint64 elapsed() const { return qint64(std::clock() - m_start) * 1000 / CLOCKS_PER_SEC; }
    qint64 restart() {
        const qint64 spent = elapsed();
        start();
        return spent;
    }

private:
    std::clock_t m_start = std::clock();
};

// How much of it something may take. Generous, to catch what takes a hundred times
// as long and not a slower machine.
#ifdef __SANITIZE_ADDRESS__
constexpr qint64 kPatience = 60000;
#else
constexpr qint64 kPatience = 5000;
#endif

// More rounds of everything random, for a longer hunt than every build needs.
int rounds(int usual) { return usual * std::max(1, qEnvironmentVariableIntValue("OMAPLOT_HOSTILE_ROUNDS")); }

class NoFilePicker : public FilePicker {
public:
    void exportImage(const QUrl &) override {}
};

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

template<typename List> auto pick(QRandomGenerator &random, const List &list) { return list.at(random.bounded(int(list.size()))); }

// The app's own words and signs, in any order.
QString soup(QRandomGenerator &random, int length) {
    static const QStringList tokens{
        "x", "x", "x", "1", "2", "0", ".5", "1e400", "1e-400", "1e308", "3.", "(", "(", ")", ")", "|", "|", "+", "-", "*",
        "/", "^", "**", ",", "=", "y=", "f(x)=", " ", "sin", "cos ", "tan(", "ln", "log2", "log10 ", "atan2(", "min(", "max(",
        "mod(", "hypot(", "pow(", "sqrt", "√", "∛", "π", "τ", "e", "pi", "−", "–", "·", "÷", "²", "³", "⁻¹", "⁻", "⁹⁹⁹", "floor(",
        "e^", "exp(", "sign ", "round(", ".", "..", "2e", "2e-", "\u00a0", "😀", "é"};
    QString text;
    for (int i = 0; i < length; ++i)
        text += pick(random, tokens);
    return text;
}

QString noise(QRandomGenerator &random, int length) {
    QString text;
    for (int i = 0; i < length; ++i)
        text += QChar(ushort(random.bounded(2) ? random.bounded(0x80) : random.bounded(0x10000)));
    return text;
}

// Whether a graph can be drawn of it at all. A resize may carry a view a little
// past the limits that isValid() holds a range from outside to.
bool isSound(const PlotView &view) {
    for (const double edge : {view.xMin, view.xMax, view.yMin, view.yMax})
        if (!std::isfinite(edge))
            return false;
    return view.xMax > view.xMin && view.yMax > view.yMin;
}

QByteArray describe(const PlotView &view) {
    return QStringLiteral("x %1 to %2, y %3 to %4").arg(view.xMin, 0, 'g', 17).arg(view.xMax, 0, 'g', 17)
        .arg(view.yMin, 0, 'g', 17).arg(view.yMax, 0, 'g', 17).toUtf8();
}

PlotScene sceneOf(const QStringList &texts, const PlotView &view) {
    PlotScene scene;
    scene.view = view;
    scene.style = PlotStyle::dark();
    for (const QString &text : texts)
        scene.curves.append({[expression = Expression::parse(text)](double x) { return expression.evaluate(x); }, Qt::red});
    return scene;
}

} // namespace

class HostileTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        QVERIFY(QDir(m_dir->path()).mkpath("theme"));
        m_theme = std::make_unique<Theme>(m_dir->path());
    }

    // ---- Expressions

    void theParserTakesAnything() {
        QRandomGenerator random(1);
        const QList<double> xs{0, -0., 1, -2.5, 1e-320, 1e308, -1e308, kInfinity, -kInfinity, qQNaN()};
        for (int i = 0; i < rounds(20000); ++i) {
            const int length = random.bounded(1, 24);
            const QString text = i % 4 ? soup(random, length) : noise(random, length);
            const Expression expression = Expression::parse(text);
            const QByteArray shown = text.toUtf8();
            QCOMPARE(expression.text(), text);
            QVERIFY2(expression.isValid() + expression.hasError() + expression.isEmpty() == 1, shown);
            QVERIFY2(expression.hasError() != expression.errorText().isEmpty(), shown);
            QVERIFY2(expression.errorPosition() >= 0 && expression.errorLength() >= 0
                         && expression.errorPosition() + expression.errorLength() <= text.size(), shown);
            const Expression closed = expression.closed();
            QVERIFY2(!(expression.isValid() && closed.isValid()), shown);
            for (const double x : xs) {
                expression.evaluate(x);
                closed.evaluate(x);
            }
        }
    }

    void aPasteOfAnySizeIsReadAtOnce_data() {
        QTest::addColumn<QString>("text");
        const int size = 1000000;
        for (const char *piece : {"(", "|", ")", "x", "1", "1 ", "-", "x+", "x^", "sin ", "sin(", "sin(x)+", "max(1,", "√", "x²", "e^",
                                  "²", "a", "log2", " ", "=", ".", "1.5*x-", "|x|", "(x)", "😀"})
            QTest::newRow(piece) << QString::fromUtf8(piece).repeated(size / QString::fromUtf8(piece).size()) + "x";
        QTest::newRow("dense") << QString("sin(999x)+").repeated(390) + "x"; // about as much as is let through
        QRandomGenerator random(2);
        QTest::newRow("soup") << soup(random, size / 2);
        QTest::newRow("noise") << noise(random, size);
    }
    void aPasteOfAnySizeIsReadAtOnce() {
        QFETCH(QString, text);
        WorkTimer timer;
        timer.start();
        const Expression expression = Expression::parse(text);
        expression.closed();
        expression.errorText();
        const qint64 parsing = timer.restart();
        // What it costs to draw is bounded too, not only to read.
        sampleCurve([&](double x) { return expression.evaluate(x); }, {}, {1600, 1000});
        const qint64 sampling = timer.elapsed();
        QVERIFY2(parsing < kPatience, QByteArray::number(parsing));
        QVERIFY2(sampling < kPatience, QByteArray::number(sampling));
    }

    // ---- Drawing

    void anyCurveInAnyViewIsDrawn() {
        const QStringList texts{"tan(1e9x)", "sin(1/x)", "1/(x-x)", "0/0", "1e308*x", "1e308*x*x", "x^x^x", "tan(x)", "1/sin(1000x)",
                                "floor(1e6x)", "mod(x,1e-9)", "sqrt(-1)", "1/x", "sin(1e300x)", "x*1e-300", "ln(x)", "e^e^x",
                                "sign(sin(1/x))/x", "max(sqrt(x), 1/x)", "tan(1/x)*1e12", "1e-320", "1e400", "-1e400*x"};
        QList<PlotView> views{{}};
        for (const double span : {1e-9, 1e-3, 1e9})
            for (const double center : {0., 1e-300, span * 50, -span * 1e4, 1e11}) {
                const PlotView view{center - span / 2, center + span / 2, center - span / 2, center + span / 2};
                if (view.isValid())
                    views << view << PlotView{view.xMin, view.xMax, -1, 1} << PlotView{-1, 1, view.yMin, view.yMax};
            }
        // Nothing should ask for these, but nothing should fall over on them either.
        views << PlotView{-1e300, 1e300, -1e300, 1e300} << PlotView{-1e-300, 1e-300, -1e-300, 1e-300}
              << PlotView{-1.7e308, 1.7e308, -1.7e308, 1.7e308} << PlotView{1, 1, 1, 1} << PlotView{1, -1, 1, -1}
              << PlotView{qQNaN(), 1, 0, qQNaN()} << PlotView{0, kInfinity, -kInfinity, 0};
        for (const QSizeF &size : {QSizeF(120, 80), QSizeF(1, 1), QSizeF(.25, 300), QSizeF(300, .25), QSizeF(0, 0)}) {
            for (const PlotView &view : std::as_const(views)) {
                PlotScene scene = sceneOf(texts, view);
                scene.curves.last().ghost = true;
                scene.curves.first().selected = true;
                scene.trace = PlotTrace{0, view.xMin / 2 + view.xMax / 2, QPointF(size.width() / 2, size.height() / 2)};
                QImage image(size.toSize().expandedTo({1, 1}), QImage::Format_ARGB32_Premultiplied);
                QPainter painter(&image);
                paintPlot(painter, size, scene);
                for (int curve = 0; curve < texts.size(); ++curve) {
                    scene.trace->curve = curve;
                    plotReadOut(size, scene);
                    const auto &function = scene.curves.at(curve).function;
                    if (!isSound(view))
                        continue;
                    if (const auto hit = hitCurve(0, function, view, size, {size.width() / 2, size.height() / 2}, kCurveHold))
                        QVERIFY(std::isfinite(hit->x) && std::isfinite(hit->distance));
                    if (std::isinf(view.xMax - view.xMin))
                        continue;
                    for (const QPolygonF &line : sampleCurve(function, view, size))
                        for (const QPointF &point : line)
                            QVERIFY2(std::isfinite(point.x()) && std::isfinite(point.y()), describe(view) + texts.at(curve).toUtf8());
                    const PlotView fitted = fitView(view, {scene.curves.at(curve)}, size);
                    QVERIFY2(fitted.isValid(), describe(view) + " fitted " + describe(fitted));
                }
                QVERIFY(fitView(view, scene.curves, size).isValid());
            }
        }
    }

    // The work for one frame stays bounded whatever the curve does.
    void aPaintTakesAMoment_data() {
        QTest::addColumn<QString>("text");
        for (const char *text : {"tan(1e9x)", "sin(1/x)", "1/(x-x)", "tan(100x)", "tan(20x)", "1/sin(300x)", "sin(1000x)+1/x", "x^x^x",
                                 "floor(1000x)", "mod(1000x,7)", "tan(x^3)", "1/sin(x^2)", "sqrt(sin(1000x))", "ln(sin(300x))"})
            QTest::newRow(text) << QString(text);
    }
    void aPaintTakesAMoment() {
        QFETCH(QString, text);
        const PlotScene scene = sceneOf({text}, PlotView::initial({1600, 1000}));
        WorkTimer timer;
        timer.start();
        QVERIFY(!renderPlot({1600, 1000}, scene).isNull());
        fitView(scene.view, scene.curves, {1600, 1000});
        QVERIFY2(timer.elapsed() < kPatience, QByteArray::number(timer.elapsed()));
    }

    void fittingManyCurvesTakesAMoment() {
        QStringList texts;
        for (int i = 0; i < 1000; ++i)
            texts << QString("%1*sin(%2x)+%3").arg(std::pow(1.01, i)).arg(i + 1).arg(i * i);
        const PlotScene scene = sceneOf(texts, {});
        WorkTimer timer;
        timer.start();
        QVERIFY(fitView(scene.view, scene.curves, kSize).isValid());
        QVERIFY2(timer.elapsed() < kPatience, QByteArray::number(timer.elapsed()));
    }

    // ---- The session file

    void aDamagedSessionOpens() {
        const QString path = m_dir->filePath("session.json");
        NoFilePicker picker;
        const QByteArray good = QJsonDocument(QJsonObject{
            {"version", 1}, {"exportFolder", "/tmp"},
            {"functions", QJsonArray{QJsonObject{{"text", "sin(x)"}, {"color", 1}, {"visible", true}},
                                     QJsonObject{{"text", "(x"}, {"color", 0}, {"visible", false}}}},
            {"view", QJsonObject{{"xMin", -3}, {"xMax", 3}, {"yMin", -2}, {"yMax", 2}, {"width", 600}, {"height", 400}}},
        }).toJson();
        const QList<QByteArray> values{"null", "true", "-1", "1e308", "-1e308", "1e-320", "1e400", "0", "99999999999", "\"\"", "\"x\"",
                                       "[]", "{}", "[[[]]]", "{\"text\":7}", "1.5", "[{\"text\":\"x\",\"color\":-9}]"};
        QRandomGenerator random(3);
        for (int i = 0; i < rounds(1000); ++i) {
            QByteArray bytes = good;
            if (i < good.size()) {
                bytes.truncate(i);
            } else if (i % 3) {
                // Another value for one of the keys.
                QList<int> colons;
                for (int at = 0; at < bytes.size(); ++at)
                    if (bytes.at(at) == ':')
                        colons << at;
                const int from = pick(random, colons) + 1;
                int to = from, depth = 0;
                for (; to < bytes.size(); ++to) {
                    const char c = bytes.at(to);
                    if (depth == 0 && (c == ',' || c == '}'))
                        break;
                    depth += (c == '{' || c == '[') - (c == '}' || c == ']');
                }
                bytes.replace(from, to - from, pick(random, values));
            } else {
                for (int flips = random.bounded(1, 6); flips > 0; --flips)
                    bytes[random.bounded(int(bytes.size()))] = char(random.bounded(256));
            }
            QFile::remove(path + ".bad");
            QVERIFY(write(path, bytes));
            Backend backend(m_theme.get(), &picker, path);
            for (const QSizeF &size : {QSizeF(1, 1), kSize, QSizeF(4000, 100)}) {
                backend.setGraphSize(size);
                QVERIFY2(isSound(backend.view()), bytes + describe(backend.view()));
                // Not merely finite, but somewhere the keys lead out of.
                const PlotView before = backend.view();
                backend.zoom(1.5);
                backend.zoom(1 / 1.5);
                backend.zoom(1 / 1.5);
                QVERIFY2(backend.view() != before, bytes + describe(before));
            }
            backend.settleView();
            backend.fitFunctions();
            backend.flush();
            // It wasn't one of ours any more, so it is still there to recover.
            if (QJsonDocument::fromJson(bytes).object().value("version").toInt() != 1)
                QCOMPARE(read(path + ".bad"), bytes);
        }
    }

    // A file that can be read, but not all of it, is not saved over either.
    void whatCannotBeReadIsKept_data() {
        QTest::addColumn<QByteArray>("functions");
        QTest::addColumn<int>("left");
        QTest::addColumn<bool>("kept");
        QTest::newRow("fine") << QByteArray("[{\"text\": \"x\"}, {\"text\": \"((\"}]") << 2 << false;
        QTest::newRow("a blank row") << QByteArray("[{\"text\": \"x\"}, {\"text\": \" \"}]") << 1 << false;
        QTest::newRow("none") << QByteArray("[]") << 0 << false;
        QTest::newRow("not a list") << QByteArray("{\"text\": \"x\"}") << 0 << true;
        QTest::newRow("a bare text") << QByteArray("[{\"text\": \"x\"}, \"x^2\"]") << 1 << true;
        QTest::newRow("too many") << "[" + QByteArray("{\"text\": \"x\"},").repeated(FunctionList::kMaxLoaded) + "{\"text\": \"x\"}]"
                                  << FunctionList::kMaxLoaded << true;
    }
    void whatCannotBeReadIsKept() {
        QFETCH(QByteArray, functions);
        const QString path = m_dir->filePath("session.json");
        const QByteArray bytes = "{\"version\": 1, \"functions\": " + functions + "}";
        QVERIFY(write(path, bytes));
        NoFilePicker picker;
        {
            Backend backend(m_theme.get(), &picker, path);
            QTEST(backend.functions()->count(), "left");
        }
        QTEST(QFile::exists(path + ".bad"), "kept");
        QCOMPARE(read(QFile::exists(path + ".bad") ? path + ".bad" : path), bytes);
        QTEST(Backend(m_theme.get(), &picker, path).functions()->count(), "left");
    }

    // What could be read is back in the file's place without a change to wait
    // for: a window that is ended by force before the first one saves nothing.
    void whatCouldBeReadIsSavedAtOnce() {
        const QString path = m_dir->filePath("session.json");
        QVERIFY(write(path, "{\"version\": 1, \"functions\": [{\"text\": \"x\"}, \"x^2\"]}"));
        NoFilePicker picker;
        Backend backend(m_theme.get(), &picker, path);
        QVERIFY(QFile::exists(path + ".bad"));
        QTRY_VERIFY(QFile::exists(path));
        QCOMPARE(QJsonDocument::fromJson(read(path)).object()["functions"].toArray().size(), 1);
    }

    void aHugeSessionOpens() {
        const QString path = m_dir->filePath("session.json");
        NoFilePicker picker;
        QJsonArray functions{QJsonObject{{"text", QString("x+").repeated(1000000) + "x"}}};
        for (int i = 0; i < 5000; ++i)
            functions << QJsonObject{{"text", QString("%1x + %2").arg(i % 7).arg(i)}};
        QVERIFY(write(path, QJsonDocument(QJsonObject{{"version", 1}, {"functions", functions}}).toJson()));
        WorkTimer timer;
        timer.start();
        Backend backend(m_theme.get(), &picker, path);
        backend.setGraphSize(kSize);
        backend.settleView();
        QCOMPARE(backend.functions()->count(), FunctionList::kMaxLoaded);
        renderPlot(kSize.toSize(), backend.scene());
        backend.fitFunctions();
        QVERIFY2(timer.elapsed() < kPatience, QByteArray::number(timer.elapsed()));
    }

    void aFolderInTheWayIsKept() {
        const QString path = m_dir->filePath("session.json");
        QVERIFY(QDir().mkpath(path));
        QVERIFY(write(path + "/precious", "yes"));
        NoFilePicker picker;
        Backend backend(m_theme.get(), &picker, path);
        backend.addExpressions({"x"});
        backend.flush();
        QVERIFY(backend.message().isEmpty());
        QCOMPARE(read(path + ".bad/precious"), "yes");
        QCOMPARE(Backend(m_theme.get(), &picker, path).functions()->count(), 1);
    }

    // ---- The view

    void theViewNeverBreaks() {
        const QString path = m_dir->filePath("session.json");
        NoFilePicker picker;
        QRandomGenerator random(4);
        const QStringList texts{"tan(x)", "1/x", "1e308*x", "1e-300*x", "sqrt(-1)", "e^e^x", "1e12+x", "sin(1/x)", "1e9", "0"};
        const QList<double> amounts{0, 1, -1, 300, -300, 1e6, -1e6, 1e308, -1e308, 1e-300, kInfinity, -kInfinity, qQNaN()};
        const QList<double> factors{.5, 2, .001, 1000, 1e300, 1e-300, 0, -1, kInfinity, qQNaN(), 1.0000001};
        const QList<QSizeF> sizes{{600, 400}, {100, 100}, {1600, 1000}, {4000, 100}, {100, 2000}, {0, 0}, {-5, 5}};
        for (int walk = 0; walk < rounds(20); ++walk) {
            QFile::remove(path);
            auto backend = std::make_unique<Backend>(m_theme.get(), &picker, path);
            backend->setGraphSize(kSize);
            backend->settleView();
            backend->addExpressions({pick(random, texts), pick(random, texts)});
            const int lean = random.bounded(3); // Some walks only ever go in, or out.
            for (int step = 0; step < 300; ++step) {
                const int what = random.bounded(12);
                switch (what) {
                case 0: backend->pan(pick(random, amounts), pick(random, amounts)); break;
                case 1: backend->drag(pick(random, amounts), pick(random, amounts)); break;
                case 2: backend->fitFunctions(); break;
                case 3: if (step % 7 == 0) backend->resetView(); break;
                case 4: backend->functions()->undo(); break;
                case 5: backend->functions()->redo(); break;
                case 6: backend->setGraphSize(pick(random, sizes)); break;
                case 7: backend->mark(); backend->zoom(2); backend->fitFunctions(); backend->rewind(); break;
                case 8: backend->zoomAt(pick(random, factors), pick(random, amounts), pick(random, amounts), random.bounded(2), random.bounded(2)); break;
                default:
                    for (int i = 0; i < 20; ++i)
                        backend->zoom(lean == 0 ? 1.5 : lean == 1 ? 1 / 1.5 : random.bounded(2) ? 1.5 : 1 / 1.5);
                }
                QVERIFY2(isSound(backend->view()), QByteArray::number(what) + ": " + describe(backend->view()));
                if (step % 50)
                    continue;
                // What is saved is what the next launch shows.
                backend->flush();
                const QJsonValue saved = QJsonDocument::fromJson(read(path)).object().value("view");
                if (!saved.isObject())
                    continue;
                Backend next(m_theme.get(), &picker, path);
                next.setGraphSize(QSizeF(saved["width"].toDouble(), saved["height"].toDouble()));
                const PlotView view{saved["xMin"].toDouble(), saved["xMax"].toDouble(), saved["yMin"].toDouble(), saved["yMax"].toDouble()};
                QVERIFY2(std::abs(next.view().xMin - view.xMin) <= 1e-9 * (view.xMax - view.xMin) + 1e-15 * std::abs(view.xMin)
                             && std::abs(next.view().yMax - view.yMax) <= 1e-9 * (view.yMax - view.yMin) + 1e-15 * std::abs(view.yMax),
                         "saved " + describe(view) + ", opened " + describe(next.view()));
            }
        }
    }

    // Widening the window at the limit shows more than can be zoomed out to, and
    // a view moved from there was forgotten by the next launch.
    void aViewPastTheLimitIsRemembered() {
        const QString path = m_dir->filePath("session.json");
        NoFilePicker picker;
        PlotView view;
        {
            Backend backend(m_theme.get(), &picker, path);
            backend.setGraphSize(kSize);
            for (int i = 0; i < 200; ++i)
                backend.zoom(1 / 1.2);
            backend.setGraphSize({1800, 400});
            backend.zoom(1.1);
            view = backend.view();
            QVERIFY(!view.isValid());
        }
        Backend backend(m_theme.get(), &picker, path);
        QCOMPARE(backend.view(), view);
    }

    void aPictureTooLargeForMemoryIsRefused() {
        QVERIFY(renderPlot({32767, 32767}, sceneOf({"x"}, {})).isNull());
        QProcess process;
        process.start(OMAPLOT_BINARY, {"render", "x", "-o", m_dir->filePath("a.png"), "--size", "32767x32767"});
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitCode(), 1);
        QVERIFY(process.readAllStandardError().contains("--size"));
        QVERIFY(!QFile::exists(m_dir->filePath("a.png")));
    }

    void outputThatCannotBeWrittenIsAFailure() {
        if (!QFile::exists("/dev/full"))
            QSKIP("Needs /dev/full.");
        QProcess process;
        process.setStandardOutputFile("/dev/full");
        process.start(OMAPLOT_BINARY, {"eval", "x", "--x", "1"});
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitCode(), 1);
    }

    // ---- Undo

    // Two lists go through the same, except that one also does things between a
    // mark and a rewind. They must not be told apart by anything after.
    void historyHoldsTogether() {
        QRandomGenerator random(5);
        const QStringList texts{"", " ", "x", "sin(x)", "sin(", "x^2", "1/0", "2x"};
        for (int walk = 0; walk < rounds(400); ++walk) {
            FunctionList list, twin;
            int place = 0; // What the jumps move about.
            const auto state = [&](const FunctionList &of) {
                return QJsonDocument(of.toJson()).toJson(QJsonDocument::Compact) + (of.canUndo() ? " undo" : "") + (of.canRedo() ? " redo" : "")
                    + (&of == &list ? " " + QByteArray::number(place) : QByteArray());
            };
            const auto jump = [&](FunctionList &on, int to) {
                if (&on == &list) {
                    const int from = place;
                    place = to;
                    on.recordJump([&place, from, to](bool forward) { place = forward ? to : from; });
                } else {
                    on.recordJump([](bool) {});
                }
            };
            QByteArrayList log;
            const int steps = random.bounded(5, 60);
            for (int step = 0; step < steps; ++step) {
                const int what = random.bounded(12), row = random.bounded(-1, list.count() + 1), to = random.bounded(100);
                const QString text = pick(random, texts);
                log << QByteArray::number(what) + "@" + QByteArray::number(row) + "'" + text.toUtf8() + "'";
                for (FunctionList *on : {&list, &twin}) {
                    switch (what) {
                    case 0: on->add(text); break;
                    case 1: on->add(); break;
                    case 2: on->remove(row); break;
                    case 3: case 4: case 5: on->setText(row, text); break;
                    case 6: on->setVisible(row, to % 2); break;
                    case 7: on->endEdit(); break;
                    case 8: on->undo(); break;
                    case 9: on->redo(); break;
                    case 10: jump(*on, to); break;
                    }
                }
                if (what == 11) {
                    const int before = place;
                    list.mark();
                    for (int i = random.bounded(6); i > 0; --i) {
                        if (random.bounded(2))
                            jump(list, random.bounded(100));
                        else
                            list.setVisible(random.bounded(-1, list.count() + 1), random.bounded(2));
                    }
                    list.rewind();
                    place = before; // The window takes the view back itself.
                    // Which ends a stretch of typing.
                    twin.endEdit();
                    list.endEdit();
                }
                const QByteArray told = log.join(' ');
                QCOMPARE(list.toJson(), twin.toJson());
                QVERIFY2(list.canUndo() == twin.canUndo() && list.canRedo() == twin.canRedo(), told);
                if (random.bounded(8))
                    continue;
                // All the way back and forth, by way of the same states.
                QByteArrayList back, forth;
                int undone = 0;
                back << state(list);
                while (list.canUndo()) {
                    list.undo();
                    back << state(list);
                    ++undone;
                }
                QVERIFY2(list.count() == 0, told);
                forth << back.takeLast();
                for (; undone > 0; --undone) {
                    QVERIFY2(state(list) == forth.last(), told);
                    list.redo();
                    QVERIFY2(state(list) == back.last(), told + "\n" + state(list) + "\n" + back.last());
                    forth << back.takeLast();
                }
                // Undo ended the typing in this one.
                twin.endEdit();
                list.endEdit();
            }
        }
    }

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Theme> m_theme;
};

QTEST_MAIN(HostileTests)
#include "hostile_tests.moc"
