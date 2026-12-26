// Drives the built omaplot as a script or an agent would: no display, and
// nothing of the user's within reach.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QXmlStreamReader>

#include <cmath>
#include <memory>

#include "expression.h"
#include "fit.h"

namespace {

struct Result {
    int code = -1;
    QString out, err;
};

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly)
        && file.write(contents) == contents.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Whether enough of the picture is this color to be a curve in it.
bool shows(const QImage &image, const QColor &color) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            count += image.pixelColor(x, y).rgb() == color.rgb();
    return count > image.width() / 4;
}

PlotCurve curve(const char *text) {
    const Expression expression = Expression::parse(text);
    return {[expression](double x) { return expression.evaluate(x); }, Qt::red};
}

PlotView fitted(const QList<const char *> &texts, double xMin = -10, double xMax = 10) {
    QList<PlotCurve> curves;
    for (const char *text : texts)
        curves << curve(text);
    return fitView({xMin, xMax, -7, 7}, curves, {1200, 800});
}

} // namespace

class CliTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        QVERIFY(QDir().mkpath(path("home")));
        QVERIFY(QDir().mkpath(path("runtime")));
        QVERIFY(QFile::setPermissions(path("runtime"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        m_environment = QProcessEnvironment::systemEnvironment();
        for (const char *name : {"QT_QPA_PLATFORM", "WAYLAND_DISPLAY", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE",
                                 "OMARCHY_LOOK_SCREENSHOT", "OMARCHY_LOOK_KEYS", "OMARCHY_LOOK_SIZE"})
            m_environment.remove(name);
        // Qt's messages go to the journal where there is one, unless told.
        m_environment.insert("QT_FORCE_STDERR_LOGGING", "1");
        // Qt has something to say about a locale without UTF-8, as a build may have.
        m_environment.insert("LC_ALL", "C.UTF-8");
        m_environment.insert("HOME", path("home"));
        m_environment.insert("XDG_CONFIG_HOME", path("home/.config"));
        m_environment.insert("XDG_DATA_HOME", path("home/.local/share"));
        m_environment.insert("XDG_STATE_HOME", path("home/.local/state"));
        m_environment.insert("XDG_CACHE_HOME", path("home/.cache"));
        m_environment.insert("XDG_RUNTIME_DIR", path("runtime"));
    }

    void showsHelpAndVersion() {
        const Result help = run({"--help"});
        QCOMPARE(help.code, 0);
        QCOMPARE(help.err, QString());
        for (const char *command : {"open", "check", "eval", "render", "skill"})
            QVERIFY2(help.out.contains(command), command);
        QCOMPARE(run({"-h"}).out, help.out);
        QCOMPARE(run({"help"}).out, help.out);

        const Result version = run({"--version"});
        QCOMPARE(version.code, 0);
        QVERIFY2(version.out.startsWith("omaplot 0."), qPrintable(version.out));
    }

    void showsHelpForEachCommand() {
        for (const QString command : {"open", "check", "eval", "render", "skill", "help"}) {
            const Result help = run({command, "--help"});
            QCOMPARE(help.code, 0);
            QVERIFY2(help.out.startsWith("Usage: omaplot " + command), qPrintable(help.out));
            QCOMPARE(run({"help", command}).out, help.out);
        }
        QVERIFY(run({"render", "--help"}).out.contains("--x-min"));
        QCOMPARE(run({"help", "nothing"}).code, 1);
    }

    // The desktop may export a platform that the commands can't use.
    void ignoresTheDesktopsPlatform() {
        m_environment.insert("QT_QPA_PLATFORM", "wayland");
        QCOMPARE(run({"check", "x"}).code, 0);
        QCOMPARE(run({"--version"}).code, 0);
    }

    void refusesWhatItDoesNotKnow() {
        const Result unknown = run({"sin(x)"});
        QCOMPARE(unknown.code, 1);
        QCOMPARE(unknown.out, QString());
        QVERIFY(unknown.err.contains("omaplot open"));
        for (const QStringList &arguments : {QStringList{"check", "x", "--loud"}, {"open", "x", "--loud"},
                                             {"check", "x", "--json=yes"}, {"eval", "x", "--x"}, {"check"}, {"eval"},
                                             {"render", "-o", "a.png"}, {"skill", "remove"}}) {
            const Result result = run(arguments);
            QVERIFY2(result.code == 1 && result.out.isEmpty() && !result.err.isEmpty(), qPrintable(arguments.join(' ')));
        }
    }

    void checksExpressions() {
        const Result good = run({"check", "sin(x) / x", "x^2 - 3"});
        QCOMPARE(good.code, 0);
        QCOMPARE(good.out, QString("ok: sin(x) / x\nok: x^2 - 3\n"));
        QCOMPARE(good.err, QString());

        const Result bad = run({"check", "x", "2 + foo(x)"});
        QCOMPARE(bad.code, 1);
        QCOMPARE(bad.out, QString("ok: x\n"));
        QCOMPARE(bad.err, QString("error: Unknown function “foo”\n  2 + foo(x)\n      ^^^\n"));
        QCOMPARE(run({"check", ""}).code, 1);
        QCOMPARE(run({"check", "y ="}).code, 1);
    }

    void checksAsJson() {
        const QJsonObject good = json({"check", "x"});
        QCOMPARE(good["ok"], QJsonValue(true));
        QCOMPARE(good["expressions"].toArray(), (QJsonArray{QJsonObject{{"expression", "x"}, {"valid", true}}}));

        // The position counts characters, and an emoji is one.
        const QJsonObject bad = json({"check", "x", "2 + foo(x)", " ", QStringLiteral("x \U0001F600")}, 1);
        QCOMPARE(bad["ok"], QJsonValue(false));
        const QJsonArray list = bad["expressions"].toArray();
        QCOMPARE(list.size(), 4);
        QCOMPARE(list[1].toObject(), (QJsonObject{{"expression", "2 + foo(x)"}, {"valid", false},
                                                  {"error", "Unknown function “foo”"}, {"position", 4}, {"length", 3}}));
        QCOMPARE(list[2]["valid"], QJsonValue(false));
        QVERIFY(!list[2]["error"].toString().isEmpty());
        QCOMPARE(list[3]["position"], QJsonValue(2));
        QCOMPARE(list[3]["length"], QJsonValue(1));
    }

    // English whatever the desktop speaks, with its singular.
    void speaksEnglish() {
        QVERIFY(write(path("home/.config/omarchy/language"), "da\n"));
        const Result result = run({"check", "sin(x, 2)"});
        QVERIFY2(result.err.startsWith("error: sin takes 1 value\n"), qPrintable(result.err));
        QCOMPARE(run({"eval", "x/2", "--x", "3"}).out, QString("3\t1.5\n"));
    }

    void takesLeadingMinuses() {
        QCOMPARE(run({"check", "-x^2", "-e", "-pi x"}).code, 0);
        QCOMPARE(run({"eval", "-x^2", "--x", "-1.5", "--x=-3"}).out, QString("-1.5\t-2.25\n-3\t-9\n"));
        QCOMPARE(run({"eval", "--x", "-2", "--", "-x"}).out, QString("-2\t2\n"));
        QCOMPARE(run({"check", "--x"}).code, 1);
        QVERIFY(run({"check", "--x"}).err.contains("Put -- before"));
        QCOMPARE(run({"check", "--", "--x"}).out, QString("ok: --x\n"));
        // Past --, what looks like an option is an expression.
        QCOMPARE(run({"check", "--", "x", "--json"}).code, 1);

        const QJsonObject view = json({"render", "-x^2", "-o", path("a.png"), "--x-min", "-5", "--x-max", "-1.5",
                                       "--y-min", "-20", "--y-max=-0.5"})["view"].toObject();
        QCOMPARE(view, (QJsonObject{{"xMin", -5}, {"xMax", -1.5}, {"yMin", -20}, {"yMax", -.5}}));
    }

    void evaluatesValues() {
        const Result result = run({"eval", "1/x", "--x", "4", "--x", "0", "--x", "100000"});
        QCOMPARE(result.code, 0);
        QCOMPARE(result.out, QString("4\t0.25\n0\tinf\n100000\t0.00001\n"));
        QCOMPARE(run({"eval", "sqrt(x)", "--x", "-1"}).out, QString("-1\tnan\n"));

        const QJsonObject object = json({"eval", "ln(x)", "--x", "1", "--x", "0", "--x", "-1"});
        QCOMPARE(object["expression"], QJsonValue("ln(x)"));
        QCOMPARE(object["points"].toArray(),
                 (QJsonArray{QJsonObject{{"x", 1}, {"y", 0}}, QJsonObject{{"x", 0}, {"y", QJsonValue()}},
                             QJsonObject{{"x", -1}, {"y", QJsonValue()}}}));
    }

    void evaluatesARange() {
        QCOMPARE(run({"eval", "x", "--from", "-1", "--to", "1", "--steps", "4"}).out,
                 QString("-1\t-1\n-0.5\t-0.5\n0\t0\n0.5\t0.5\n1\t1\n"));
        const QJsonArray points = json({"eval", "x", "--from", "-1", "--to", "1", "--steps", "20"})["points"].toArray();
        QCOMPARE(points.size(), 21);
        QCOMPARE(points[3]["x"].toDouble(), -.7);
        QCOMPARE(points[13]["x"].toDouble(), .3);
    }

    void refusesToEvaluate_data() {
        QTest::addColumn<QStringList>("arguments");
        QTest::newRow("no x") << QStringList{"x"};
        QTest::newRow("both ways") << QStringList{"x", "--x", "1", "--from", "0", "--to", "1", "--steps", "2"};
        QTest::newRow("half a range") << QStringList{"x", "--from", "0", "--to", "1"};
        QTest::newRow("no steps") << QStringList{"x", "--from", "0", "--to", "1", "--steps", "0"};
        QTest::newRow("too many steps") << QStringList{"x", "--from", "0", "--to", "1", "--steps", "1000001"};
        QTest::newRow("comma") << QStringList{"x", "--x", "1,5"};
        QTest::newRow("infinite") << QStringList{"x", "--x", "inf"};
        QTest::newRow("two expressions") << QStringList{"x", "x^2", "--x", "1"};
        QTest::newRow("invalid") << QStringList{"sin(", "--x", "1"};
        QTest::newRow("blank") << QStringList{" ", "--x", "1"};
    }
    void refusesToEvaluate() {
        QFETCH(QStringList, arguments);
        for (const QStringList &extra : {QStringList(), QStringList{"--json"}}) {
            const Result result = run(QStringList{"eval"} + arguments + extra);
            QCOMPARE(result.code, 1);
            QCOMPARE(result.out, QString());
            QVERIFY(!result.err.isEmpty());
        }
    }

    void rendersAPng() {
        const Result plain = run({"render", "sin(x)", "-o", "graph.png"});
        QCOMPARE(plain.code, 0);
        QCOMPARE(plain.out, QString("Rendered graph.png\n"));
        QCOMPARE(QImage(path("graph.png")).size(), QSize(1200, 800));

        // Into a folder that isn't there yet.
        const QJsonObject object = json({"render", "sin(x)", "x / 5", "--output", "new/graph.PNG", "--size", "300x200",
                                         "--scale", "2", "--theme", "dark"});
        QCOMPARE(object["output"], QJsonValue(path("new/graph.PNG")));
        QCOMPARE(object["format"], QJsonValue("png"));
        QCOMPARE(object["width"], QJsonValue(600));
        QCOMPARE(object["height"], QJsonValue(400));
        QCOMPARE(object["view"]["xMin"], QJsonValue(-10));
        QCOMPARE(object["view"]["xMax"], QJsonValue(10));
        QVERIFY(object["view"]["yMax"].toDouble() > 2 && object["view"]["yMax"].toDouble() < 3);

        const QImage image(path("new/graph.PNG"));
        QCOMPARE(image.size(), QSize(600, 400));
        const QList<QColor> colors = PlotStyle::dark().curveColors;
        const QJsonArray list = object["expressions"].toArray();
        QCOMPARE(list.size(), 2);
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(list[i]["color"], QJsonValue(colors[i].name()));
            QVERIFY2(shows(image, colors[i]), qPrintable(colors[i].name()));
        }
    }

    void rendersAnSvg() {
        const QJsonObject object = json({"render", "x^2", "-o", "graph.svg", "--size", "300x200", "--scale", "3"});
        QCOMPARE(object["format"], QJsonValue("svg"));
        QCOMPARE(object["width"], QJsonValue(300));
        QFile file(path("graph.svg"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QXmlStreamReader xml(&file);
        int paths = 0;
        while (!xml.atEnd())
            if (xml.readNext() == QXmlStreamReader::StartElement)
                paths += xml.name() == u"path" || xml.name() == u"polyline";
        QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        QVERIFY(paths > 0);
    }

    void replacesAnImage() {
        QVERIFY(write(path("graph.png"), "old"));
        QCOMPARE(run({"render", "x", "-o", "graph.png"}).code, 0);
        QVERIFY(!QImage(path("graph.png")).isNull());
    }

    void rendersInAThemesColors() {
        auto background = [&](const QStringList &theme) {
            const Result result = run(QStringList{"render", "x", "-o", "graph.png"} + theme);
            return result.code == 0 ? QImage(path("graph.png")).pixelColor(1, 1).name() : result.err;
        };
        QCOMPARE(background({"--theme", "dark"}), PlotStyle::dark().background.name());
        QCOMPARE(background({"--theme", "light"}), PlotStyle::light().background.name());
        // Without Omarchy, the desktop's theme is the built-in dark one.
        QCOMPARE(background({}), PlotStyle::dark().background.name());

        QVERIFY(write(path("home/.local/state/omarchy/current/theme/colors.toml"),
                      "background = \"#102030\"\nforeground = \"#f0f0f0\"\naccent = \"#40ff40\"\n"));
        QCOMPARE(background({}), QString("#102030"));
        QCOMPARE(background({"--theme", "current"}), QString("#102030"));
        QCOMPARE(background({"--theme", "dark"}), PlotStyle::dark().background.name());
        QCOMPARE(json({"render", "x", "-o", "graph.png"})["expressions"][0]["color"], QJsonValue("#40ff40"));
    }

    void keepsAnEdgeThatIsGiven() {
        const QJsonObject view = json({"render", "sin(x)", "-o", "a.svg", "--y-min", "0"})["view"].toObject();
        QCOMPARE(view["yMin"], QJsonValue(0));
        QVERIFY(view["yMax"].toDouble() > 1 && view["yMax"].toDouble() < 1.5);
    }

    void refusesToRender_data() {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<QString>("says");
        QTest::newRow("invalid expression") << QStringList{"x", "sin(", "-o", "out/a.png"} << "sin(";
        QTest::newRow("blank expression") << QStringList{"", "-o", "out/a.png"} << "Nothing";
        QTest::newRow("no output") << QStringList{"x"} << "-o";
        QTest::newRow("unknown suffix") << QStringList{"x", "-o", "out/a.jpg"} << ".png";
        QTest::newRow("backward x") << QStringList{"x", "-o", "out/a.png", "--x-min", "20"} << "x from 20 to 10";
        QTest::newRow("backward y") << QStringList{"x", "-o", "out/a.png", "--y-min", "5", "--y-max", "-5"} << "y from 5 to -5";
        QTest::newRow("huge range") << QStringList{"x", "-o", "out/a.png", "--x-max", "1e10"} << "x from";
        QTest::newRow("not a number") << QStringList{"x", "-o", "out/a.png", "--x-max", "ten"} << "--x-max";
        QTest::newRow("size") << QStringList{"x", "-o", "out/a.png", "--size", "1200"} << "--size";
        QTest::newRow("empty size") << QStringList{"x", "-o", "out/a.png", "--size", "0x5"} << "--size";
        QTest::newRow("huge svg") << QStringList{"x", "-o", "out/a.svg", "--size", "999999x5"} << "--size";
        QTest::newRow("huge png") << QStringList{"x", "-o", "out/a.png", "--scale", "1000"} << "--scale";
        QTest::newRow("no scale") << QStringList{"x", "-o", "out/a.png", "--scale", "0"} << "--scale";
        QTest::newRow("unknown theme") << QStringList{"x", "-o", "out/a.png", "--theme", "blue"} << "blue";
    }
    void refusesToRender() {
        QFETCH(QStringList, arguments);
        QFETCH(QString, says);
        const Result result = run(QStringList{"render", "--json"} + arguments);
        QCOMPARE(result.code, 1);
        QCOMPARE(result.out, QString());
        QVERIFY2(result.err.contains(says), qPrintable(result.err));
        QVERIFY(!QFileInfo::exists(path("out")));
    }

    void saysWhenItCannotWrite() {
        QVERIFY(write(path("file"), "kept"));
        const Result result = run({"render", "x", "-o", "file/a.png"});
        QCOMPARE(result.code, 1);
        QVERIFY2(result.err.startsWith("Could not write file/a.png"), qPrintable(result.err));
        QCOMPARE(read(path("file")), QByteArray("kept"));
    }

    void printsTheSkill() {
        const Result plain = run({"skill"});
        QCOMPARE(plain.code, 0);
        QVERIFY(plain.out.startsWith("---\nname: omaplot\n"));
        QCOMPARE(json({"skill"})["skill"].toString(), plain.out);
        QVERIFY(!QFileInfo::exists(path("home/.agents")));

        // It teaches the language as it is.
        const QStringList words = plain.out.split(QRegularExpression("[^a-z0-9]+"));
        for (const QString &name : Expression::functionNames() + Expression::constantNames())
            QVERIFY2(words.contains(name), qPrintable(name));
    }

    void installsTheSkill() {
        const QString installed = path("home/.agents/skills/omaplot/SKILL.md"), link = path("home/.claude/skills/omaplot");
        // Without Claude Code there is nothing to link into.
        QCOMPARE(json({"skill", "install"}), (QJsonObject{{"installed", installed}, {"linked", QJsonValue()}}));
        QVERIFY(!QFileInfo::exists(path("home/.claude")));

        QVERIFY(QDir().mkpath(path("home/.claude")));
        QCOMPARE(run({"skill", "install"}).out, "Installed " + installed + "\nLinked " + link + "\n");
        QCOMPARE(json({"skill", "install"}), (QJsonObject{{"installed", installed}, {"linked", link}}));
        QVERIFY(QFileInfo(link).isSymLink());
        QCOMPARE(QString::fromUtf8(read(link + "/SKILL.md")), run({"skill"}).out);

        // A link to somewhere else is brought back; a real folder is the user's.
        QVERIFY(QFile::remove(link) && QFile::link("/nowhere", link));
        QCOMPARE(run({"skill", "install"}).code, 0);
        QVERIFY(QFileInfo::exists(link + "/SKILL.md"));
        QVERIFY(QFile::remove(link) && write(link + "/SKILL.md", "mine"));
        QCOMPARE(run({"skill", "install"}).code, 1);
        QCOMPARE(read(link + "/SKILL.md"), QByteArray("mine"));
    }

    void installsTheSkillWhereTheFoldersAreShared() {
        QVERIFY(QDir().mkpath(path("home/.agents/skills")) && QDir().mkpath(path("home/.claude")));
        QVERIFY(QFile::link(path("home/.agents/skills"), path("home/.claude/skills")));
        QCOMPARE(run({"skill", "install"}).code, 0);
        QCOMPARE(run({"skill", "install"}).code, 0);
        QVERIFY(!QFileInfo(path("home/.agents/skills/omaplot")).isSymLink());
    }

    void opensTheWindow() {
        m_environment.insert("QT_QPA_PLATFORM", "offscreen");
        m_environment.insert("OMARCHY_LOOK_DELAY_MS", "100");
        int i = 0;
        for (const QStringList &arguments : {QStringList(), {"open"}, {"open", "-x^2", "sin(x)"}}) {
            const QString shot = path(QString("window%1.png").arg(i++));
            m_environment.insert("OMARCHY_LOOK_SCREENSHOT", shot);
            const Result result = run(arguments);
            QVERIFY2(result.code == 0, qPrintable(result.err));
            QVERIFY(!QImage(shot).isNull());
        }
    }

    // ---- The fit

    void fitShowsBoundedCurvesWhole() {
        const PlotView sine = fitted({"sin(x)"});
        QVERIFY(sine.yMax > 1.05 && sine.yMax < 1.3);
        QVERIFY(sine.yMin < -1.05 && sine.yMin > -1.3);
        QCOMPARE(sine.xMin, -10.);
        QCOMPARE(sine.xMax, 10.);
        const PlotView parabola = fitted({"x^2 - 3"});
        QVERIFY(parabola.yMin < -3 && parabola.yMin > -15);
        QVERIFY(parabola.yMax > 97 && parabola.yMax < 110);
        // A spike far thinner than the tails is still a peak.
        const PlotView spike = fitted({"exp(-1000 (x - 1)^2)"});
        QVERIFY(spike.yMax > 1.05 && spike.yMax < 1.3);
        const PlotView waves = fitted({"5 sin(50x)"});
        QVERIFY(waves.yMax > 5.2 && waves.yMax < 6.5);
    }

    void fitLeavesOutTheTailsOfAsymptotes_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<double>("most");
        QTest::newRow("1/x") << "1/x" << 10.;
        QTest::newRow("tan") << "tan(x)" << 30.;
        QTest::newRow("off center") << "1/(x - 1.2345)" << 10.;
        QTest::newRow("log") << "ln(x)" << 10.;
        QTest::newRow("square") << "1/x^2" << 30.;
    }
    void fitLeavesOutTheTailsOfAsymptotes() {
        QFETCH(QString, text);
        QFETCH(double, most);
        const PlotView view = fitted({text.toUtf8().constData()});
        QVERIFY2(view.isValid() && view.yMax > 1 && view.yMax < most && view.yMin > -most,
                 qPrintable(QString("%1 to %2").arg(view.yMin).arg(view.yMax)));
    }

    void fitKeepsTheOtherCurveVisible() {
        const PlotView view = fitted({"1/x", "5 sin(x)"});
        QVERIFY(view.yMax > 5 && view.yMax < 8);
        QVERIFY(view.yMin < -5 && view.yMin > -8);
    }

    void fitGivesAConstantABand() {
        const PlotView three = fitted({"3"});
        QVERIFY(three.yMin < 2.5 && three.yMin > 0 && three.yMax > 3.5 && three.yMax < 6);
        const PlotView zero = fitted({"0"});
        QCOMPARE(zero.yMin, -1.);
        QCOMPARE(zero.yMax, 1.);
        // Rounding noise is not a shape.
        const PlotView noise = fitted({"sin(x)^2 + cos(x)^2 - 1"});
        QVERIFY(noise.yMax > .5 && noise.yMin < -.5);
        const PlotView two = fitted({"1", "2"});
        QVERIFY(two.yMin < 1 && two.yMin > .5 && two.yMax > 2 && two.yMax < 2.5);
    }

    void fitKeepsTheRangeWithoutAnythingToShow() {
        const PlotView given{-10, -1, -7, 7};
        QVERIFY(fitView(given, {curve("sqrt(x)")}, {1200, 800}) == given);
        QVERIFY(fitView(given, {}, {1200, 800}) == given);
        QVERIFY(fitView(given, {PlotCurve()}, {1200, 800}) == given);
        QVERIFY(fitView(given, {curve("1e300")}, {1200, 800}) == given);
    }

    void fitCanAlwaysBeDrawn() {
        const QList<PlotView> views{{-10, 10, -7, 7}, {0, 1e9, 0, 1}, {1, 1 + 1e-9, 0, 1}, {-10, 10, 5, 5},
                                    {3, -3, 0, 1}, {qQNaN(), 1, 0, 1}, {1e6, 1e6 + 1, 0, 1}};
        for (const char *text : {"x", "exp(x)", "exp(exp(x))", "-exp(x)", "x^9", "tan(x)", "1/x", "1e-12 x", "1e11", "ln(x)",
                                 "1e11 + sin(x)", "floor(x)", "sqrt(-1)", "1/(x - 1e6)"})
            for (const PlotView &view : views)
                for (const QSizeF &size : {QSizeF(1200, 800), QSizeF(1, 1), QSizeF()}) {
                    const PlotView result = fitView(view, {curve(text), curve("x"), curve("1e10")}, size);
                    QVERIFY2(result.isValid(), text);
                    if (view.isValid())
                        QVERIFY(result.xMin == view.xMin && result.xMax == view.xMax);
                }
    }

private:
    QString path(const QString &name) const { return m_dir->filePath(name); }

    Result run(const QStringList &arguments) {
        QProcess process;
        process.setProcessEnvironment(m_environment);
        process.setWorkingDirectory(m_dir->path());
        process.start(OMAPLOT_BINARY, arguments);
        if (!process.waitForFinished(30000)) {
            process.kill();
            process.waitForFinished();
            return {-1, {}, "did not finish: " + process.errorString()};
        }
        return {process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1,
                QString::fromUtf8(process.readAllStandardOutput()), QString::fromUtf8(process.readAllStandardError())};
    }

    // What the command prints with --json: one document, nothing else.
    QJsonObject json(const QStringList &arguments, int code = 0) {
        const Result result = run(arguments.mid(0, 1) + QStringList{"--json"} + arguments.mid(1));
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(result.out.toUtf8(), &error);
        if (result.code != code || error.error != QJsonParseError::NoError || !result.err.isEmpty())
            QTest::qFail(qPrintable("Not the JSON expected: " + result.out + result.err), __FILE__, __LINE__);
        return document.object();
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    QProcessEnvironment m_environment;
};

QTEST_GUILESS_MAIN(CliTests)
#include "cli_tests.moc"
