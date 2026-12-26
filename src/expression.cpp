#include "expression.h"

#include <QList>
#include <QStringView>

#include <cmath>
#include <utility>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;

// evaluate() keeps its values in a fixed array so it never allocates, and the
// parser recurses, so both have a limit. No formula a person writes comes near.
constexpr int kMaxStack = 128;
constexpr int kMaxNesting = 200;
// The graph runs the program for thousands of points in every frame, so a pasted
// file that happens to parse would freeze the window. This is a few hundred terms.
constexpr int kMaxInstructions = 2000;

enum class Op : unsigned char {
    Constant, Variable,
    // One operand.
    Negate, Square, Cube,
    Sin, Cos, Tan, Sec, Csc, Cot,
    Asin, Acos, Atan,
    Sinh, Cosh, Tanh, Sech, Csch, Coth,
    Asinh, Acosh, Atanh,
    Sqrt, Cbrt, Exp, Ln, Log, Log2,
    Abs, Sign, Floor, Ceil, Round, Trunc,
    // Two operands, so the order here matters to isBinary().
    Add, Subtract, Multiply, Divide, Power,
    Min, Max, Mod, Atan2, Hypot,
};

constexpr bool isBinary(Op op) { return op >= Op::Add; }

struct Instruction {
    Op op;
    double value;
};

// The remainder takes the divisor's sign, so mod(x, 2) is one even sawtooth
// across zero rather than C's, which flips there.
double floorMod(double a, double b) {
    const double rest = std::fmod(a, b);
    return rest != 0 && (rest < 0) != (b < 0) ? rest + b : rest;
}

inline double unary(Op op, double a) {
    switch (op) {
    case Op::Negate: return -a;
    case Op::Square: return a * a;
    case Op::Cube: return a * a * a;
    case Op::Sin: return std::sin(a);
    case Op::Cos: return std::cos(a);
    case Op::Tan: return std::tan(a);
    case Op::Sec: return 1 / std::cos(a);
    case Op::Csc: return 1 / std::sin(a);
    case Op::Cot: return 1 / std::tan(a);
    case Op::Asin: return std::asin(a);
    case Op::Acos: return std::acos(a);
    case Op::Atan: return std::atan(a);
    case Op::Sinh: return std::sinh(a);
    case Op::Cosh: return std::cosh(a);
    case Op::Tanh: return std::tanh(a);
    case Op::Sech: return 1 / std::cosh(a);
    case Op::Csch: return 1 / std::sinh(a);
    case Op::Coth: return 1 / std::tanh(a);
    case Op::Asinh: return std::asinh(a);
    case Op::Acosh: return std::acosh(a);
    case Op::Atanh: return std::atanh(a);
    case Op::Sqrt: return std::sqrt(a);
    case Op::Cbrt: return std::cbrt(a);
    case Op::Exp: return std::exp(a);
    case Op::Ln: return std::log(a);
    case Op::Log: return std::log10(a);
    case Op::Log2: return std::log2(a);
    case Op::Abs: return std::fabs(a);
    case Op::Sign: return a > 0 ? 1 : a < 0 ? -1 : a;
    case Op::Floor: return std::floor(a);
    case Op::Ceil: return std::ceil(a);
    case Op::Round: return std::round(a);
    case Op::Trunc: return std::trunc(a);
    default: return qQNaN();
    }
}

inline double binary(Op op, double a, double b) {
    switch (op) {
    case Op::Add: return a + b;
    case Op::Subtract: return a - b;
    case Op::Multiply: return a * b;
    case Op::Divide: return a / b;
    case Op::Power: return std::pow(a, b);
    // Unlike fmin and fmax, undefined wins: max(sqrt(x), 0) has no curve where
    // sqrt(x) has none.
    case Op::Min: return a < b || std::isnan(a) ? a : b;
    case Op::Max: return a > b || std::isnan(a) ? a : b;
    case Op::Mod: return floorMod(a, b);
    case Op::Atan2: return std::atan2(a, b);
    case Op::Hypot: return std::hypot(a, b);
    default: return qQNaN();
    }
}

enum class Kind {
    Number, Variable, Constant, Function,
    Plus, Minus, Times, Divide, Power, Superscript,
    Open, Close, Comma, Bar, End,
};

constexpr int kAnyCount = -1;

struct Name {
    QStringView text;
    Kind kind;
    Op op = Op::Constant;
    int minimum = 1;
    int maximum = 1;
    double value = 0;
    // Another spelling of a name above it, understood but not advertised.
    bool alias = false;
};

constexpr Name function(QStringView text, Op op, int minimum = 1, int maximum = 1) {
    return {text, Kind::Function, op, minimum, maximum, 0, false};
}
constexpr Name functionAlias(QStringView text, Op op, int minimum = 1, int maximum = 1) {
    return {text, Kind::Function, op, minimum, maximum, 0, true};
}
constexpr Name constant(QStringView text, double value, bool alias = false) {
    return {text, Kind::Constant, Op::Constant, 0, 0, value, alias};
}

// In the order the help shows them.
constexpr Name kNames[] = {
    {u"x", Kind::Variable, Op::Variable, 0, 0, 0, false},
    constant(u"pi", kPi),
    constant(u"e", kE),
    constant(u"tau", 2 * kPi),
    constant(u"\u03c0", kPi, true),
    constant(u"\u03c4", 2 * kPi, true),
    function(u"sin", Op::Sin),
    function(u"cos", Op::Cos),
    function(u"tan", Op::Tan),
    function(u"sec", Op::Sec),
    function(u"csc", Op::Csc),
    function(u"cot", Op::Cot),
    function(u"asin", Op::Asin),
    function(u"acos", Op::Acos),
    function(u"atan", Op::Atan),
    function(u"atan2", Op::Atan2, 2, 2),
    function(u"sinh", Op::Sinh),
    function(u"cosh", Op::Cosh),
    function(u"tanh", Op::Tanh),
    function(u"sech", Op::Sech),
    function(u"csch", Op::Csch),
    function(u"coth", Op::Coth),
    function(u"asinh", Op::Asinh),
    function(u"acosh", Op::Acosh),
    function(u"atanh", Op::Atanh),
    function(u"sqrt", Op::Sqrt),
    function(u"cbrt", Op::Cbrt),
    function(u"exp", Op::Exp),
    function(u"ln", Op::Ln),
    function(u"log", Op::Log),
    function(u"log2", Op::Log2),
    function(u"abs", Op::Abs),
    function(u"sign", Op::Sign),
    function(u"floor", Op::Floor),
    function(u"ceil", Op::Ceil),
    function(u"round", Op::Round),
    function(u"trunc", Op::Trunc),
    function(u"min", Op::Min, 2, kAnyCount),
    function(u"max", Op::Max, 2, kAnyCount),
    function(u"mod", Op::Mod, 2, 2),
    function(u"hypot", Op::Hypot, 2, 2),
    functionAlias(u"arcsin", Op::Asin),
    functionAlias(u"arccos", Op::Acos),
    functionAlias(u"arctan", Op::Atan),
    functionAlias(u"arctan2", Op::Atan2, 2, 2),
    functionAlias(u"arcsinh", Op::Asinh),
    functionAlias(u"arccosh", Op::Acosh),
    functionAlias(u"arctanh", Op::Atanh),
    functionAlias(u"arsinh", Op::Asinh),
    functionAlias(u"arcosh", Op::Acosh),
    functionAlias(u"artanh", Op::Atanh),
    functionAlias(u"log10", Op::Log),
    functionAlias(u"sgn", Op::Sign),
    functionAlias(u"pow", Op::Power, 2, 2),
};

// The root signs are functions too, but reach over less than a word does (see
// Parser::looseArgument), and never take part in a run of letters.
constexpr Name kSquareRoot = functionAlias(u"\u221a", Op::Sqrt);
constexpr Name kCubeRoot = functionAlias(u"\u221b", Op::Cbrt);

bool isRootSign(const Name *name) { return name == &kSquareRoot || name == &kCubeRoot; }

struct Token {
    Kind kind;
    int start;
    int length;
    double value = 0;
    const Name *name = nullptr;
};

QStringList advertised(Kind kind) {
    QStringList names;
    for (const Name &name : kNames)
        if (name.kind == kind && !name.alias)
            names << name.text.toString();
    return names;
}

bool isAsciiDigit(QChar c) { return c >= u'0' && c <= u'9'; }

// The value of ⁰ to ⁹, or -1.
int superscriptDigit(QChar c) {
    switch (c.unicode()) {
    case 0x00b9: return 1;
    case 0x00b2: return 2;
    case 0x00b3: return 3;
    case 0x2070: return 0;
    default: return c.unicode() >= 0x2074 && c.unicode() <= 0x2079 ? c.unicode() - 0x2070 : -1;
    }
}

constexpr char16_t kSuperscriptMinus = 0x207b;

// Only A to Z: lowering every letter would turn Π, the product sign, into π.
QString lowered(QStringView text) {
    QString result = text.toString();
    for (QChar &c : result)
        if (c >= u'A' && c <= u'Z')
            c = QChar(c.unicode() + 32);
    return result;
}

// A pasted paragraph would otherwise be quoted back whole.
QString shortened(QStringView text) {
    return text.size() > 24 ? text.left(23).toString() + QChar(0x2026) : text.toString();
}

} // namespace

struct Expression::Program {
    std::vector<Instruction> code;
};

// Splits the text into tokens, then compiles them by recursive descent:
//
//   sum      = product { (+|-) product }
//   product  = signed { (*|/) signed | power }        (the last is 2x)
//   signed   = { +|- } power
//   power    = primary { superscript } [ ^ signed ]
//   primary  = number | constant | x | ( sum ) | |sum| | function argument
//
// Every step returns false once something is wrong, with the first error kept.
class Expression::Parser {
public:
    // Closing means that whatever is still open where the text ends counts as
    // closed there.
    Parser(Expression &result, bool closing = false)
        : m_result(result), m_text(result.m_text), m_closing(closing) {}

    void run() {
        const int start = afterPrefix();
        if (QStringView(m_text).mid(start).trimmed().isEmpty())
            return;
        if (!tokenize(start) || !sum())
            return;
        switch (peek().kind) {
        case Kind::End:
            m_program->code.shrink_to_fit();
            m_result.m_program = std::move(m_program);
            return;
        case Kind::Comma:
            fail(Error::MisplacedComma, peek());
            return;
        default:
            fail(Error::ExtraParenthesis, peek());
        }
    }

private:
    // Tokens

    int skipSpace(int i) const {
        while (i < m_text.size() && m_text[i].isSpace())
            ++i;
        return i;
    }

    QChar at(int i) const { return i < m_text.size() ? m_text[i] : QChar(); }

    // Where the expression starts: after "y =", or "f(x) =" with any letter
    // that doesn't already mean something, or at the start of the text.
    int afterPrefix() const {
        int i = skipSpace(0);
        const QChar name = at(i).toLower();
        if (name < u'a' || name > u'z' || name == u'x' || name == u'e')
            return 0;
        i = skipSpace(i + 1);
        if (at(i) == u'(') {
            i = skipSpace(i + 1);
            if (at(i).toLower() != u'x')
                return 0;
            i = skipSpace(i + 1);
            if (at(i) != u')')
                return 0;
            i = skipSpace(i + 1);
        } else if (name != u'y') {
            return 0;
        }
        return at(i) == u'=' ? i + 1 : 0;
    }

    void add(Kind kind, int start, int length, double value = 0, const Name *name = nullptr) {
        m_tokens.append({kind, start, length, value, name});
    }

    bool tokenize(int i) {
        const int size = int(m_text.size());
        while ((i = skipSpace(i)) < size) {
            const QChar c = m_text[i];
            const int start = i;
            if (isAsciiDigit(c) || c == u'.') {
                if (!number(&i))
                    return false;
                continue;
            }
            if (c.isLetter()) {
                if (!names(&i))
                    return false;
                continue;
            }
            if (superscriptDigit(c) >= 0 || c == QChar(kSuperscriptMinus)) {
                if (!superscript(&i))
                    return false;
                continue;
            }
            ++i;
            switch (c.unicode()) {
            case u'+': add(Kind::Plus, start, 1); break;
            // The minus sign, and the en dash that word processors put in its place.
            case u'-': case 0x2212: case 0x2013: add(Kind::Minus, start, 1); break;
            case u'*':
                if (at(i) == u'*') {
                    ++i;
                    add(Kind::Power, start, 2);
                } else {
                    add(Kind::Times, start, 1);
                }
                break;
            // × · ⋅ ∙ ∗
            case 0x00d7: case 0x00b7: case 0x22c5: case 0x2219: case 0x2217: add(Kind::Times, start, 1); break;
            // ÷ ∕ ⁄
            case u'/': case 0x00f7: case 0x2215: case 0x2044: add(Kind::Divide, start, 1); break;
            case u'^': add(Kind::Power, start, 1); break;
            case u'(': add(Kind::Open, start, 1); break;
            case u')': add(Kind::Close, start, 1); break;
            case u',': add(Kind::Comma, start, 1); break;
            case u'|': add(Kind::Bar, start, 1); break;
            case 0x221a: add(Kind::Function, start, 1, 0, &kSquareRoot); break;
            case 0x221b: add(Kind::Function, start, 1, 0, &kCubeRoot); break;
            case u'=': return fail(Error::MisplacedEquals, start, 1);
            default: {
                // An emoji is two units; pointing at half of one would show a box.
                const int length = c.isHighSurrogate() && at(i).isLowSurrogate() ? 2 : 1;
                return fail(Error::UnexpectedCharacter, start, length, m_text.mid(start, length));
            }
            }
        }
        add(Kind::End, size, 0);
        return true;
    }

    bool number(int *i) {
        const int start = *i;
        int end = start;
        int digits = 0;
        auto skipDigits = [&] {
            for (; isAsciiDigit(at(end)); ++end)
                ++digits;
        };
        skipDigits();
        if (at(end) == u'.') {
            ++end;
            skipDigits();
        }
        // Only an exponent if a digit follows: 2e is 2·e, and 2e-x is 2·e − x.
        if (digits && at(end).toLower() == u'e') {
            const int sign = at(end + 1) == u'-' || at(end + 1) == u'+' ? 1 : 0;
            if (isAsciiDigit(at(end + 1 + sign))) {
                end += 1 + sign;
                skipDigits();
            }
        }
        if (!digits || at(end) == u'.') {
            while (isAsciiDigit(at(end)) || at(end) == u'.')
                ++end;
            return fail(Error::BadNumber, start, end - start, m_text.mid(start, end - start));
        }
        // "2 3" is likelier a lost operator, or a thousands space, than a product.
        const QString text = m_text.mid(start, end - start);
        if (!m_tokens.isEmpty() && m_tokens.last().kind == Kind::Number)
            return fail(Error::AdjacentNumbers, start, end - start, source(m_tokens.last()), text);
        // QString::toDouble always reads the C locale, and gives infinity or
        // zero for what a double can't hold.
        add(Kind::Number, start, end - start, text.toDouble());
        *i = end;
        return true;
    }

    bool superscript(int *i) {
        const int start = *i;
        const bool negative = at(*i) == QChar(kSuperscriptMinus);
        if (negative)
            ++*i;
        const int digits = *i;
        double value = 0;
        for (int digit; (digit = superscriptDigit(at(*i))) >= 0; ++*i)
            value = value * 10 + digit;
        if (*i == digits)
            return fail(Error::UnexpectedCharacter, start, 1, m_text.mid(start, 1));
        add(Kind::Superscript, start, *i - start, negative ? -value : value);
        return true;
    }

    // A run of letters: one name, or several written together (xsin, pix).
    bool names(int *i) {
        const int start = *i;
        int end = start;
        while (at(end).isLetter())
            ++end;
        QString run = lowered(QStringView(m_text).mid(start, end - start));

        // The names that end in digits. log25 is log 25 and atan2x is atan 2x,
        // so the digits only belong to the name when they are exactly those,
        // and for atan2 only before the parenthesis its two values need.
        int digitsEnd = end;
        while (isAsciiDigit(at(digitsEnd)))
            ++digitsEnd;
        if (digitsEnd > end && at(digitsEnd) != u'.') {
            const QStringView digits = QStringView(m_text).mid(end, digitsEnd - end);
            const bool logarithm = run.endsWith(u"log") && (digits == u"2" || digits == u"10");
            const bool angle = (run.endsWith(u"atan") || run.endsWith(u"arctan")) && digits == u"2"
                               && at(skipSpace(digitsEnd)) == u'(';
            if (logarithm || angle) {
                run += digits;
                end = digitsEnd;
            }
        }

        // From the end backwards: the longest name at each letter from which
        // the rest of the run is names too. So exp is one name, and expi, where
        // that would leave an i over, is e·x·pi.
        const int size = int(run.size());
        std::vector<const Name *> longest(size + 1, nullptr);
        for (int from = size - 1; from >= 0; --from) {
            for (const Name &name : kNames) {
                const int next = from + int(name.text.size());
                if (next <= size && (next == size || longest[next])
                    && (!longest[from] || name.text.size() > longest[from]->text.size())
                    && QStringView(run).mid(from, name.text.size()) == name.text)
                    longest[from] = &name;
            }
        }
        if (!longest[0]) {
            const Error error = at(skipSpace(end)) == u'(' ? Error::UnknownFunction
                                : size == 1                ? Error::UnknownVariable
                                                           : Error::UnknownName;
            return fail(error, start, end - start, shortened(QStringView(m_text).mid(start, end - start)));
        }
        for (int from = 0; from < size;) {
            const Name *name = longest[from];
            const int length = int(name->text.size());
            add(name->kind, start + from, length, name->value, name);
            from += length;
        }
        *i = end;
        return true;
    }

    QString source(const Token &token) const { return shortened(QStringView(m_text).mid(token.start, token.length)); }

    // Errors

    bool fail(Error error, int position, int length, const QString &subject = {}, const QString &other = {},
              int count = 0) {
        m_result.m_error = error;
        m_result.m_errorPosition = position;
        m_result.m_errorLength = length;
        m_result.m_errorSubject = subject;
        m_result.m_errorOther = other;
        m_result.m_errorCount = count;
        return false;
    }

    bool fail(Error error, const Token &token, const QString &subject = {}) {
        return fail(error, token.start, token.length, subject);
    }

    bool failMissingValue() {
        if (m_next == 0)
            return fail(Error::MissingValueBefore, peek(), source(peek()));
        return fail(Error::MissingValueAfter, peek(), source(m_tokens[m_next - 1]));
    }

    bool failValueCount(const Token &function) {
        const bool any = function.name->maximum == kAnyCount;
        return fail(any ? Error::TooFewValues : Error::ValueCount, function.start, function.length,
                    function.name->text.toString(), {}, function.name->minimum);
    }

    // Code

    bool push(Op op, double value, const Token &token) {
        if (++m_depth > kMaxStack)
            return fail(Error::TooDeep, token);
        if (int(m_program->code.size()) >= kMaxInstructions)
            return fail(Error::TooLong, token);
        m_program->code.push_back({op, value});
        return true;
    }

    bool lastIsConstant(int back = 1) const {
        const auto &code = m_program->code;
        return int(code.size()) >= back && code[code.size() - back].op == Op::Constant;
    }

    // Operations on constants alone are done now rather than for every point.
    void apply(Op op) {
        auto &code = m_program->code;
        if (!isBinary(op)) {
            if (lastIsConstant())
                code.back().value = unary(op, code.back().value);
            else
                code.push_back({op, 0});
            return;
        }
        --m_depth;
        if (lastIsConstant() && lastIsConstant(2)) {
            const double right = code.back().value;
            code.pop_back();
            code.back().value = binary(op, code.back().value, right);
        } else if (op == Op::Power && lastIsConstant() && (code.back().value == 2 || code.back().value == 3)) {
            // By far the most common powers, and pow() is slow.
            code.back() = {code.back().value == 2 ? Op::Square : Op::Cube, 0};
        } else {
            code.push_back({op, 0});
        }
    }

    // Grammar

    const Token &peek(int ahead = 0) const { return m_tokens[qMin(m_next + ahead, int(m_tokens.size()) - 1)]; }
    Token take() { return m_tokens[m_next++]; }

    // Whether the next token can be the start of a value. A bar can be either
    // end of one; inside a pair it is the closing end, so |x|x| is a mistake
    // and |x||x| a product.
    bool valueFollows(int ahead = 0) const {
        switch (peek(ahead).kind) {
        case Kind::Number: case Kind::Variable: case Kind::Constant: case Kind::Function: case Kind::Open:
            return true;
        case Kind::Bar:
            return m_bars == 0;
        default:
            return false;
        }
    }

    bool sum() {
        if (!product())
            return false;
        while (peek().kind == Kind::Plus || peek().kind == Kind::Minus) {
            const Op op = take().kind == Kind::Plus ? Op::Add : Op::Subtract;
            if (!product())
                return false;
            apply(op);
        }
        return true;
    }

    bool product() {
        if (!signedPower())
            return false;
        for (;;) {
            if (peek().kind == Kind::Times || peek().kind == Kind::Divide) {
                const Op op = take().kind == Kind::Times ? Op::Multiply : Op::Divide;
                if (!signedPower())
                    return false;
                apply(op);
            } else if (valueFollows()) {
                if (!power())
                    return false;
                apply(Op::Multiply);
            } else {
                return true;
            }
        }
    }

    // The sign covers the power after it: -x^2 is −(x²).
    bool signedPower() {
        const bool negative = signs();
        if (!power())
            return false;
        if (negative)
            apply(Op::Negate);
        return true;
    }

    bool signs() {
        bool negative = false;
        while (peek().kind == Kind::Plus || peek().kind == Kind::Minus)
            negative ^= take().kind == Kind::Minus;
        return negative;
    }

    // Everything that nests passes through here, so this is where depth counts.
    bool power() {
        if (m_nesting >= kMaxNesting)
            return fail(Error::TooDeep, peek());
        ++m_nesting;
        const bool ok = nestedPower();
        --m_nesting;
        return ok;
    }

    bool nestedPower() {
        const size_t start = m_program->code.size();
        if (!primary())
            return false;
        while (peek().kind == Kind::Superscript) {
            const Token exponent = take();
            if (!push(Op::Constant, exponent.value, exponent))
                return false;
            apply(Op::Power);
        }
        if (peek().kind != Kind::Power)
            return true;
        take();
        auto &code = m_program->code;
        // exp() is faster than raising e, and closer.
        const bool natural = code.size() == start + 1 && lastIsConstant() && code.back().value == kE;
        if (natural) {
            code.pop_back();
            --m_depth;
        }
        if (!signedPower())
            return false;
        apply(natural ? Op::Exp : Op::Power);
        return true;
    }

    bool primary() {
        const Token token = peek();
        switch (token.kind) {
        case Kind::Number:
        case Kind::Constant:
            take();
            return push(Op::Constant, token.value, token);
        case Kind::Variable:
            take();
            return push(Op::Variable, 0, token);
        case Kind::Function:
            take();
            return call(token);
        case Kind::Open: {
            take();
            const int bars = std::exchange(m_bars, 0);
            if (!sum())
                return false;
            m_bars = bars;
            if (peek().kind == Kind::Comma)
                return fail(Error::MisplacedComma, peek());
            return close();
        }
        case Kind::Bar:
            take();
            ++m_bars;
            if (!sum())
                return false;
            if (peek().kind == Kind::Comma)
                return fail(Error::MisplacedComma, peek());
            if (peek().kind == Kind::Bar)
                take();
            else if (!closedByEnd())
                return fail(Error::MissingBar, peek());
            --m_bars;
            apply(Op::Abs);
            return true;
        default:
            return failMissingValue();
        }
    }

    bool close() {
        if (peek().kind == Kind::Close)
            take();
        else if (!closedByEnd())
            return fail(Error::MissingParenthesis, peek());
        return true;
    }

    bool closedByEnd() const { return m_closing && peek().kind == Kind::End; }

    bool call(const Token &function) {
        // sin²(x) and sin^2(x) are (sin x)², as in any textbook. sin⁻¹ is asin
        // to some and 1/sin to others, so only a whole power above zero goes here.
        double exponent = 0;
        if (peek().kind == Kind::Superscript) {
            exponent = take().value;
        } else if (peek().kind == Kind::Power) {
            take();
            if (peek().kind == Kind::Number)
                exponent = take().value;
            else
                return fail(Error::FunctionPower, function, function.name->text.toString());
        }
        const bool raised = m_tokens[m_next - 1].start != function.start;
        if (raised && (exponent < 1 || exponent != std::floor(exponent) || !valueFollows()))
            return fail(Error::FunctionPower, function, function.name->text.toString());

        if (!(peek().kind == Kind::Open ? listedArguments(function) : looseArgument(function)))
            return false;
        if (raised) {
            if (!push(Op::Constant, exponent, function))
                return false;
            apply(Op::Power);
        }
        return true;
    }

    // sin(x), max(1, x, x^2)
    bool listedArguments(const Token &function) {
        const Name &name = *function.name;
        take();
        const int bars = std::exchange(m_bars, 0);
        int count = 0;
        if (peek().kind != Kind::Close) {
            for (;;) {
                if (!sum())
                    return false;
                ++count;
                if (name.maximum != kAnyCount && count > name.maximum)
                    return failValueCount(function);
                // min and max take the values in one at a time, so a long
                // list needs no more room than a short one.
                if (count > 1 && isBinary(name.op))
                    apply(name.op);
                if (peek().kind != Kind::Comma)
                    break;
                take();
            }
        }
        m_bars = bars;
        if (!close())
            return false;
        if (count < name.minimum)
            return failValueCount(function);
        if (!isBinary(name.op))
            apply(name.op);
        return true;
    }

    // sin x, without parentheses. The value is the whole product that follows
    // (sin 2x, ln x^2, cos 2pi x), up to an operator or the next function, so
    // sin x cos x is a product of two. sin x (x+1) could be read either way.
    // A root sign covers only the one factor after it: √2x is √2·x.
    bool looseArgument(const Token &function) {
        if (function.name->minimum != 1)
            return failValueCount(function);
        const bool sign = peek().kind == Kind::Plus || peek().kind == Kind::Minus;
        if (!sign && !valueFollows() && peek().kind != Kind::Bar)
            return failValueCount(function);
        const bool negative = signs();
        const bool nested = peek().kind == Kind::Function && !isRootSign(peek().name);
        if (!power())
            return false;
        if (!nested && !isRootSign(function.name)) {
            while (valueFollows()) {
                if (peek().kind == Kind::Function && !isRootSign(peek().name))
                    break;
                if (peek().kind == Kind::Open || peek().kind == Kind::Bar)
                    return fail(Error::AmbiguousArgument, function, function.name->text.toString());
                if (!power())
                    return false;
                apply(Op::Multiply);
            }
        }
        if (negative)
            apply(Op::Negate);
        apply(function.name->op);
        return true;
    }

    Expression &m_result;
    const QString &m_text;
    const bool m_closing;
    QList<Token> m_tokens;
    int m_next = 0;
    std::shared_ptr<Program> m_program = std::make_shared<Program>();
    // How many values the code so far leaves on evaluate()'s stack.
    int m_depth = 0;
    int m_nesting = 0;
    // The |s waiting for their other end within the innermost parentheses.
    int m_bars = 0;
};

Expression::Expression() = default;

Expression Expression::parse(const QString &text) {
    Expression expression;
    expression.m_text = text;
    Parser(expression).run();
    return expression;
}

Expression Expression::closed() const {
    Expression expression;
    // Only at the end of the text has an error no length. With "(x|", or "|x)",
    // something else is in the closer's place.
    if ((m_error == Error::MissingParenthesis || m_error == Error::MissingBar) && m_errorLength == 0) {
        expression.m_text = m_text;
        Parser(expression, true).run();
    }
    return expression;
}

double Expression::evaluate(double x) const {
    if (!m_program)
        return qQNaN();
    // The parser turned down anything that would need more than this.
    double stack[kMaxStack];
    double *top = stack;
    for (const Instruction &instruction : m_program->code) {
        if (instruction.op == Op::Constant) {
            *top++ = instruction.value;
        } else if (instruction.op == Op::Variable) {
            *top++ = x;
        } else if (isBinary(instruction.op)) {
            --top;
            top[-1] = binary(instruction.op, top[-1], *top);
        } else {
            top[-1] = unary(instruction.op, top[-1]);
        }
    }
    return top[-1];
}

QString Expression::errorText() const {
    switch (m_error) {
    case Error::None:
        return {};
    case Error::UnknownFunction:
        return tr("Unknown function “%1”").arg(m_errorSubject);
    case Error::UnknownName:
        return tr("Unknown name “%1”").arg(m_errorSubject);
    case Error::UnknownVariable:
        return tr("Unknown name “%1”; the variable is x").arg(m_errorSubject);
    case Error::BadNumber:
        return tr("“%1” is not a number").arg(m_errorSubject);
    case Error::UnexpectedCharacter:
        return tr("Unexpected “%1”").arg(m_errorSubject);
    case Error::AdjacentNumbers:
        return tr("Missing an operator between “%1” and “%2”").arg(m_errorSubject, m_errorOther);
    case Error::MissingValueBefore:
        return tr("Missing a value before “%1”").arg(m_errorSubject);
    case Error::MissingValueAfter:
        return tr("Missing a value after “%1”").arg(m_errorSubject);
    case Error::MissingParenthesis:
        return tr("Missing closing parenthesis");
    case Error::MissingBar:
        return tr("Missing closing “|”");
    case Error::ExtraParenthesis:
        return tr("Closing parenthesis without an opening one");
    case Error::MisplacedComma:
        return tr("Commas only go between a function’s values; decimals take a period");
    case Error::MisplacedEquals:
        return tr("An equals sign only goes after y or f(x)");
    case Error::AmbiguousArgument:
        return tr("Put the value of %1 in parentheses").arg(m_errorSubject);
    case Error::FunctionPower:
        return tr("Write the power after %1(x)").arg(m_errorSubject);
    case Error::ValueCount:
        return tr("%1 takes %Ln values", nullptr, m_errorCount).arg(m_errorSubject);
    case Error::TooFewValues:
        return tr("%1 needs at least %Ln values", nullptr, m_errorCount).arg(m_errorSubject);
    case Error::TooDeep:
        return tr("Too many levels of nesting");
    case Error::TooLong:
        return tr("Too long to graph");
    }
    return {};
}

QStringList Expression::functionNames() { return advertised(Kind::Function); }

QStringList Expression::constantNames() { return advertised(Kind::Constant); }
