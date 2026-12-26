#include "functionlist.h"

#include <QJsonObject>

#include <algorithm>
#include <utility>

namespace {

bool isBlank(const Expression &expression) {
    return expression.text().trimmed().isEmpty();
}

} // namespace

FunctionList::FunctionList(QObject *parent) : QAbstractListModel(parent) {}

void FunctionList::setColorCount(int count) {
    count = std::max(1, count);
    if (count == m_colorCount)
        return;
    m_colorCount = count;
    emit colorCountChanged();
}

int FunctionList::ghostRow() const {
    const int row = m_editedRow.row();
    const bool shown = has(row) && m_functions.at(row).visible && m_functions.at(row).expression.hasError()
                       && ghost().isValid();
    return shown ? row : -1;
}

int FunctionList::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : count();
}

QVariant FunctionList::data(const QModelIndex &index, int role) const {
    if (!has(index.row()))
        return {};
    const Function &function = m_functions.at(index.row());
    switch (role) {
    case TextRole:
        return function.text();
    case ColorIndexRole:
        return function.colorIndex;
    case VisibleRole:
        return function.visible;
    case ValidRole:
        return function.expression.isValid();
    case EmptyRole:
        return function.expression.isEmpty();
    case ErrorRole:
        return function.expression.hasError() ? function.expression.errorText() : QString("");
    case ErrorPositionRole:
        return function.expression.errorPosition();
    case ErrorLengthRole:
        return function.expression.errorLength();
    case OutOfViewRole:
        return function.outOfView;
    }
    return {};
}

QHash<int, QByteArray> FunctionList::roleNames() const {
    return {
        {TextRole, "text"},
        {ColorIndexRole, "colorIndex"},
        {VisibleRole, "visible"},
        {ValidRole, "valid"},
        {EmptyRole, "empty"},
        {ErrorRole, "error"},
        {ErrorPositionRole, "errorPosition"},
        {ErrorLengthRole, "errorLength"},
        {OutOfViewRole, "outOfView"},
    };
}

int FunctionList::add(const QString &text) {
    const int row = count();
    const Function function{Expression::parse(text), nextColor(m_functions), true};
    insertFunction(row, function);
    record({Step::Add, row, function});
    finishAction();
    return row;
}

void FunctionList::remove(int row) {
    if (!has(row))
        return;
    Function function = m_functions.at(row);
    takeFunction(row);
    if (isBlank(function.expression) && forgetBlank(row, function)) {
        m_redo.clear();
        m_typing = false;
    } else {
        record({Step::Remove, row, function});
    }
    finishAction();
}

void FunctionList::setText(int row, const QString &text) {
    if (!has(row) || m_functions.at(row).text() == text)
        return;
    const Expression before = m_functions.at(row).expression;
    const Expression after = Expression::parse(text);
    if (m_editedRow.row() != row) {
        m_editedRow = index(row);
        m_lastReadable = {};
    }
    // An emptied field starts over. Its curve is already gone from the graph, and
    // the first letter of something new must not bring it back.
    if (after.isEmpty())
        m_lastReadable = {};
    else if (before.isValid())
        m_lastReadable = before;
    // A preview is what the graph showed last, so it is what stays through the
    // characters that can't be read in between, such as the "+" of "sin(x +".
    // Falling back to nothing, or to an older curve, would make it blink.
    else if (m_unclosed.isValid())
        m_lastReadable = m_unclosed;
    m_unclosed = after.closed();
    replaceExpression(row, after);

    // A jump while a row is blank must not come between it and its first text, or
    // undo would stop at the blank row.
    qsizetype lastIndex = m_undo.size() - 1;
    while (lastIndex >= 0 && m_undo.at(lastIndex).kind == Step::Jump)
        --lastIndex;
    const bool jumped = lastIndex < m_undo.size() - 1;
    Step *last = lastIndex >= 0 && m_undo.at(lastIndex).row == row ? &m_undo[lastIndex] : nullptr;
    // A blank row takes its first text into the step that added it even after an
    // endEdit(): that call arrives from the field the cursor just left, once the
    // new row has already been added.
    if (last && last->kind == Step::Add && (m_typing || isBlank(last->function.expression))) {
        last->function.expression = after;
        m_redo.clear();
        m_typing = true;
    } else if (last && last->kind == Step::Edit && (m_typing || (jumped && isBlank(last->after)))) {
        last->after = after;
        m_redo.clear();
        m_typing = true;
        // Typed back to where it began, there is nothing left to undo.
        if (last->before.text() == text) {
            m_undo.removeAt(lastIndex);
            m_typing = false;
        }
    } else {
        record({Step::Edit, row, {}, before, after});
        m_typing = true;
    }
    finishAction();
}

void FunctionList::setVisible(int row, bool visible) {
    if (!has(row) || m_functions.at(row).visible == visible)
        return;
    toggle(row);
    record({Step::Toggle, row});
    finishAction();
}

void FunctionList::setOutOfView(int row, bool outOfView) {
    if (!has(row) || m_functions.at(row).outOfView == outOfView)
        return;
    m_functions[row].outOfView = outOfView;
    emit dataChanged(index(row), index(row), {OutOfViewRole});
}

void FunctionList::endEdit() {
    m_typing = false;
    const bool hadGhost = ghostRow() >= 0;
    m_editedRow = QModelIndex();
    if (hadGhost)
        emit changed();
}

void FunctionList::recordJump(const std::function<void(bool forward)> &replay) {
    record({Step::Jump, -1, {}, {}, {}, replay});
    tellHistory();
}

void FunctionList::mark() { m_mark = {m_functions, m_undo, m_redo}; }

void FunctionList::rewind() {
    if (m_mark.functions.size() != m_functions.size())
        return;
    bool toggled = false;
    for (int row = 0; row < count(); ++row) {
        const Function &was = m_mark.functions.at(row);
        if (m_functions.at(row).visible != was.visible) {
            toggle(row);
            toggled = true;
        }
        // Or a line that says so would go and come back.
        setOutOfView(row, was.outOfView);
    }
    m_undo = m_mark.undo;
    m_redo = m_mark.redo;
    m_typing = false;
    tellHistory();
    if (toggled)
        emit changed();
}

void FunctionList::undo() {
    if (m_undo.isEmpty())
        return;
    const Step step = m_undo.takeLast();
    m_redo.append(step);
    apply(step, false);
    finishHistoryMove(step.row);
}

void FunctionList::redo() {
    if (m_redo.isEmpty())
        return;
    const Step step = m_redo.takeLast();
    m_undo.append(step);
    apply(step, true);
    finishHistoryMove(step.row);
}

void FunctionList::retranslate() {
    if (!m_functions.isEmpty())
        emit dataChanged(index(0), index(count() - 1), {ErrorRole});
}

QJsonArray FunctionList::toJson() const {
    QJsonArray functions;
    for (const Function &function : m_functions) {
        functions.append(QJsonObject{
            {"text", function.text()},
            {"color", function.colorIndex},
            {"visible", function.visible},
        });
    }
    return functions;
}

bool FunctionList::fromJson(const QJsonArray &functions) {
    QList<Function> loaded;
    bool whole = functions.size() <= kMaxLoaded;
    for (const QJsonValue &value : functions) {
        // No one graphs this many, and each one costs a row and a curve, so a
        // damaged file can't hang the window.
        if (loaded.size() == kMaxLoaded)
            break;
        whole = whole && value["text"].isString();
        // A row still blank when the app closed is not worth bringing back.
        const Expression expression = Expression::parse(value["text"].toString());
        if (isBlank(expression))
            continue;
        const int color = value["color"].toInt(-1);
        loaded.append({expression, color < m_colorCount ? color : -1, value["visible"].toBool(true)});
    }
    // Only once every color that is in use is known.
    for (Function &function : loaded) {
        if (function.colorIndex < 0)
            function.colorIndex = nextColor(loaded);
    }

    const bool countChanges = loaded.size() != m_functions.size();
    beginResetModel();
    m_functions = loaded;
    m_undo.clear();
    m_redo.clear();
    m_typing = false;
    endResetModel();
    if (countChanges)
        emit countChanged();
    finishAction();
    return whole;
}

// The lowest color no function has, or once all are taken, the least used.
int FunctionList::nextColor(const QList<Function> &functions) const {
    QList<int> uses(m_colorCount, 0);
    for (const Function &function : functions) {
        if (function.colorIndex >= 0)
            ++uses[function.colorIndex % m_colorCount];
    }
    return int(std::min_element(uses.cbegin(), uses.cend()) - uses.cbegin());
}

void FunctionList::insertFunction(int row, const Function &function) {
    beginInsertRows({}, row, row);
    m_functions.insert(row, function);
    // One that undo brings back was looked for in another view.
    m_functions[row].outOfView = false;
    endInsertRows();
    emit countChanged();
}

void FunctionList::takeFunction(int row) {
    beginRemoveRows({}, row, row);
    m_functions.removeAt(row);
    endRemoveRows();
    emit countChanged();
}

void FunctionList::replaceExpression(int row, const Expression &expression) {
    m_functions[row].expression = expression;
    // Kept from one readable text to the next, or the line that says so would
    // come and go with every letter. Its owner looks again right away.
    m_functions[row].outOfView &= expression.isValid();
    emit dataChanged(index(row), index(row),
                     {TextRole, ValidRole, EmptyRole, ErrorRole, ErrorPositionRole, ErrorLengthRole, OutOfViewRole});
}

void FunctionList::toggle(int row) {
    setOutOfView(row, false);
    m_functions[row].visible = !m_functions.at(row).visible;
    emit dataChanged(index(row), index(row), {VisibleRole});
}

void FunctionList::record(const Step &step) {
    m_redo.clear();
    m_typing = false;
    m_undo.append(step);
    if (m_undo.size() > kHistoryLimit)
        m_undo.removeFirst();
}

// Cleans the history up after a blank row was removed. Returns true when the row
// was added blank within the history, and now was never there. Otherwise the
// removal is a step of its own, and if the row was cleared first, that becomes
// part of the removal: function gets the text from before, for undo to restore.
bool FunctionList::forgetBlank(int row, Function &function) {
    // Steps name a row by where it was at the time, so walking back through the
    // history moves the row as each step is passed.
    QList<qsizetype> own;
    for (qsizetype i = m_undo.size() - 1; i >= 0; --i) {
        const Step &step = m_undo.at(i);
        switch (step.kind) {
        case Step::Add:
            if (step.row == row) {
                own.append(i);
                // The later steps happened below or above a row that is gone.
                for (qsizetype later = i + 1; later < m_undo.size(); ++later) {
                    if (own.contains(later))
                        continue;
                    Step &moved = m_undo[later];
                    if (moved.kind == Step::Add && moved.row <= row)
                        ++row;
                    else if (moved.row > row)
                        --moved.row;
                    else if (moved.kind == Step::Remove)
                        --row;
                }
                // Collected from the newest, so each index is still right.
                for (const qsizetype index : std::as_const(own))
                    m_undo.removeAt(index);
                return true;
            }
            if (step.row < row)
                --row;
            break;
        case Step::Remove:
            if (step.row <= row)
                ++row;
            break;
        case Step::Edit:
            if (step.row != row)
                break;
            if (!isBlank(step.before)) {
                function.expression = step.before;
                m_undo.removeAt(i);
                // Edits since then only went from one blank to another.
                for (const qsizetype index : std::as_const(own)) {
                    if (m_undo.at(index - 1).kind == Step::Edit)
                        m_undo.removeAt(index - 1);
                }
                return false;
            }
            own.append(i);
            break;
        case Step::Toggle:
            if (step.row == row)
                own.append(i);
            break;
        case Step::Jump:
            break;
        }
    }
    return false;
}

void FunctionList::apply(const Step &step, bool forward) {
    switch (step.kind) {
    case Step::Add:
    case Step::Remove:
        if ((step.kind == Step::Add) == forward)
            insertFunction(step.row, step.function);
        else
            takeFunction(step.row);
        break;
    case Step::Edit:
        replaceExpression(step.row, forward ? step.after : step.before);
        break;
    case Step::Toggle:
        toggle(step.row);
        break;
    case Step::Jump:
        step.replay(forward);
        break;
    }
}

void FunctionList::finishHistoryMove(int row) {
    m_typing = false;
    // A jump left the list alone: nothing to save, repaint or select in it.
    if (row < 0) {
        tellHistory();
        return;
    }
    m_editedRow = QModelIndex();
    finishAction();
    emit historyMoved(std::min(row, count() - 1));
}

void FunctionList::finishAction() {
    tellHistory();
    emit changed();
}

void FunctionList::tellHistory() {
    if (m_toldCanUndo != canUndo()) {
        m_toldCanUndo = canUndo();
        emit canUndoChanged();
    }
    if (m_toldCanRedo != canRedo()) {
        m_toldCanRedo = canRedo();
        emit canRedoChanged();
    }
}
