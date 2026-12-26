#pragma once

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include <memory>

// What the user typed after "y =", parsed once into a small program that
// evaluate() then runs for every point of the curve. A copy shares the program,
// which never changes once built, so copies are cheap and any number of threads
// can evaluate at the same time.
//
// The language is ordinary math in the one variable x: + - * / ^, parentheses,
// |x|, functions in radians, and the constants pi, e and tau. Where people leave
// something out and only one reading makes sense, it is filled in: 2x, xsin(x),
// sin x, sin²(x). Where two readings do, it is an error that says what to write.
class Expression {
    Q_DECLARE_TR_FUNCTIONS(Expression)

public:
    Expression();
    static Expression parse(const QString &text);

    // Exactly as typed.
    QString text() const { return m_text; }
    // Nothing to draw and nothing wrong: blank, or only "y =".
    bool isEmpty() const { return !m_program && m_error == Error::None; }
    bool isValid() const { return m_program != nullptr; }

    // NaN where the expression is undefined, and everywhere if it isn't valid.
    // Dividing by zero follows IEEE, so 1/x is infinite at 0.
    double evaluate(double x) const;

    bool hasError() const { return m_error != Error::None; }
    // The offending part of text(), with length 0 when it is the end of the text.
    int errorPosition() const { return m_errorPosition; }
    int errorLength() const { return m_errorLength; }
    // Translated on every call rather than kept, so asking again after a
    // language switch gives the new language.
    QString errorText() const;
    // This text read as if the parentheses and bars still open at its very end had
    // been closed, as in "sin(x". Not valid when anything else is wrong with it,
    // or when it needs no closing. Its text() is still the text as typed.
    Expression closed() const;

    // The names worth showing the user; other spellings (arcsin, sgn, π) also work.
    static QStringList functionNames();
    static QStringList constantNames();

private:
    enum class Error {
        None,
        UnknownFunction,
        UnknownName,
        UnknownVariable,
        BadNumber,
        UnexpectedCharacter,
        AdjacentNumbers,
        MissingValueBefore,
        MissingValueAfter,
        MissingParenthesis,
        MissingBar,
        ExtraParenthesis,
        MisplacedComma,
        MisplacedEquals,
        AmbiguousArgument,
        FunctionPower,
        ValueCount,
        TooFewValues,
        TooDeep,
        TooLong,
    };
    struct Program;
    class Parser;

    QString m_text;
    std::shared_ptr<const Program> m_program;
    Error m_error = Error::None;
    int m_errorPosition = 0;
    int m_errorLength = 0;
    // What errorText() fills its sentence with.
    QString m_errorSubject;
    QString m_errorOther;
    int m_errorCount = 0;
};
