#pragma once

#include <QAbstractListModel>
#include <QJsonArray>
#include <QList>
#include <QPersistentModelIndex>

#include <functional>

#include "expression.h"

// The functions beside the graph, in order, with their undo history. The window
// edits them through the invokables below and the graph reads functions().
//
// In a delegate, read the roles as model.text and model.visible: an Item has
// properties of those names itself, and the bare names mean the item's.
class FunctionList : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int colorCount READ colorCount WRITE setColorCount NOTIFY colorCountChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY canUndoChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY canRedoChanged)

public:
    enum Role {
        TextRole = Qt::UserRole + 1,
        ColorIndexRole,
        VisibleRole,
        ValidRole,
        EmptyRole,
        ErrorRole,
        ErrorPositionRole,
        ErrorLengthRole,
        OutOfViewRole,
    };

    struct Function {
        // Carries the text as typed, so the two can't disagree.
        Expression expression;
        // Which of the theme's curve colors, not the color itself, so a theme
        // switch recolors every curve. A palette can be smaller than the one the
        // index was chosen from, so take it modulo the palette's size.
        int colorIndex = 0;
        bool visible = true;
        // Whether the graph shows none of it, though it is valid and visible. Only
        // the graph's owner can tell, with setOutOfView(). Never saved.
        bool outOfView = false;

        QString text() const { return expression.text(); }
    };

    static constexpr int kHistoryLimit = 200;
    static constexpr int kMaxLoaded = 1000;

    explicit FunctionList(QObject *parent = nullptr);

    // For the painter. Valid until the list next changes; a copy is cheap and
    // safe to hand to another thread.
    const QList<Function> &functions() const { return m_functions; }

    // While what is being typed can't be read, the graph still shows a curve for
    // it, dimmed: what the text is about to say if all it lacks is the closing
    // parentheses at its end, or else the last curve the graph showed for the
    // row, whether that was readable text or such a preview. The row that
    // applies to, or -1. It is no part of the list: nothing saves it, and undo
    // doesn't know about it.
    int ghostRow() const;
    // That curve. Means nothing without a ghostRow().
    const Expression &ghost() const { return m_unclosed.isValid() ? m_unclosed : m_lastReadable; }

    int count() const { return int(m_functions.size()); }
    int colorCount() const { return m_colorCount; }
    void setColorCount(int count);
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Each is one undo step, and a row that doesn't exist is ignored. There are
    // three exceptions, all so that undo never stops at a blank row, which the
    // window would then clear away and lose the redo side:
    // - Typing in one row is one step until endEdit() or another action, and
    //   typing in a row just added blank is part of adding it.
    // - Removing a row that was added and never kept any text forgets both.
    // - Removing a row that was cleared undoes to the text it had before.
    Q_INVOKABLE int add(const QString &text = {});
    Q_INVOKABLE void remove(int row);
    Q_INVOKABLE void setText(int row, const QString &text);
    Q_INVOKABLE void setVisible(int row, bool visible);

    // Nothing to undo, save or repaint, so changed() stays silent.
    void setOutOfView(int row, bool outOfView);

    // The field lost the cursor, so typing in it again is a new step, and a
    // ghost goes: past the edit it would match nothing in the list.
    Q_INVOKABLE void endEdit();
    // Something outside the list was done that undo should take back in its turn,
    // such as a jump of the view. The one history keeps the order of everything.
    // It is called with false to undo that and true to redo it, and must not
    // change the list or its history.
    void recordJump(const std::function<void(bool forward)> &replay);
    // Remembers the functions and the history, for rewind() to make what was done
    // since never have happened: unlike undo() it leaves nothing to redo, and it
    // brings back the redo steps that were dropped. In between, functions may have
    // been hidden and shown and jumps recorded, but nothing else.
    void mark();
    void rewind();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    // Error messages are translated when they are read, so views have to be told
    // to read them again after a language switch.
    Q_INVOKABLE void retranslate();

    QJsonArray toJson() const;
    // Replaces the list and forgets the history. Set colorCount first: a color
    // outside the palette is replaced. Anything unreadable is skipped, and then
    // this returns false.
    bool fromJson(const QJsonArray &functions);

signals:
    void countChanged();
    void colorCountChanged();
    void canUndoChanged();
    void canRedoChanged();
    // Something to save or repaint changed. Once per action, after the model's
    // own signals.
    void changed();
    // Undo or redo touched this row, for the window to select. When the step took
    // the row away, it is the one now in its place, or -1 in an empty list. Not
    // sent for a jump, which touches no row.
    void historyMoved(int row);

private:
    struct Step {
        enum Kind { Add, Remove, Edit, Toggle, Jump };
        Kind kind;
        int row; // -1 for a Jump.
        Function function = {}; // What Add and Remove put in or took out.
        Expression before = {}; // The two sides of an Edit.
        Expression after = {};
        std::function<void(bool forward)> replay = {}; // What a Jump does.
    };

    bool has(int row) const { return row >= 0 && row < m_functions.size(); }
    int nextColor(const QList<Function> &functions) const;
    void insertFunction(int row, const Function &function);
    void takeFunction(int row);
    void replaceExpression(int row, const Expression &expression);
    void toggle(int row);

    void record(const Step &step);
    bool forgetBlank(int row, Function &function);
    void apply(const Step &step, bool forward);
    void finishHistoryMove(int row);
    void finishAction();
    void tellHistory();

    QList<Function> m_functions;
    int m_colorCount = 8;

    QList<Step> m_undo;
    QList<Step> m_redo;
    struct {
        QList<Function> functions;
        QList<Step> undo;
        QList<Step> redo;
    } m_mark;
    // Whether the next setText on the last step's row continues that step.
    bool m_typing = false;
    // The row being typed in, which follows it when rows above come and go, the
    // last text it had that could be read, and its text now if that only wants
    // closing. Not the same stretch as m_typing, which also ends at another action
    // or when the text is back where it began.
    QPersistentModelIndex m_editedRow;
    Expression m_lastReadable;
    Expression m_unclosed;
    // What the views were last told, to signal only real changes.
    bool m_toldCanUndo = false;
    bool m_toldCanRedo = false;
};
