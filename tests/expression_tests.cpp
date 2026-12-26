#include "expression.h"
#include "translator.h"

#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <cmath>
#include <ctime>
#include <functional>
#include <limits>
#include <thread>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;
constexpr double kInfinity = std::numeric_limits<double>::infinity();

struct Case {
    const char *text;
    double x;
    double expected;
};

bool close(double a, double b) {
    if (std::isnan(a) || std::isnan(b))
        return std::isnan(a) && std::isnan(b);
    return a == b || std::fabs(a - b) <= 1e-12 * std::max({1.0, std::fabs(a), std::fabs(b)});
}

// What is wrong with the first case that isn't as expected, or nothing.
QByteArray firstWrong(const std::vector<Case> &cases) {
    for (const Case &c : cases) {
        const Expression expression = Expression::parse(QString::fromUtf8(c.text));
        const double value = expression.evaluate(c.x);
        if (!expression.isValid() || !close(value, c.expected))
            return QByteArray(c.text) + " at " + QByteArray::number(c.x) + " gives " + QByteArray::number(value, 'g', 17)
                   + ", not " + QByteArray::number(c.expected, 'g', 17) + ". " + expression.errorText().toUtf8();
    }
    return {};
}

#define CHECK_VALUES(...)                                                                                              \
    do {                                                                                                               \
        const QByteArray wrong = firstWrong(__VA_ARGS__);                                                              \
        QVERIFY2(wrong.isEmpty(), wrong.constData());                                                                  \
    } while (false)

} // namespace

class ExpressionTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        // The app's own English catalog, for the singular in "takes 1 value".
        QVERIFY(m_dir.isValid());
        m_translator = std::make_unique<Translator>(m_dir.path() + "/language");
        QCoreApplication::installTranslator(m_translator.get());
    }

    void cleanupTestCase() { QCoreApplication::removeTranslator(m_translator.get()); }

    void readsNumbers() {
        CHECK_VALUES({{"2", 0, 2}, {"1.5", 0, 1.5}, {".5", 0, .5}, {"2.", 0, 2}, {"1e-3", 0, .001},
                      {"1E3", 0, 1000}, {"2.5e+2", 0, 250}, {"1e999", 0, kInfinity}, {"1e-999", 0, 0}});
    }

    void readsNumbersTheSameInEveryLocale() {
        const QLocale before;
        QLocale::setDefault(QLocale(QLocale::Danish));
        const double value = Expression::parse("1.5").evaluate(0);
        QLocale::setDefault(before);
        QCOMPARE(value, 1.5);
    }

    void anEOnlyStartsAnExponentBeforeDigits() {
        CHECK_VALUES({{"2e", 0, 2 * kE}, {"2e x", 3, 6 * kE}, {"2ex", 3, 6 * kE}, {"2e-x", 3, 2 * kE - 3},
                      {"2exp(x)", 1, 2 * kE}, {"2e3x", 2, 4000}});
    }

    void ordersOperators() {
        CHECK_VALUES({{"1+2*3", 0, 7}, {"(1+2)*3", 0, 9}, {"10-3-2", 0, 5}, {"24/4/2", 0, 3}, {"2*3^2", 0, 18},
                      {"8/2*4", 0, 16}, {"1 - x*2 + 4", 3, -1}});
    }

    void powersGoRightToLeftAndBeforeTheSign() {
        CHECK_VALUES({{"2^3^2", 0, 512}, {"2**3**2", 0, 512}, {"-x^2", 3, -9}, {"(-x)^2", 3, 9}, {"2^-x", 1, .5},
                      {"2^-x^2", 2, 1. / 16}, {"x^-1", 4, .25}, {"0-x^2", 3, -9}, {"x^3", -2, -8}, {"x^2.5", 4, 32},
                      {"e^x", 2, std::exp(2)}, {"e^2", 0, std::exp(2)}, {"-e^-x", 1, -1 / kE}});
    }

    void signsStack() { CHECK_VALUES({{"--x", 3, 3}, {"x--1", 3, 4}, {"+x", 3, 3}, {"2*-x", 3, -6}, {"x+-+-1", 3, 4}}); }

    void multipliesWhatStandsTogether() {
        CHECK_VALUES({{"2x", 3, 6}, {"2(x+1)", 3, 8}, {"(x+1)(x-1)", 3, 8}, {"x sin(x)", 1, std::sin(1)},
                      {"2pi x", 3, 6 * kPi}, {"3x^2", 2, 12}, {"1/2x", 4, 2}, {"x(x+1)", 3, 12}, {"(x+1)2", 3, 8},
                      {"-2x", 3, -6}, {"2^3x", 3, 24}, {"2x^2x", 3, 54}, {"sin(x)cos(x)", 1, std::sin(1) * std::cos(1)}});
    }

    void evaluatesTrigonometry() {
        const double x = .7;
        CHECK_VALUES({{"sin(x)", x, std::sin(x)}, {"cos(x)", x, std::cos(x)}, {"tan(x)", x, std::tan(x)},
                      {"sec(x)", x, 1 / std::cos(x)}, {"csc(x)", x, 1 / std::sin(x)}, {"cot(x)", x, 1 / std::tan(x)},
                      {"asin(x)", x, std::asin(x)}, {"acos(x)", x, std::acos(x)}, {"atan(x)", x, std::atan(x)},
                      {"arcsin(x)", x, std::asin(x)}, {"arccos(x)", x, std::acos(x)}, {"arctan(x)", x, std::atan(x)},
                      {"atan2(x, -1)", x, std::atan2(x, -1)}, {"arctan2(x, -1)", x, std::atan2(x, -1)}});
    }

    void evaluatesHyperbolics() {
        const double x = .7;
        CHECK_VALUES({{"sinh(x)", x, std::sinh(x)}, {"cosh(x)", x, std::cosh(x)}, {"tanh(x)", x, std::tanh(x)},
                      {"sech(x)", x, 1 / std::cosh(x)}, {"csch(x)", x, 1 / std::sinh(x)},
                      {"coth(x)", x, 1 / std::tanh(x)}, {"asinh(x)", x, std::asinh(x)},
                      {"acosh(x+1)", x, std::acosh(x + 1)}, {"atanh(x)", x, std::atanh(x)},
                      {"arsinh(x)", x, std::asinh(x)}, {"arccosh(x+1)", x, std::acosh(x + 1)}});
    }

    void evaluatesRootsAndLogarithms() {
        CHECK_VALUES({{"sqrt(x)", 9, 3}, {"cbrt(x)", -27, -3}, {"exp(x)", 1, kE}, {"ln(x)", kE, 1}, {"log(x)", 1000, 3},
                      {"log10(x)", 1000, 3}, {"log2(x)", 8, 3}, {"hypot(x, 4)", 3, 5}, {"pow(x, 2)", 3, 9}});
    }

    void evaluatesRounding() {
        CHECK_VALUES({{"abs(x)", -2, 2}, {"sign(x)", -2, -1}, {"sign(x)", 0, 0}, {"sgn(x)", 5, 1}, {"floor(x)", -1.5, -2},
                      {"ceil(x)", -1.5, -1}, {"round(x)", 2.5, 3}, {"trunc(x)", -1.5, -1}});
    }

    void evaluatesMinMaxAndMod() {
        CHECK_VALUES({{"min(x, 2)", 3, 2}, {"max(x, 2)", 3, 3}, {"min(4, x, 5, 6)", 3, 3}, {"max(1, x, 5, 2)", 3, 5},
                      {"mod(x, 3)", 7, 1}, {"mod(x, 3)", -1, 2}, {"mod(x, -3)", 1, -2}, {"mod(x, 3)", 6, 0}});
    }

    void minAndMaxAreUndefinedWhereAValueIs() {
        CHECK_VALUES({{"max(sqrt(x), 0)", -1, qQNaN()}, {"max(0, sqrt(x))", -1, qQNaN()},
                      {"min(sqrt(x), 0)", -1, qQNaN()}, {"min(0, sqrt(x))", -1, qQNaN()}});
    }

    void knowsTheConstants() { CHECK_VALUES({{"pi", 0, kPi}, {"e", 0, kE}, {"tau", 0, 2 * kPi}}); }

    void readsUnicode() {
        CHECK_VALUES({{"π", 0, kPi}, {"τ", 0, 2 * kPi}, {"2πx", 3, 6 * kPi}, {"x × 2", 3, 6}, {"x·2", 3, 6}, {"x⋅2", 3, 6},
                      {"x ÷ 2", 3, 1.5}, {"x − 1", 3, 2}, {"x²", 3, 9}, {"x³", 2, 8}, {"2x²", 3, 18}, {"-x²", 3, -9},
                      {"2^x²", 2, 16}, {"x¹⁰", 2, 1024}, {"x⁻²", 2, .25}, {"√(x+1)", 8, 3}, {"√x", 9, 3}, {"2√x", 9, 6},
                      {"∛x", 8, 2}, {"sin(πx)", .5, 1}, {"x\u00a0+\u20091", 2, 3}});
    }

    void aRootSignCoversOneFactor() {
        CHECK_VALUES({{"√2x", 3, 3 * std::sqrt(2)}, {"√x²", -3, 3}, {"√(x)^2", 3, 3}, {"sin 2√x", 9, std::sin(6)}});
    }

    void readsBarsAsAbs() {
        CHECK_VALUES({{"|x|", -3, 3}, {"2|x|", -3, 6}, {"|x|x", -3, -9}, {"|x||x|", -3, 9}, {"||x|-5|", -3, 2},
                      {"|x-1|+|x+1|", -3, 6}, {"|(|x|-5)|", -3, 2}, {"|sin x|", -1, std::sin(1)}, {"|x|^2", -3, 9},
                      {"sqrt|x|", -9, 3}, {"max(|x|, 2)", -3, 3}});
    }

    void skipsTheLeftHandSide() {
        CHECK_VALUES({{"y = 2x", 3, 6}, {"y=x", 3, 3}, {"Y = x", 3, 3}, {" f(x) = x^2", 3, 9}, {"g ( x )=x", 3, 3},
                      {"y(x) = x", 3, 3}});
    }

    void ignoresCapitals() {
        CHECK_VALUES({{"X", 3, 3}, {"Sin(X)", 1, std::sin(1)}, {"PI", 0, kPi}, {"E^X", 1, kE}});
        // Π is a product, not a capital π.
        QVERIFY(Expression::parse("Π").hasError());
    }

    void splitsNamesWrittenTogether() {
        CHECK_VALUES({{"xsin(x)", 1, std::sin(1)}, {"pix", 2, 2 * kPi}, {"xx", 3, 9}, {"xe", 2, 2 * kE}, {"sinx", 1, std::sin(1)},
                      {"sinxcosx", 1, std::sin(1) * std::cos(1)}, {"xexp(x)", 1, kE}, {"expi", 1, kE * kPi},
                      {"xcosh(x)", 1, std::cosh(1)}, {"xlog2(x)", 8, 24}, {"pix²", 3, 9 * kPi}});
    }

    void functionsWorkWithoutParentheses() {
        CHECK_VALUES({{"sin x", 1, std::sin(1)}, {"sin 2x", 1, std::sin(2)}, {"sin 2pi x", .1, std::sin(.2 * kPi)},
                      {"sin x + 1", 1, std::sin(1) + 1}, {"sin x/2", 1, std::sin(1) / 2}, {"ln x^2", 3, std::log(9)},
                      {"sin x cos x", 1, std::sin(1) * std::cos(1)}, {"sin -x", 1, -std::sin(1)},
                      {"sin cos x", 1, std::sin(std::cos(1))}, {"2^sin x", 1, std::pow(2, std::sin(1))},
                      {"sin(x)^2", 1, std::pow(std::sin(1), 2)}, {"sin (x) x", 2, 2 * std::sin(2)}});
    }

    void functionsTakeAPowerBeforeTheirValue() {
        const double squared = std::pow(std::sin(1), 2);
        CHECK_VALUES({{"sin²(x)", 1, squared}, {"sin^2(x)", 1, squared}, {"sin² x", 1, squared}, {"sin^2 x", 1, squared},
                      {"sin²(x) + cos²(x)", 1, 1}, {"2sin^3(x)", 1, 2 * std::pow(std::sin(1), 3)}});
    }

    void digitsBelongToANameOnlyWhenTheyFit() {
        CHECK_VALUES({{"log2x", 8, 3}, {"log2 x", 8, 3}, {"log 2x", 50, 2}, {"log100", 0, 2}, {"log2.5", 0, std::log10(2.5)},
                      {"atan2x", 1, std::atan(2)}, {"sin2x", 1, std::sin(2)}});
    }

    void undefinedIsNaNAndDivisionFollowsIeee() {
        CHECK_VALUES({{"1/x", 0, kInfinity}, {"-1/x", 0, -kInfinity}, {"x/x", 0, qQNaN()}, {"sqrt(x)", -1, qQNaN()},
                      {"ln(x)", 0, -kInfinity}, {"ln(x)", -1, qQNaN()}, {"mod(x, 0)", 1, qQNaN()}, {"asin(x)", 2, qQNaN()},
                      {"x^0.5", -1, qQNaN()}, {"9^9^9^9", 0, kInfinity}, {"x+1", qQNaN(), qQNaN()}});
    }

    void blankIsEmptyRatherThanWrong() {
        QCOMPARE(Expression().text(), QString());
        QVERIFY(Expression().isEmpty());
        for (const QString text : {"", "   ", "y =", " y = ", "f(x) ="}) {
            const Expression expression = Expression::parse(text);
            QCOMPARE(expression.text(), text);
            QVERIFY2(expression.isEmpty(), qPrintable(text));
            QVERIFY(!expression.isValid());
            QVERIFY(!expression.hasError());
            QVERIFY(expression.errorText().isEmpty());
            QVERIFY(std::isnan(expression.evaluate(1)));
        }
    }

    void aValidExpressionHasNoError() {
        const Expression expression = Expression::parse(" y = 2X ");
        QVERIFY(expression.isValid());
        QVERIFY(!expression.isEmpty());
        QVERIFY(!expression.hasError());
        QVERIFY(expression.errorText().isEmpty());
        QCOMPARE(expression.text(), QString(" y = 2X "));
    }

    void saysWhatIsWrongAndWhere_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("position");
        QTest::addColumn<int>("length");
        QTest::addColumn<QString>("message");
        auto row = [](const char *text, int position, int length, const char *message) {
            QTest::newRow(text) << QString::fromUtf8(text) << position << length << QString::fromUtf8(message);
        };
        row("2 + foo(x)", 4, 3, "Unknown function “foo”");
        row("f(x) + 1", 0, 1, "Unknown function “f”");
        row("2 + bar", 4, 3, "Unknown name “bar”");
        row("x + t", 4, 1, "Unknown name “t”; the variable is x");
        row("y", 0, 1, "Unknown name “y”; the variable is x");
        row("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 0, 30, "Unknown name “aaaaaaaaaaaaaaaaaaaaaaa…”");
        row("x + 1.2.3", 4, 5, "“1.2.3” is not a number");
        row(".", 0, 1, "“.” is not a number");
        row("x # 2", 2, 1, "Unexpected “#”");
        row("x + 🙂", 4, 2, "Unexpected “🙂”");
        row("x⁻", 1, 1, "Unexpected “⁻”");
        row("2 3", 2, 1, "Missing an operator between “2” and “3”");
        row("* x", 0, 1, "Missing a value before “*”");
        row("x +", 3, 0, "Missing a value after “+”");
        row("y = x + ", 8, 0, "Missing a value after “+”");
        row("x + * 2", 4, 1, "Missing a value after “+”");
        row("2^", 2, 0, "Missing a value after “^”");
        row("()", 1, 1, "Missing a value after “(”");
        row("max(1,)", 6, 1, "Missing a value after “,”");
        row("sin(x", 5, 0, "Missing closing parenthesis");
        row("2(x+1", 5, 0, "Missing closing parenthesis");
        row("|x", 2, 0, "Missing closing “|”");
        row("(|x)", 3, 1, "Missing closing “|”");
        row("x + 1)", 5, 1, "Closing parenthesis without an opening one");
        row("1,5", 1, 1, "Commas only go between a function’s values; decimals take a period");
        row("(1,5)", 2, 1, "Commas only go between a function’s values; decimals take a period");
        row("x = 2", 2, 1, "An equals sign only goes after y or f(x)");
        row("y = x = 2", 6, 1, "An equals sign only goes after y or f(x)");
        row("1 + sin x (x+1)", 4, 3, "Put the value of sin in parentheses");
        row("sin^-1(x)", 0, 3, "Write the power after sin(x)");
        row("sin⁻¹(x)", 0, 3, "Write the power after sin(x)");
        row("sin^2", 0, 3, "Write the power after sin(x)");
        row("sin", 0, 3, "sin takes 1 value");
        row("2 sin()", 2, 3, "sin takes 1 value");
        row("sin(1, 2)", 0, 3, "sin takes 1 value");
        row("√", 0, 1, "√ takes 1 value");
        row("mod(x)", 0, 3, "mod takes 2 values");
        row("mod(x, 1, 2)", 0, 3, "mod takes 2 values");
        row("1 + Max(x)", 4, 3, "max needs at least 2 values");
        row("max x", 0, 3, "max needs at least 2 values");
        row("min()", 0, 3, "min needs at least 2 values");
    }

    void saysWhatIsWrongAndWhere() {
        QFETCH(QString, text);
        QFETCH(int, position);
        QFETCH(int, length);
        QFETCH(QString, message);
        const Expression expression = Expression::parse(text);
        QCOMPARE(expression.errorText(), message);
        QCOMPARE(expression.errorPosition(), position);
        QCOMPARE(expression.errorLength(), length);
        QVERIFY(expression.hasError());
        QVERIFY(!expression.isValid());
        QVERIFY(!expression.isEmpty());
        QVERIFY(std::isnan(expression.evaluate(1)));
        QCOMPARE(expression.text(), text);
    }

    void closesWhatIsOpenAtTheEnd() {
        const struct {
            const char *text;
            const char *closed;
        } cases[] = {{"sin(x", "sin(x)"},
                     {"sqrt(abs(x", "sqrt(abs(x))"},
                     {"2(x + 1", "2(x + 1)"},
                     {"|x", "|x|"},
                     {"2|x - 1", "2|x - 1|"},
                     {"y = 3 sin(x ", "y = 3 sin(x)"},
                     {"f(x) = (x + 1)(x - 1", "f(x) = (x + 1)(x - 1)"},
                     {"  2 ( x + 1  ", "2(x + 1)"},
                     {"sin(|x", "sin(|x|)"},
                     {"|sin(x", "|sin(x)|"},
                     {"||x| - 2", "||x| - 2|"},
                     {"max(1, |x - (2", "max(1, |x - (2)|)"},
                     {"sin²(x", "sin²(x)"},
                     {"√(x² + 1", "√(x² + 1)"},
                     {"2 cos x + (sin 2x", "2 cos x + (sin 2x)"},
                     {"e^(-x^2", "e^(-x^2)"}};
        for (const auto &c : cases) {
            const QString text = QString::fromUtf8(c.text);
            const Expression typed = Expression::parse(text), closed = typed.closed();
            QVERIFY2(typed.hasError() && !typed.isValid(), c.text);
            QVERIFY2(closed.isValid(), c.text);
            QCOMPARE(closed.text(), text);
            const Expression whole = Expression::parse(QString::fromUtf8(c.closed));
            QVERIFY(whole.isValid());
            for (const double x : {.5, 2., 7.5})
                QCOMPARE(closed.evaluate(x), whole.evaluate(x));
        }
    }

    void closesNothingElse() {
        for (const char *text : {"", "y =", "x", "sin(x)", "|x|", "sin(", "(", "|", "sin(x +", "2(x - (", "sin(x) +", "max(x",
                                 "max(1,", "atan2(1", "sin(1, 2", "(1, 2", "|x)", "(x|", "(|x)", "x + 1)", "foo(x", "sin(2 3",
                                 "sin x (x + 1", "f(x"}) {
            const Expression closed = Expression::parse(QString::fromUtf8(text)).closed();
            QVERIFY2(!closed.isValid(), text);
            QVERIFY2(std::isnan(closed.evaluate(1)), text);
        }
        QVERIFY(!Expression::parse(QString(100000, '(') + "x").closed().isValid());
    }

    // What closed() finds is exactly what typing some closers would have found.
    void closingIsTypingTheClosers() {
        const QStringList parts{"x", "2", "sin", "max", "√", "²", "+", "-", "^", "(", "(", "(", ")", "|", "|", ",", " ", "y ="};
        QStringList endings{""};
        for (int i = 0; i < 15; ++i)
            endings << endings.at(i) + ")" << endings.at(i) + "|";
        quint32 seed = 7;
        int closable = 0;
        for (int i = 0; i < 40000; ++i) {
            QString text;
            for (int n = 0; n < 2 + i % 7; ++n) {
                seed = seed * 1664525 + 1013904223;
                text += parts[(seed >> 16) % parts.size()];
            }
            if (text.count('(') + text.count('|') > 4)
                continue;
            const Expression typed = Expression::parse(text), closed = typed.closed();
            Expression whole;
            if (typed.hasError()) {
                for (const QString &ending : endings) {
                    whole = Expression::parse(text + ending);
                    if (whole.isValid())
                        break;
                }
            }
            QVERIFY2(closed.isValid() == whole.isValid(), qPrintable(text));
            closable += closed.isValid();
            const double a = closed.evaluate(1.5), b = whole.evaluate(1.5);
            QVERIFY2(a == b || (std::isnan(a) && std::isnan(b)), qPrintable(text));
        }
        QVERIFY(closable > 500);
    }

    void theErrorFollowsALanguageSwitch() {
        const Expression expression = Expression::parse("sin(1, 2)");
        QCOMPARE(expression.errorText(), QString("sin takes 1 value"));
        QTemporaryDir dir;
        QFile file(dir.path() + "/language");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("da\n");
        file.close();
        Translator danish(file.fileName());
        QCoreApplication::installTranslator(&danish);
        const QString text = expression.errorText();
        QCoreApplication::removeTranslator(&danish);
        QCOMPARE(text, QString("sin tager 1 værdi"));
    }

    void survivesAnything() {
        // Deep nesting is turned down rather than overflowing either stack, and
        // what would take too long to draw rather than freezing the graph.
        const int many = 100000;
        for (const QString &text :
             {QString(many, '('), QString(many, '|'), QString("2^").repeated(many) + "x", QString("sin ").repeated(many) + "x",
              QString("sin(").repeated(many), QString("1+x*(").repeated(many), QString("√").repeated(many) + "x",
              QString("max(1,").repeated(many)}) {
            const Expression expression = Expression::parse(text);
            QCOMPARE(expression.errorText(), QString("Too many levels of nesting"));
            QVERIFY(std::isnan(expression.evaluate(1)));
        }
        CHECK_VALUES({{(QByteArray(100, '(') + "x" + QByteArray(100, ')')).constData(), 3, 3},
                      {(QByteArray(many, '-') + "x").constData(), 3, 3},
                      {("0" + QByteArray("+x").repeated(900)).constData(), 1, 900},
                      {QByteArray(900, 'x').constData(), 1, 1},
                      {("max(0" + QByteArray(",x").repeated(900) + ")").constData(), 3, 3}});
        for (const QString &text : {"0" + QString("+x").repeated(many), QString(many, 'x'), "max(0" + QString(",x").repeated(many) + ")"}) {
            const Expression expression = Expression::parse(text);
            QCOMPARE(expression.errorText(), QString("Too long to graph"));
            QCOMPARE(expression.errorLength(), 1);
        }
    }

    void survivesRandomInput() {
        // Every short string of tokens has to end in exactly one of valid,
        // empty, or wrong, with the error inside the text.
        const QStringList parts{"x", "2", ".", "e", "sin", "max", "log2", "√", "²", "⁻", "+", "-", "*", "/", "^",
                                "(", ")", "|", ",", "=", "y", " ", "π", "#"};
        quint32 seed = 1;
        for (int i = 0; i < 100000; ++i) {
            QString text;
            for (int n = 0; n < 1 + i % 9; ++n) {
                seed = seed * 1664525 + 1013904223;
                text += parts[(seed >> 16) % parts.size()];
            }
            const Expression expression = Expression::parse(text);
            expression.evaluate(1.5);
            QVERIFY2(expression.isValid() + expression.isEmpty() + expression.hasError() == 1, qPrintable(text));
            QVERIFY2(expression.errorPosition() >= 0 && expression.errorLength() >= 0
                         && expression.errorPosition() + expression.errorLength() <= text.size(),
                     qPrintable(text));
            QVERIFY2(expression.hasError() != expression.errorText().isEmpty(), qPrintable(text));
        }
    }

    void listsItsNames() {
        QCOMPARE(Expression::constantNames(), QStringList({"pi", "e", "tau"}));
        const QStringList functions = Expression::functionNames();
        for (const char *name : {"sin", "sqrt", "ln", "log2", "min", "mod"})
            QVERIFY2(functions.contains(name), name);
        QVERIFY(!functions.contains("arcsin"));
        QVERIFY(!functions.contains("x"));
        // Every name shown works, with one value or with two.
        for (const QString &name : functions)
            QVERIFY2(Expression::parse(name + "(x)").isValid() || Expression::parse(name + "(x, 1)").isValid(),
                     qPrintable(name));
    }

    void copiesEvaluateOnSeveralThreads() {
        std::atomic<int> wrong = 0;
        std::vector<std::thread> threads;
        {
            // The threads' copies outlive the original.
            const Expression expression = Expression::parse("sin(x)^2 + max(x, 1)/3");
            for (int t = 0; t < 8; ++t) {
                const std::function<double(double)> curve = [expression](double x) { return expression.evaluate(x); };
                threads.emplace_back([curve, t, &wrong] {
                    for (int i = 0; i < 50000; ++i) {
                        const double x = t + i * 1e-4;
                        const auto copy = curve;
                        if (!close(copy(x), std::pow(std::sin(x), 2) + std::max(x, 1.0) / 3))
                            ++wrong;
                    }
                });
            }
        }
        for (std::thread &thread : threads)
            thread.join();
        QCOMPARE(wrong.load(), 0);
    }

    void evaluatesFast() {
        // Around 20 ms on a desktop; the limit only catches something like
        // parsing or allocating for every point, even on a busy CI machine.
        const Expression expression = Expression::parse("sin(x)^2 + x/3");
        // The processor's time, which stands still while other programs run.
        const std::clock_t start = std::clock();
        double total = 0;
        for (int i = 0; i < 1000000; ++i)
            total += expression.evaluate(i * 1e-5);
        const double elapsed = 1000. * (std::clock() - start) / CLOCKS_PER_SEC;
        QVERIFY(std::isfinite(total));
        qInfo("A million evaluations took %.0f ms", elapsed);
        QVERIFY2(elapsed < 800, qPrintable(QString("took %1 ms").arg(elapsed)));
    }

private:
    QTemporaryDir m_dir;
    std::unique_ptr<Translator> m_translator;
};

QTEST_MAIN(ExpressionTests)
#include "expression_tests.moc"
