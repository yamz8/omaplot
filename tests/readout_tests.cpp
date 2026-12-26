#include <QDir>
#include <QFile>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>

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

class FakeFilePicker : public FilePicker {
public:
    void exportImage(const QUrl &) override {}
};

const QLocale kEnglish(QLocale::English, QLocale::UnitedStates);
using Function = std::function<double(double)>;

// As far as the box is from the edges, with half a pixel for its outline.
constexpr double kMargin = 7;

PlotScene sceneOf(const Function &function, const QSizeF &size, double x = 0) {
    PlotScene scene;
    scene.view = PlotView::initial(size);
    scene.style = PlotStyle::dark();
    scene.style.font.setPixelSize(15);
    scene.locale = kEnglish;
    scene.curves = {{function, scene.style.curveColors.first(), true}};
    scene.trace = PlotTrace{0, x};
    return scene;
}

bool isIn(const QRectF &box, Qt::Corner corner, const QSizeF &size) {
    const bool right = corner == Qt::TopRightCorner || corner == Qt::BottomRightCorner;
    const bool bottom = corner == Qt::BottomLeftCorner || corner == Qt::BottomRightCorner;
    const double across = right ? size.width() - box.right() : box.left(), down = bottom ? size.height() - box.bottom() : box.top();
    return across >= 0 && across <= kMargin + 1 && down >= 0 && down <= kMargin + 1;
}

// The read-out for a pointer that moves, frame after frame, as GraphItem has it.
class Hand {
public:
    explicit Hand(const PlotScene &scene, const QSizeF &size) : m_scene(scene), m_size(size) {}
    PlotReadOut at(const QPointF &pointer) {
        m_scene.trace->pointer = pointer;
        m_scene.trace->x = m_scene.view.toValue(pointer, m_size).x();
        const auto readOut = plotReadOut(m_size, m_scene);
        if (!readOut)
            qFatal("nothing to read");
        moves += m_scene.trace->corner && *m_scene.trace->corner != readOut->corner;
        m_scene.trace->corner = readOut->corner;
        // Drawing the frame again changes nothing.
        if (plotReadOut(m_size, m_scene)->box != readOut->box)
            qFatal("the box doesn't stay where it was put");
        return *readOut;
    }
    int moves = 0;

private:
    PlotScene m_scene;
    QSizeF m_size;
};

const QList<QSizeF> kSizes{{311, 676}, {329, 460}, {789, 700}, {1600, 1000}};

} // namespace

// The box with the numbers being read: where it is, how wide it is, and whose
// numbers it has. Which function is read, and when, is up to graph_tests.
class ReadoutTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void cleanup() { close(); }

    void staysInItsCorner() {
        for (const QSizeF &size : kSizes) {
            // The mark runs along the middle, out of the way.
            Hand hand(sceneOf([](double) { return 0.; }, size), size);
            const QRectF home = hand.at({size.width() / 4, size.height() / 2}).box;
            QVERIFY(isIn(home, Qt::TopRightCorner, size));
            for (double x = 0; x <= size.width(); x += 7)
                for (double y = home.bottom() + 13; y <= size.height(); y += 23)
                    QCOMPARE(hand.at({x, y}).box, home);
            QCOMPARE(hand.moves, 0);
        }
    }

    void isAsWideForEveryValue() {
        const QList<Function> functions{[](double x) { return std::sin(x) * 3; }, [](double x) { return std::exp(x); },
                                        [](double x) { return 5 * std::exp(-x * x); }, [](double x) { return std::tan(x); },
                                        [](double x) { return 1 / x; }, [](double x) { return x * x * x; },
                                        [](double x) { return std::sqrt(x - 50); }, [](double x) { return std::floor(x); }};
        for (const QSizeF &size : kSizes) {
            for (const Function &function : functions) {
                PlotScene scene = sceneOf(function, size);
                for (const PlotView &view : {scene.view, scene.view.zoomed(1e3, {100, 100}, size), scene.view.zoomed(1e-3, {100, 100}, size)}) {
                    scene.view = view;
                    std::optional<QSizeF> extent;
                    for (double pixel = 0; pixel <= size.width(); pixel += 5) {
                        scene.trace->x = view.toValue({pixel, 0}, size).x();
                        const auto readOut = plotReadOut(size, scene);
                        if (!readOut)
                            continue;
                        QCOMPARE(readOut->box.size(), extent.value_or(readOut->box.size()));
                        extent = readOut->box.size();
                    }
                }
            }
        }
        // An ordinary function leaves room for two boxes beside the axis, as
        // narrow as the graph is in half a screen.
        const PlotScene scene = sceneOf(functions.first(), kSizes.first());
        QVERIFY(plotReadOut(kSizes.first(), scene)->box.width() < 130);
        // And one with the longest numbers still has its corner there.
        const auto longest = plotReadOut(kSizes.first(), sceneOf([](double x) { return std::exp(2 * x); }, kSizes.first()));
        QVERIFY(isIn(longest->box, Qt::TopRightCorner, kSizes.first()));
    }

    void theDigitsStandStill() {
        const QSizeF size(311, 676);
        const auto numbers = [&](double y) {
            const PlotScene scene = sceneOf([y](double) { return y; }, size, -5);
            return renderPlot(size.toSize(), scene).copy(plotReadOut(size, scene)->box.toRect().adjusted(2, 2, -2, -2));
        };
        const auto changed = [](const QImage &a, const QImage &b) {
            QRect area;
            for (int y = 0; y < a.height(); ++y)
                for (int x = 0; x < a.width(); ++x)
                    if (a.pixel(x, y) != b.pixel(x, y))
                        area |= QRect(x, y, 1, 1);
            return area;
        };
        const QFontMetricsF metrics(sceneOf({}, size).style.font);
        // Only the sign comes and goes.
        const QRect sign = changed(numbers(4.358), numbers(-4.358));
        QVERIFY(!sign.isEmpty());
        QVERIFY(sign.width() <= std::ceil(metrics.horizontalAdvance('-')) + 1);
        // And only the digit that changes does, though a 1 is narrow in many fonts.
        const QRect digit = changed(numbers(4.158), numbers(4.858));
        QVERIFY(!digit.isEmpty());
        QVERIFY(digit.width() <= std::ceil(metrics.horizontalAdvance('8')) + 2);
    }

    void neverMeetsTheNumbersOfAnAxis() {
        int checked = 0, gaps = 0, leftOut = 0;
        const auto check = [&](PlotScene &scene, const QSizeF &size) {
            const auto readOut = plotReadOut(size, scene);
            if (!readOut)
                return true;
            scene.trace->corner = readOut->corner;
            ++checked;
            gaps += !isIn(readOut->box, readOut->corner, size);
            if (!QRectF(QPointF(), size).contains(readOut->box))
                return false;
            const auto meets = [&](const PlotLabel &label) { return label.rect.intersects(readOut->box); };
            PlotScene plain = scene;
            plain.trace.reset();
            const QList<PlotLabel> all = plotAxisLabels(size, plain);
            if (std::none_of(all.begin(), all.end(), meets))
                return true;
            // Then it is left out, and in a wide graph there is always another way.
            ++leftOut;
            const QList<PlotLabel> shown = plotAxisLabels(size, scene);
            if (std::none_of(shown.begin(), shown.end(), meets) && size.width() < 330)
                return true;
            qWarning() << size << scene.view.xMin << scene.view.xMax << scene.view.yMin << scene.view.yMax << readOut->box;
            return false;
        };
        for (const QSizeF &size : kSizes) {
            for (const Function &function : {Function([](double x) { return std::sin(x) * 3; }), Function([](double x) { return std::exp(x); })}) {
                const PlotView home = PlotView::initial(size);
                for (const double zoom : {1., .35, 3e-3, 1e-7, 7., 400., 1e6}) {
                    PlotScene scene = sceneOf(function, size);
                    const PlotView view = home.zoomed(zoom, {size.width() / 2, size.height() / 2}, size);
                    // Both axes from off one side to off the other, corner by corner
                    // as a drag goes.
                    for (double x = -.7; x <= .7; x += .1) {
                        for (double y = -.7; y <= .7; y += .1) {
                            scene.view = view.panned({x * size.width(), y * size.height()}, size);
                            for (const double at : {.1, .9}) {
                                scene.trace->x = scene.view.xMin + at * (scene.view.xMax - scene.view.xMin);
                                scene.trace->pointer = QPointF(at * size.width(), size.height() * (at < .5 ? .05 : .95));
                                QVERIFY(check(scene, size));
                            }
                        }
                    }
                }
            }
        }
        QVERIFY(checked > 20000);
        // Out of its corner only where there is no other way.
        QVERIFY(gaps < checked / 100);
        // And over a number only where there is no gap either.
        QVERIFY(leftOut < checked / 1000);
    }

    void leavesNoNumberHalfCovered() {
        // The numbers of the y axis are as close as they get and too long to go
        // beside, all the way down, and too large for the box to go between two.
        const QSizeF size(311, 676);
        PlotScene scene = sceneOf([](double) { return 1000010.; }, size, -5);
        scene.style.font.setPixelSize(24);
        scene.view = {-14, 6, 1e6, 1e6 + 676 / 32.};
        PlotScene plain = scene;
        plain.trace.reset();
        const QRectF box = plotReadOut(size, scene)->box;
        const QImage image = renderPlot(size.toSize(), scene);
        const QList<PlotLabel> shown = plotAxisLabels(size, scene);
        int covered = 0;
        for (const PlotLabel &label : plotAxisLabels(size, plain)) {
            const bool isShown = std::any_of(shown.begin(), shown.end(), [&](const PlotLabel &other) { return other.rect == label.rect; });
            const bool meets = label.rect.adjusted(-2, 0, 2, 0).intersects(box);
            QCOMPARE(isShown, !meets);
            covered += meets;
            // What is left of it beside the box is only the grid.
            int ink = 0;
            const QRect area = label.rect.toAlignedRect();
            for (int y = area.top(); y <= area.bottom(); ++y)
                for (int x = area.left(); x <= area.right(); ++x)
                    ink += !box.adjusted(-1, -1, 1, 1).contains(QPointF(x, y)) && image.pixelColor(x, y).lightness() > 100;
            QCOMPARE(ink > 0, isShown);
        }
        QVERIFY(covered > 0);
    }

    // Along the limit where an axis gets in the way, a pixel to and fro moves
    // nothing.
    void anAxisAtTheLimitMovesItOnce() {
        for (const QSizeF &size : kSizes) {
            PlotScene scene = sceneOf([](double) { return 0.; }, size);
            scene.trace->x = -20;
            const PlotView home = scene.view;
            int moves = 0;
            std::optional<Qt::Corner> corner;
            for (int pan = 0; pan < size.width(); ++pan) {
                for (const int tremble : {0, 2, 0, 1, -2}) {
                    scene.view = home.panned({pan + tremble - 0., 0}, size);
                    scene.trace->x = scene.view.xMin;
                    scene.trace->corner = corner;
                    const auto readOut = plotReadOut(size, scene);
                    QVERIFY(readOut);
                    moves += corner && *corner != readOut->corner;
                    corner = readOut->corner;
                }
            }
            QCOMPARE(moves, 1);
            QCOMPARE(*corner, Qt::TopLeftCorner);
        }
    }

    void makesWayForThePointer() {
        for (const QSizeF &size : kSizes) {
            Hand hand(sceneOf([](double) { return 0.; }, size), size);
            const double middle = size.height() / 2;
            const QRectF home = hand.at({10, middle}).box;
            // Beside it, not yet.
            QCOMPARE(hand.at({home.center().x(), home.bottom() + 14}).corner, Qt::TopRightCorner);
            // Near it, over to the other side, at the same height.
            const PlotReadOut away = hand.at({home.center().x(), home.bottom() + 10});
            QCOMPARE(away.corner, Qt::TopLeftCorner);
            QCOMPARE(away.box.top(), home.top());
            // It waits there for as long as the pointer is anywhere below its corner.
            QCOMPARE(hand.at(home.center()).corner, Qt::TopLeftCorner);
            QCOMPARE(hand.at({home.center().x(), middle}).corner, Qt::TopLeftCorner);
            QCOMPARE(hand.at({home.left() - 20, middle}).corner, Qt::TopLeftCorner);
            QCOMPARE(hand.at({home.left() - 26, middle}).box, home);
            QCOMPARE(hand.moves, 2);
        }
    }

    void makesWayForTheMark() {
        // The pointer is low, and the curve passes the corner far above it.
        const QSizeF size(311, 676);
        PlotScene scene = sceneOf([](double) { return 20.; }, size);
        Hand hand(scene, size);
        QCOMPARE(hand.at({80, 600}).corner, Qt::TopRightCorner);
        QCOMPARE(hand.at({270, 600}).corner, Qt::TopLeftCorner);
        // A wave takes the mark up and down past it, and the box moves once.
        scene.curves[0].function = [](double x) { return 21 * std::sin(9 * x); };
        Hand wave(scene, size);
        for (double x = 150; x <= 311; ++x)
            wave.at({x, 330});
        QCOMPARE(wave.moves, 1);
        // Also with both of the free corners on the side the pointer is on.
        scene.view = {-23, -3, -20, 20};
        Hand side(scene, size);
        const double end = side.at({0, 330}).box.right();
        for (double x = 0; x <= end; ++x)
            side.at({x, 330});
        QCOMPARE(side.moves, 1);
    }

    void aTremblingHandMovesItOnce() {
        // The boxes of the last are so wide that the two sides overlap.
        for (const Function &function : {Function([](double) { return 0.; }), Function([](double x) { return std::exp(x); }),
                                         Function([](double x) { return std::exp(3 * x); })}) {
            for (const QSizeF &size : {kSizes.at(0), kSizes.at(1)}) {
                Hand hand(sceneOf(function, size), size);
                for (const double y : {30., size.height() - 20}) {
                    for (const int way : {1, -1}) {
                        for (int step = 0; step <= int(size.width()); step += 3) {
                            const double x = way > 0 ? step : size.width() - step;
                            hand.at({x, y});
                            hand.moves = 0;
                            for (const int tremble : {2, -2, 1, 0})
                                hand.at({std::clamp(x + tremble, 0., size.width()), y + tremble});
                            QVERIFY2(hand.moves <= 1, qPrintable(QStringLiteral("%1 times at %2, %3").arg(hand.moves).arg(x).arg(y)));
                        }
                    }
                }
            }
        }
    }

    void saysWhoseTheNumbersAre() {
        const QSizeF size(311, 676);
        PlotScene scene = sceneOf([](double x) { return x; }, size);
        scene.curves.append({[](double) { return 500.; }, scene.style.curveColors.at(1)});
        scene.trace = PlotTrace{1, 3};
        const auto readOut = plotReadOut(size, scene);
        QVERIFY(readOut);
        const QImage image = renderPlot(size.toSize(), scene);
        // Its curve and the mark are far above the view, so all there is of its
        // color is the dot in the box.
        int inside = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (image.pixelColor(x, y) == scene.curves.at(1).color) {
                    QVERIFY(readOut->box.contains(QPointF(x, y)));
                    ++inside;
                }
            }
        }
        QVERIFY(inside > 40);
        // In view, the mark is on the curve and the box has the color as well.
        scene.trace = PlotTrace{0, 3};
        QCOMPARE(renderPlot(size.toSize(), scene).pixelColor(scene.view.toPixel({3, 3}, size).toPoint()), scene.curves.at(0).color);
        // No value, no box.
        scene.curves[0].function = [](double x) { return std::sqrt(x - 50); };
        QVERIFY(!plotReadOut(size, scene));
        scene.trace.reset();
        QVERIFY(!plotReadOut(size, scene));
    }

    void theWindowHasIt() {
        for (const QString &language : {QString("en"), QString("ar")}) {
            open({"sin(x)"}, {640, 460}, {}, language);
            const QSizeF size = plot()->size();
            // The list changes sides, and the graph and its corner don't.
            QCOMPARE(plot()->mapToScene({0, 0}).x() < 100, language == "ar");
            const auto corner = [&](const QPointF &at) {
                QTest::mouseMove(m_window, plot()->mapToScene(at).toPoint());
                const PlotScene scene = plot()->scene();
                return scene.trace ? scene.trace->corner : std::nullopt;
            };
            const QRectF box = [&] {
                corner({size.width() / 4, size.height() / 2});
                return plotReadOut(size, plot()->scene())->box;
            }();
            QVERIFY(isIn(box, Qt::TopRightCorner, size));
            QVERIFY(corner(box.center()) == Qt::TopLeftCorner);
            // It takes no part in the mouse: the graph can be held under it.
            QVERIFY(corner({box.center().x(), size.height() / 2}) == Qt::TopLeftCorner);
            // Out of the graph and back in is a new start.
            QTest::mouseMove(m_window, m_window->contentItem()->mapToScene({language == "ar" ? 630. : 10., 300}).toPoint());
            QTRY_VERIFY(!plot()->scene().trace);
            QVERIFY(corner({box.center().x(), size.height() / 2}) == Qt::TopRightCorner);
            close();
        }
    }

    void isNotInAnExportedImage() {
        open({"sin(x)"}, {640, 460});
        QTest::mouseMove(m_window, plot()->mapToScene({100, 200}).toPoint());
        QVERIFY(plot()->scene().trace);
        const auto draw = [&] {
            PlotScene plain = plot()->scene();
            plain.trace.reset();
            return renderPlot(plot()->size().toSize(), plain, m_window->effectiveDevicePixelRatio());
        };
        // When Qt makes its picture of a glyph, by where in a pixel the glyph is, the
        // outlines it gives after that are up to 1/64 pixel off. The first drawing
        // makes all there are to make, and the window draws none in between.
        draw();
        const QImage expected = draw();
        m_backend->exportImage();
        const QString path = m_dir->filePath("graph.png");
        emit m_picker.exportSelected(QUrl::fromLocalFile(path));
        QTRY_VERIFY(QFile::exists(path));
        QCOMPARE(QImage(path).convertToFormat(QImage::Format_RGB32), expected.convertToFormat(QImage::Format_RGB32));
    }

    // Tests can't judge a drawing. With OMAPLOT_LOOKS set to a directory, this
    // writes the window with the pointer where the read-out has it hard.
    void looks() {
        const QString directory = qEnvironmentVariable("OMAPLOT_LOOKS");
        if (directory.isEmpty())
            return;
        // The desktop's font, which offscreen there is no way to learn.
        const QFont font = QGuiApplication::font();
        if (const QString family = qEnvironmentVariable("OMAPLOT_LOOKS_FONT"); !family.isEmpty()) {
            QFont desktop(family);
            desktop.setPixelSize(15);
            QGuiApplication::setFont(desktop);
        }
        const auto restore = qScopeGuard([&] { QGuiApplication::setFont(font); });
        const QStringList usual{"x^2 / 4 - 6", "4 sin(x)/x", "e^(-x^2)*5", "sin(x)*3"};
        const QStringList many = usual + QStringList{"sqrt(x-50)", "e^x", "max(0, sin(x)) + floor(x/2)", "tan(x)"};
        // Where the pointer is: a share of the graph across, and down.
        struct Case {
            QString name;
            QStringList functions;
            int selected;
            PlotView view; // An empty range keeps the first view's, or its proportions.
            QPointF pointer;
            QString language = "en";
        };
        const PlotView first{0, 0, 0, 0};
        const QList<Case> cases{
            {"curve", usual, 3, first, {.285, .434}},
            {"exp", {usual[0], usual[1], many[5]}, 2, first, {.285, .5}},
            {"tan", many, 7, first, {.476, .505}},
            {"near-corner", usual, 0, first, {.93, .06}},
            {"offscreen", many, 1, {-.535, -.425, -.12, .12}, {.48, .5}},
            {"offscreen-huge", many, 5, {10, 30, -20, 20}, {.6, .4}},
            {"y-axis-off-right", usual, 0, {-23, -3, -5, 35}, {.5, .5}},
            {"y-axis-off-left", usual, 0, {3, 23, -5, 35}, {.5, .5}},
            {"x-axis-off-top", usual, 0, {-10, 10, -45, -5}, {.4, .1}},
            {"both-off-top-right", usual, 0, {-23, -3, -45, -5}, {.5, .1}},
            {"y-axis-under-corner", usual, 3, {-16, 4, -20, 20}, {.4, .45}},
            {"zoomed-out", usual, 0, {-4e7, 6e7, -3e7, 3.4e7}, {.6, .4}},
            {"tiny", {usual[0], usual[1], many[5]}, 2, first, {.03, .5}},
            {"longest", {"e^(2x)"}, 0, first, {.6, .5}},
            {"narrow-gap", {"e^(2x)"}, 0, {-11.9, 8.1, -21, 22}, {.2, .5}},
            {"longest-near-corner", {"e^(2x)"}, 0, first, {.9, .07}},
            {"mirrored", usual, 3, first, {.285, .434}, "ar"},
            {"danish", usual, 3, first, {.285, .434}, "da"},
            {"persian", {"e^x"}, 0, first, {.03, .5}, "fa"},
        };
        const QHash<QString, QString> themes{{"user", QDir::homePath() + "/.local/state/omarchy/current/theme/colors.toml"},
                                             {"light", QDir::homePath() + "/omarchy/themes/catppuccin-latte/colors.toml"},
                                             {"dark", QString()}};
        const QString only = qEnvironmentVariable("OMAPLOT_LOOKS_ONLY");
        for (const QSize &size : {QSize(622, 676), QSize(640, 460), QSize(1100, 700)}) {
            for (auto theme = themes.begin(); theme != themes.end(); ++theme) {
                for (const Case &look : cases) {
                    // The hard ones are as hard in every theme.
                    if (theme.key() != "user" && look.name != "curve" && look.name != "offscreen")
                        continue;
                    const QString name = QStringLiteral("%1-%2-%3x%4").arg(look.name, theme.key()).arg(size.width()).arg(size.height());
                    if (!only.isEmpty() && !name.contains(QRegularExpression(only)))
                        continue;
                    open(look.functions, size, theme.value(), look.language);
                    if (look.view.xMax > look.view.xMin)
                        go(look.view);
                    m_backend->select(look.selected);
                    m_backend->comeToRest();
                    const QPointF on(look.pointer.x() * plot()->width(), look.pointer.y() * plot()->height());
                    const QPoint at = plot()->mapToScene(on).toPoint();
                    QTest::mouseMove(m_window, at - QPoint(3, 0));
                    QTest::mouseMove(m_window, at);
                    QTest::qWait(250);
                    QImage image = m_window->grabWindow();
                    drawPointer(image, at);
                    QVERIFY(image.save(directory + "/" + name + ".png"));
                    close();
                }
            }
        }
    }

private:
    // The real window, in a theme's colors file and a language.
    void open(const QStringList &expressions, const QSize &size, const QString &colors = {}, const QString &language = "en") {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(QDir(m_dir->path()).mkpath("theme"));
        if (!colors.isEmpty())
            QVERIFY(QFile::copy(colors, m_dir->filePath("theme/colors.toml")));
        QVERIFY(write(m_dir->filePath("language"), language.toUtf8()));
        m_translator.reset(new Translator(m_dir->filePath("language")));
        QCoreApplication::installTranslator(m_translator.get());
        m_theme.reset(new Theme(m_dir->path()));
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
        // A tiling desktop makes a window smaller than it asks to be.
        m_window->setMinimumSize({1, 1});
        m_window->resize(size);
        QVERIFY(QTest::qWaitForWindowExposed(m_window));
        QTRY_COMPARE(m_window->size(), size);
        QTest::qWait(100); // Until the window has settled at its size.
        m_backend->settleView();
        QVERIFY(plot());
    }

    void close() {
        m_engine.reset();
        m_window = nullptr;
        m_backend.reset();
        m_theme.reset();
        m_translator.reset();
        QLocale::setDefault(kEnglish);
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
        const QStringList warnings = std::exchange(m_warnings, {});
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    // By hand, as the user gets there.
    void go(const PlotView &to) {
        const PlotView from = m_backend->view();
        const QSizeF size = m_backend->graphSize();
        const QPointF middle(size.width() / 2, size.height() / 2);
        m_backend->zoomAt((from.xMax - from.xMin) / (to.xMax - to.xMin), middle.x(), middle.y(), true, false);
        m_backend->zoomAt((from.yMax - from.yMin) / (to.yMax - to.yMin), middle.x(), middle.y(), false, true);
        const QPointF by = middle - m_backend->view().toPixel({(to.xMin + to.xMax) / 2, (to.yMin + to.yMax) / 2}, size);
        m_backend->drag(by.x(), by.y());
    }

    // A grabbed window has no pointer in it, and where it is matters here.
    static void drawPointer(QImage &image, const QPointF &at) {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(at);
        const QPolygonF arrow{QPointF(0, 0), {0, 16}, {4, 12.5}, {6.5, 18.5}, {9, 17.5}, {6.5, 11.5}, {11.5, 11.5}};
        painter.setPen(QPen(Qt::white, 1.2));
        painter.setBrush(Qt::black);
        painter.drawPolygon(arrow);
    }

    GraphItem *plot() const { return m_window->findChild<GraphItem *>("graphItem"); }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<Translator> m_translator;
    FakeFilePicker m_picker;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow *m_window = nullptr;
    QStringList m_warnings;
};

QTEST_MAIN(ReadoutTests)
#include "readout_tests.moc"
