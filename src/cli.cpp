#include "cli.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include <cmath>
#include <cstdio>

#include "expression.h"
#include "fit.h"
#include "plot.h"
#include "theme.h"
#include "translator.h"

namespace {

void print(FILE *stream, const QString &text) { fprintf(stream, "%s\n", text.toLocal8Bit().constData()); }
void print(const QJsonObject &object) { fputs(QJsonDocument(object).toJson().constData(), stdout); }
int fail(const QString &message) {
    print(stderr, message);
    return 1;
}

// ---- Options

struct Option {
    QString name;  // without its dashes; a single letter can follow one dash
    QString value; // what its value is called in the help, empty for a switch
    QString description;
};

struct Command {
    QString name;
    QString usage;
    QString description;
    QList<Option> options;
};

const Option kJson{"json", {}, "Print the result as JSON"};

const QList<Command> &commands() {
    static const QList<Command> commands{
        {"open", "[EXPR...]", "Open the window, adding these functions to its list.", {}},
        {"check", "EXPR...", "Say whether each expression can be graphed, and if not, what is wrong and where.", {kJson}},
        {"eval", "EXPR (--x N)... | EXPR --from A --to B --steps N",
         "Print y for the given values of x, one \"x<TAB>y\" per line.",
         {{"x", "N", "A value of x; repeat it for more"},
          {"from", "A", "The first x of a range"},
          {"to", "B", "The last x of a range"},
          {"steps", "N", "How many equal steps to divide the range into, giving N + 1 points"},
          kJson}},
        {"render", "EXPR... -o FILE", "Draw the graph into a PNG or SVG file, replacing it if it exists.",
         {{"output", "FILE", "The file to write, ending in .png or .svg (also -o)"},
          {"size", "WxH", "Size of the graph (default: 1200x800)"},
          {"scale", "N", "Pixels of a PNG per unit of --size, 2 for hi-dpi (default: 1)"},
          {"x-min", "N", "Left edge (default: -10)"},
          {"x-max", "N", "Right edge (default: 10)"},
          {"y-min", "N", "Bottom edge (default: fitted to the curves)"},
          {"y-max", "N", "Top edge (default: fitted to the curves)"},
          {"theme", "NAME", "current, dark, or light (default: current, the desktop's theme)"},
          kJson}},
        {"skill", "[install]",
         "Print the agent skill, or install it: copied to ~/.agents/skills/omaplot and linked into ~/.claude/skills.",
         {kJson}},
        {"help", "[COMMAND]", "Show the commands, or one command's options.", {}},
    };
    return commands;
}

const Command *findCommand(const QString &name) {
    for (const Command &command : commands())
        if (command.name == name)
            return &command;
    return nullptr;
}

// QCommandLineParser would take -x^2 for five short options, so this reads the
// arguments itself. Only -o and -h are short options, and neither can start an
// expression: everything else after a single dash is one. An option that takes
// a value takes the next argument whatever it looks like, so --x-min -10 works.
struct Arguments {
    QStringList positional;
    QHash<QString, QStringList> values;
    bool help = false;
    QString error;

    Arguments(const Command &command, const QStringList &arguments) {
        for (int i = 2; i < arguments.size(); ++i) {
            QString argument = arguments[i];
            if (argument == "--") {
                positional += arguments.mid(i + 1);
                return;
            }
            if (argument == "-h" || argument == "--help") {
                help = true;
                return;
            }
            if (argument == "-o")
                argument = "--output";
            if (!argument.startsWith("--")) {
                positional << argument;
                continue;
            }
            const auto equals = argument.indexOf('=');
            const QString name = argument.mid(2, equals < 0 ? -1 : equals - 2);
            const Option *option = nullptr;
            for (const Option &known : command.options)
                if (known.name == name)
                    option = &known;
            if (!option) {
                error = QString("Unknown option %1. Put -- before an expression that starts with two dashes.").arg(arguments[i]);
                return;
            }
            if (option->value.isEmpty() && equals >= 0) {
                error = QString("--%1 takes no value.").arg(name);
                return;
            }
            if (!option->value.isEmpty() && equals < 0 && i + 1 == arguments.size()) {
                error = QString("%1 needs a value.").arg(arguments[i]);
                return;
            }
            values[name] << (option->value.isEmpty() ? QString() : equals < 0 ? arguments[++i] : argument.mid(equals + 1));
        }
    }

    bool has(const QString &name) const { return values.contains(name); }
    // The last one given wins.
    QString value(const QString &name, const QString &fallback = {}) const {
        const QStringList given = values.value(name);
        return given.isEmpty() ? fallback : given.last();
    }
};

QString commandHelp(const Command &command) {
    QString text = QString("Usage: omaplot %1 %2\n\n%3\n\nOptions:\n").arg(command.name, command.usage, command.description);
    QList<Option> options = command.options;
    options << Option{"help", {}, "Show this help"};
    for (const Option &option : options)
        text += QString("  --%1%2\n").arg((option.name + " " + option.value).trimmed(), -16).arg(option.description);
    return text.trimmed();
}

QString summary() {
    return "Omaplot graphs math functions.\n\n"
           "Usage: omaplot [command]\n\n"
           "Window:\n"
           "  omaplot                                      Open the window\n"
           "  open [EXPR...]                               Open it with these functions added\n\n"
           "Commands that need no display (omaplot help COMMAND for options):\n"
           "  check EXPR...                                Say whether each expression can be graphed\n"
           "  eval EXPR (--x N)...                         Print y for the given values of x\n"
           "  eval EXPR --from A --to B --steps N          Print y across a range\n"
           "  render EXPR... -o FILE                       Draw the graph into FILE.png or FILE.svg\n"
           "  skill [install]                              Print the skill for coding agents, or install it\n\n"
           "Expressions are functions of x, such as \"sin(x) / x\" or \"x^2 - 3\". Each command\n"
           "takes --json, exits 0 on success and 1 on failure, and writes errors to stderr.\n\n"
           "Options:\n"
           "  --help                                       Show this help\n"
           "  --version                                    Show the version";
}

// ---- Numbers

// Machine-facing: a period whatever the language, and as many digits as it
// takes to read the same number back.
QString number(double value) {
    if (std::isnan(value))
        return "nan";
    if (std::isinf(value))
        return value < 0 ? "-inf" : "inf";
    value += 0.; // -0 becomes 0
    const double size = std::abs(value);
    return QString::number(value, size == 0 || (size >= 1e-5 && size < 1e15) ? 'f' : 'g', QLocale::FloatingPointShortest);
}

QJsonValue jsonNumber(double value) { return std::isfinite(value) ? QJsonValue(value + 0.) : QJsonValue(); }

std::optional<double> readNumber(const QString &option, const QString &text) {
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (ok && std::isfinite(value))
        return value;
    print(stderr, QString("--%1 needs a number, not \"%2\".").arg(option, text));
    return {};
}

// ---- Expressions

// Counted in characters rather than UTF-16 units, as whoever reads it will.
int characters(const QString &text) { return int(text.toUcs4().size()); }
int errorPosition(const Expression &expression) { return characters(expression.text().left(expression.errorPosition())); }
int errorLength(const Expression &expression) {
    return characters(expression.text().mid(expression.errorPosition(), expression.errorLength()));
}
QString errorText(const Expression &expression) {
    return expression.isEmpty() ? QString("Nothing to graph") : expression.errorText();
}

// The message, then the expression with carets under what it is about.
void printError(const Expression &expression) {
    QString text = expression.text();
    for (QChar &c : text)
        if (c.isSpace() || c.category() == QChar::Other_Control)
            c = ' ';
    print(stderr, "error: " + errorText(expression));
    if (expression.isEmpty())
        return;
    print(stderr, "  " + text);
    print(stderr, "  " + QString(errorPosition(expression), ' ') + QString(qMax(1, errorLength(expression)), '^'));
}

// Every expression, or nothing once each that can't be graphed is reported.
std::optional<QList<Expression>> readExpressions(const QStringList &texts) {
    QList<Expression> expressions;
    bool valid = true;
    for (const QString &text : texts) {
        expressions << Expression::parse(text);
        if (!expressions.last().isValid()) {
            printError(expressions.last());
            valid = false;
        }
    }
    if (!valid)
        return {};
    return expressions;
}

// ---- Commands

int check(const Arguments &arguments) {
    if (arguments.positional.isEmpty())
        return fail("Give an expression to check, such as \"sin(x) / x\".");
    bool ok = true;
    QJsonArray list;
    for (const QString &text : arguments.positional) {
        const Expression expression = Expression::parse(text);
        ok = ok && expression.isValid();
        QJsonObject entry{{"expression", text}, {"valid", expression.isValid()}};
        if (!expression.isValid()) {
            entry["error"] = errorText(expression);
            entry["position"] = errorPosition(expression);
            entry["length"] = errorLength(expression);
        }
        list << entry;
        if (arguments.has("json"))
            continue;
        if (expression.isValid())
            print(stdout, "ok: " + text);
        else
            printError(expression);
    }
    if (arguments.has("json"))
        print({{"ok", ok}, {"expressions", list}});
    return ok ? 0 : 1;
}

int eval(const Arguments &arguments) {
    if (arguments.positional.size() != 1)
        return fail("Give one expression to evaluate; put it in quotes if it has spaces.");
    const bool range = arguments.has("from") || arguments.has("to") || arguments.has("steps");
    if (range == arguments.has("x"))
        return fail("Give the values of x either as --x N, repeated for more, or as --from A --to B --steps N.");

    QList<double> xs;
    for (const QString &text : arguments.values.value("x")) {
        const auto x = readNumber("x", text);
        if (!x)
            return 1;
        xs << *x;
    }
    if (range) {
        if (!arguments.has("from") || !arguments.has("to") || !arguments.has("steps"))
            return fail("A range needs all of --from, --to, and --steps.");
        const auto from = readNumber("from", arguments.value("from")), to = readNumber("to", arguments.value("to"));
        if (!from || !to)
            return 1;
        const int steps = arguments.value("steps").toInt();
        if (steps < 1 || steps > 1000000)
            return fail("--steps must be a whole number from 1 to 1000000.");
        // Weighing the two ends rounds less than adding steps up: -1 to 1 in
        // 20 passes through -0.7, not -0.7000000000000001.
        for (int i = 0; i <= steps; ++i) {
            const double x = (*from * (steps - i) + *to * i) / steps;
            xs << (i == 0 ? *from : i == steps ? *to : std::isfinite(x) ? x : *from + (*to / steps - *from / steps) * i);
        }
    }

    const auto expressions = readExpressions(arguments.positional);
    if (!expressions)
        return 1;
    QJsonArray points;
    for (const double x : xs) {
        const double y = expressions->first().evaluate(x);
        if (arguments.has("json"))
            points << QJsonObject{{"x", jsonNumber(x)}, {"y", jsonNumber(y)}};
        else
            print(stdout, number(x) + "\t" + number(y));
    }
    if (arguments.has("json"))
        print({{"expression", arguments.positional.first()}, {"points", points}});
    return 0;
}

std::optional<PlotStyle> readStyle(const QString &theme) {
    if (theme == "dark")
        return PlotStyle::dark();
    if (theme == "light")
        return PlotStyle::light();
    if (theme != "current") {
        print(stderr, QString("Unknown theme \"%1\"; use current, dark, or light.").arg(theme));
        return {};
    }
    // Where Theme looks too. Reading it directly skips following it live.
    const auto palette = Theme::readThemeColors(QDir::homePath() + "/.local/state/omarchy/current/theme/colors.toml");
    return palette.colors.isEmpty() ? PlotStyle::dark() : PlotStyle::fromPalette(palette.colors, palette.light);
}

int render(const Arguments &arguments) {
    if (arguments.positional.isEmpty())
        return fail("Give an expression to draw, such as \"sin(x) / x\".");
    const QString output = arguments.value("output");
    const QString format = QFileInfo(output).suffix().toLower();
    if (format != "png" && format != "svg")
        return fail("Name the file to write with -o, ending in .png or .svg.");

    // Past this a side is beyond what QPainter reaches at any scale.
    constexpr int maximumSide = 32767;
    static const QRegularExpression sizes("^([0-9]+)x([0-9]+)$");
    const auto match = sizes.match(arguments.value("size", "1200x800"));
    const QSize size(match.captured(1).toInt(), match.captured(2).toInt());
    if (size.isEmpty() || size.width() > maximumSide || size.height() > maximumSide)
        return fail(QString("--size must be WIDTHxHEIGHT, such as 1200x800, with each at most %1.").arg(maximumSide));
    const auto scale = readNumber("scale", arguments.value("scale", "1"));
    if (!scale)
        return 1;
    if (*scale <= 0)
        return fail("--scale must be more than 0.");
    // An SVG has no pixels to multiply.
    const QSizeF scaled = format == "svg" ? QSizeF(size) : QSizeF(size) * *scale;
    if (scaled.width() > maximumSide || scaled.height() > maximumSide)
        return fail(QString("--size times --scale can be at most %1 pixels a side.").arg(maximumSide));
    if (format == "png" && scaled.width() * scaled.height() > maximumPixels)
        return fail(QString("--size times --scale can be at most %1 million pixels in all.").arg(int(maximumPixels / 1e6)));

    PlotScene scene;
    const QList<QPair<QString, double *>> edges{{"x-min", &scene.view.xMin}, {"x-max", &scene.view.xMax},
                                               {"y-min", &scene.view.yMin}, {"y-max", &scene.view.yMax}};
    auto readEdges = [&](int first) {
        for (const auto &[name, edge] : edges.mid(first, 2)) {
            if (!arguments.has(name))
                continue;
            const auto value = readNumber(name, arguments.value(name));
            if (!value)
                return false;
            *edge = *value;
        }
        if (scene.view.isValid())
            return true;
        print(stderr, QString("Can't draw %1 from %2 to %3: the range must go up, by 1e-9 to 1e9, and not lie too far from 0 for its size.")
                          .arg(first ? "y" : "x", number(*edges[first].second), number(*edges[first + 1].second)));
        return false;
    };
    if (!readEdges(0))
        return 1;

    const auto style = readStyle(arguments.value("theme", "current"));
    const auto expressions = readExpressions(arguments.positional);
    if (!style || !expressions)
        return 1;
    scene.style = *style;
    // Unlike what is printed, the picture is for the user, so its numbers are
    // written as the window writes them.
    scene.locale = Translator::formatLocale(Translator::readLanguage(QDir::homePath() + "/.config/omarchy/language"));
    QJsonArray list;
    for (const Expression &expression : *expressions) {
        const QColor color = scene.style.curveColors[scene.curves.size() % scene.style.curveColors.size()];
        scene.curves << PlotCurve{[expression](double x) { return expression.evaluate(x); }, color};
        list << QJsonObject{{"expression", expression.text()}, {"color", color.name()}};
    }
    // An edge that was given stays; the fit supplies the rest.
    if (!arguments.has("y-min") || !arguments.has("y-max"))
        scene.view = fitView(scene.view, scene.curves, size);
    if (!readEdges(2))
        return 1;

    QDir().mkpath(QFileInfo(output).absolutePath());
    const PlotExportResult result = exportPlot(output, size, scene, *scale);
    if (result.error == PlotExportResult::InvalidSize)
        return fail("There is not enough memory for an image of this size.");
    if (!result)
        return fail(QString("Could not write %1%2").arg(output, result.detail.isEmpty() ? QString() : ": " + result.detail));

    if (!arguments.has("json")) {
        print(stdout, "Rendered " + output);
        return 0;
    }
    const QSize pixels = scaled.toSize().expandedTo({1, 1});
    print({{"output", QFileInfo(output).absoluteFilePath()},
           {"format", format},
           {"width", pixels.width()},
           {"height", pixels.height()},
           {"view", QJsonObject{{"xMin", scene.view.xMin}, {"xMax", scene.view.xMax},
                                {"yMin", scene.view.yMin}, {"yMax", scene.view.yMax}}},
           {"expressions", list}});
    return 0;
}

// As Hype does: one shared copy, where Codex and others find it, linked into
// Claude Code when that is there.
int skill(const Arguments &arguments) {
    const bool json = arguments.has("json");
    QFile bundled(":/skill.md");
    if (!bundled.open(QIODevice::ReadOnly))
        return fail("The skill is missing from this build.");
    const QByteArray text = bundled.readAll();
    if (arguments.positional.isEmpty()) {
        if (json)
            print({{"skill", QString::fromUtf8(text)}});
        else
            fputs(text.constData(), stdout);
        return 0;
    }
    if (arguments.positional != QStringList{"install"})
        return fail("Use omaplot skill to print the skill, or omaplot skill install.");

    const QDir home = QDir::home();
    const QString directory = home.filePath(".agents/skills/omaplot");
    QSaveFile file(directory + "/SKILL.md");
    if (!QDir().mkpath(directory) || !file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit())
        return fail("Could not write " + file.fileName());
    if (!json)
        print(stdout, "Installed " + file.fileName());

    QJsonValue linked;
    if (home.exists(".claude")) {
        const QString link = home.filePath(".claude/skills/omaplot");
        const QFileInfo existing(link);
        // Already there, by this link or because the two folders are one.
        if (existing.canonicalFilePath() != QFileInfo(directory).canonicalFilePath()) {
            if (existing.isSymLink())
                QFile::remove(link);
            else if (existing.exists())
                return fail(link + " exists and is not a link; leaving it alone.");
            if (!home.mkpath(".claude/skills") || !QFile::link("../../.agents/skills/omaplot", link))
                return fail("Could not link " + link);
        }
        linked = link;
        if (!json)
            print(stdout, "Linked " + link);
    }
    if (json)
        print({{"installed", file.fileName()}, {"linked", linked}});
    return 0;
}

int help(const Arguments &arguments) {
    const QString topic = arguments.positional.value(0);
    const Command *command = findCommand(topic);
    if (!topic.isEmpty() && !command)
        return fail(QString("There is no command \"%1\"; omaplot help lists them.").arg(topic));
    print(stdout, command ? commandHelp(*command) : summary());
    return 0;
}

} // namespace

std::optional<QStringList> windowExpressions(const QStringList &arguments) {
    if (arguments.size() < 2)
        return QStringList();
    if (arguments[1] != "open")
        return {};
    // A mistake, or a question, is answered on the command line.
    const Arguments open(*findCommand("open"), arguments);
    if (open.help || !open.error.isEmpty())
        return {};
    return open.positional;
}

int runCli(const QStringList &arguments) {
    // Expression's messages need a catalog even in English, for their plurals.
    // Naming a language file that is always empty keeps it to English, as the
    // rest of the output is, whatever the desktop speaks.
    Translator english("/dev/null");
    QCoreApplication::installTranslator(&english);

    const QString name = arguments.value(1);
    if (name == "--version" || name == "-v") {
        print(stdout, "omaplot " + QCoreApplication::applicationVersion());
        return 0;
    }
    if (name == "--help" || name == "-h") {
        print(stdout, summary());
        return 0;
    }
    const Command *command = findCommand(name);
    if (!command)
        return fail(QString("There is no command \"%1\". To graph a function, use: omaplot open \"sin(x)\"\n"
                            "omaplot --help lists the commands.").arg(name));
    const Arguments parsed(*command, arguments);
    if (parsed.help) {
        print(stdout, commandHelp(*command));
        return 0;
    }
    if (!parsed.error.isEmpty())
        return fail(parsed.error + QString("\nomaplot help %1 lists its options.").arg(name));
    const int code = name == "check"  ? check(parsed)
                   : name == "eval"   ? eval(parsed)
                   : name == "render" ? render(parsed)
                   : name == "skill"  ? skill(parsed)
                                      : help(parsed);
    // On a full disk the output is cut short, which its reader can't tell.
    if (fflush(stdout) != 0 || ferror(stdout))
        return fail("Could not write the output.");
    return code;
}
