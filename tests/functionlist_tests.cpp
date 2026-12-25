#include "functionlist.h"

#include <QAbstractItemModelTester>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTest>

class FunctionListTests : public QObject {
    Q_OBJECT

private:
    static QStringList texts(const FunctionList &list) {
        QStringList result;
        for (const FunctionList::Function &function : list.functions())
            result << function.text();
        return result;
    }

    static QList<int> colors(const FunctionList &list) {
        QList<int> result;
        for (const FunctionList::Function &function : list.functions())
            result << function.colorIndex;
        return result;
    }

    static QVariant read(const FunctionList &list, int row, const QByteArray &role) {
        return list.data(list.index(row), list.roleNames().key(role, -1));
    }

    static void type(FunctionList &list, int row, const QString &text) {
        for (int length = 1; length <= text.size(); ++length)
            list.setText(row, text.left(length));
    }

    static int undoSteps(FunctionList &list) {
        int steps = 0;
        for (; list.canUndo(); ++steps)
            list.undo();
        return steps;
    }

    // What a ghost shows, by its value at 3, or NaN without one.
    static double ghostAt3(const FunctionList &list) {
        return list.ghostRow() < 0 ? qQNaN() : list.ghost().evaluate(3);
    }

private slots:
    void rolesDescribeEachFunction() {
        FunctionList list;
        const QList<QByteArray> names = list.roleNames().values();
        QCOMPARE(QSet<QByteArray>(names.begin(), names.end()),
                 (QSet<QByteArray>{"text", "colorIndex", "visible", "valid", "empty", "error", "errorPosition", "errorLength", "outOfView"}));
        list.add("x^2");
        list.add("2 + $");
        list.add();

        QCOMPARE(read(list, 0, "text"), "x^2");
        QCOMPARE(read(list, 0, "colorIndex"), 0);
        QCOMPARE(read(list, 0, "visible"), true);
        QCOMPARE(read(list, 0, "valid"), true);
        QCOMPARE(read(list, 0, "empty"), false);
        QCOMPARE(read(list, 0, "error"), "");

        const Expression wrong = Expression::parse("2 + $");
        QVERIFY(wrong.hasError());
        QCOMPARE(read(list, 1, "valid"), false);
        QCOMPARE(read(list, 1, "error"), wrong.errorText());
        QCOMPARE(read(list, 1, "errorPosition"), wrong.errorPosition());
        QCOMPARE(read(list, 1, "errorLength"), wrong.errorLength());

        QCOMPARE(read(list, 2, "empty"), true);
        QCOMPARE(read(list, 2, "valid"), false);
        QVERIFY(!list.data({}, FunctionList::TextRole).isValid());
        QCOMPARE(list.functions().at(0).expression.evaluate(3), 9.0);
    }

    void actionsSignalOnce() {
        FunctionList list;
        QAbstractItemModelTester tester(&list, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy changed(&list, &FunctionList::changed);
        QSignalSpy counted(&list, &FunctionList::countChanged);
        QSignalSpy inserted(&list, &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(&list, &QAbstractItemModel::rowsRemoved);
        QSignalSpy data(&list, &QAbstractItemModel::dataChanged);

        QCOMPARE(list.add("x"), 0);
        QCOMPARE(list.add("2x"), 1);
        QCOMPARE(inserted.count(), 2);
        QCOMPARE(counted.count(), 2);
        QCOMPARE(changed.count(), 2);

        list.setText(1, "3x");
        QCOMPARE(data.count(), 1);
        QCOMPARE(data.last().at(0).toModelIndex().row(), 1);
        QVERIFY(data.last().at(2).value<QList<int>>().contains(FunctionList::ValidRole));
        QCOMPARE(changed.count(), 3);

        list.setVisible(0, false);
        QCOMPARE(data.last().at(2).value<QList<int>>(), QList<int>{FunctionList::VisibleRole});
        QCOMPARE(changed.count(), 4);
        QCOMPARE(read(list, 0, "visible"), false);

        list.remove(0);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(counted.count(), 3);
        QCOMPARE(changed.count(), 5);
        QCOMPARE(texts(list), QStringList{"3x"});
        QCOMPARE(list.count(), 1);
    }

    void nothingHappensWithoutAChange() {
        FunctionList list;
        list.add("x");
        QSignalSpy changed(&list, &FunctionList::changed);
        for (const int row : {-1, 1, 99}) {
            list.remove(row);
            list.setText(row, "2x");
            list.setVisible(row, false);
        }
        list.setText(0, "x");
        list.setVisible(0, true);
        list.redo();
        QCOMPARE(changed.count(), 0);
        QCOMPARE(undoSteps(list), 1);
    }

    void colorsAreReusedThenShared() {
        FunctionList list;
        list.setColorCount(3);
        for (int i = 0; i < 3; ++i)
            list.add("x");
        list.remove(1);
        list.add("x");
        QCOMPARE(colors(list), (QList<int>{0, 2, 1}));
        list.add("x");
        list.add("x");
        QCOMPARE(colors(list), (QList<int>{0, 2, 1, 0, 1}));
        list.remove(0);
        list.remove(2);
        list.add("x");
        QCOMPARE(colors(list), (QList<int>{2, 1, 1, 0}));
    }

    void colorCountIsAtLeastOne() {
        FunctionList list;
        QCOMPARE(list.colorCount(), 8);
        for (int i = 0; i < 8; ++i)
            list.add("x");
        QSignalSpy spy(&list, &FunctionList::colorCountChanged);
        list.setColorCount(0);
        QCOMPARE(list.colorCount(), 1);
        QCOMPARE(spy.count(), 1);
        // The functions still have the larger palette's colors.
        list.add("x");
        QCOMPARE(colors(list).last(), 0);
    }

    void undoAndRedoEveryAction() {
        FunctionList list;
        QAbstractItemModelTester tester(&list, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy canUndo(&list, &FunctionList::canUndoChanged);
        QSignalSpy canRedo(&list, &FunctionList::canRedoChanged);
        QSignalSpy moved(&list, &FunctionList::historyMoved);
        QSignalSpy changed(&list, &FunctionList::changed);
        list.add("a");
        list.add("b");
        list.setVisible(0, false);
        list.setText(0, "c");
        list.remove(0);
        QCOMPARE(canUndo.count(), 1);
        QCOMPARE(moved.count(), 0);
        changed.clear();

        list.undo();
        QCOMPARE(texts(list), (QStringList{"c", "b"}));
        QCOMPARE(colors(list), (QList<int>{0, 1}));
        QVERIFY(!list.functions().at(0).visible);
        QCOMPARE(moved.last().at(0), 0);
        QCOMPARE(changed.count(), 1);
        QVERIFY(list.canRedo());
        QCOMPARE(canRedo.count(), 1);

        list.undo();
        QCOMPARE(texts(list), (QStringList{"a", "b"}));
        list.undo();
        QVERIFY(list.functions().at(0).visible);
        list.undo();
        QCOMPARE(texts(list), QStringList{"a"});
        QCOMPARE(moved.last().at(0), 0);
        list.undo();
        QCOMPARE(list.count(), 0);
        QCOMPARE(moved.last().at(0), -1);
        QVERIFY(!list.canUndo());
        QCOMPARE(canUndo.count(), 2);

        for (int i = 0; i < 5; ++i)
            list.redo();
        QCOMPARE(texts(list), QStringList{"b"});
        QCOMPARE(colors(list), QList<int>{1});
        QVERIFY(!list.canRedo());
        QCOMPARE(canRedo.count(), 2);
    }

    void aNewActionClearsRedo() {
        FunctionList list;
        list.add("x");
        list.add("2x");
        list.undo();
        list.setVisible(0, false);
        QVERIFY(!list.canRedo());
        list.undo();
        type(list, 0, "y");
        QVERIFY(!list.canRedo());
    }

    void typingIsOneStep() {
        FunctionList list;
        list.add("x");
        type(list, 0, "sin");
        list.undo();
        QCOMPARE(texts(list), QStringList{"x"});
        list.redo();
        QCOMPARE(texts(list), QStringList{"sin"});
    }

    void typingEndsWithTheEditOrAnotherAction() {
        FunctionList list;
        list.add("x");
        list.add("2x");
        list.setText(0, "a");
        list.endEdit();
        list.setText(0, "ab");
        list.setText(1, "c");
        list.setText(0, "abc");
        list.setVisible(0, false);
        list.setText(0, "abcd");

        list.undo();
        QCOMPARE(texts(list), (QStringList{"abc", "c"}));
        list.undo();
        list.undo();
        QCOMPARE(texts(list), (QStringList{"ab", "c"}));
        list.undo();
        QCOMPARE(texts(list), (QStringList{"ab", "2x"}));
        list.undo();
        QCOMPARE(texts(list), (QStringList{"a", "2x"}));
        list.undo();
        QCOMPARE(texts(list), (QStringList{"x", "2x"}));
    }

    void typingAfterAnUndoIsANewStep() {
        FunctionList list;
        list.add("x");
        list.setText(0, "a");
        list.endEdit();
        list.setText(0, "b");
        list.undo();
        list.setText(0, "c");
        list.undo();
        QCOMPARE(texts(list), QStringList{"a"});
    }

    void typingBackIsNoStep() {
        FunctionList list;
        list.add("x");
        list.setText(0, "x2");
        list.setText(0, "x");
        QCOMPARE(undoSteps(list), 1);
    }

    void typingInANewRowIsPartOfAddingIt() {
        FunctionList list;
        list.add();
        // From the field the cursor left for the new row.
        list.endEdit();
        type(list, 0, "sin");
        list.endEdit();
        type(list, 0, "cos");

        list.undo();
        QCOMPARE(texts(list), QStringList{"sin"});
        list.undo();
        QCOMPARE(list.count(), 0);
        list.redo();
        QCOMPARE(texts(list), QStringList{"sin"});
    }

    void aBlankRowLeavesNoTrace() {
        FunctionList list;
        QSignalSpy canUndo(&list, &FunctionList::canUndoChanged);
        list.add();
        list.endEdit();
        list.remove(0);
        QVERIFY(!list.canUndo());
        QVERIFY(!list.canRedo());
        QCOMPARE(canUndo.count(), 2);
    }

    void aBlankRowLeavesNoTraceBetweenOtherActions() {
        FunctionList list;
        list.add("a");
        list.add();
        list.add("b");
        list.setVisible(1, false);
        list.setVisible(2, false);
        list.remove(0);
        list.remove(0);
        QCOMPARE(texts(list), QStringList{"b"});

        list.undo();
        QCOMPARE(texts(list), (QStringList{"a", "b"}));
        QVERIFY(!list.functions().at(1).visible);
        list.undo();
        QVERIFY(list.functions().at(1).visible);
        QCOMPARE(undoSteps(list), 2);
    }

    void removingAClearedRowUndoesToItsText() {
        FunctionList list;
        list.add("x");
        list.setText(0, "");
        list.endEdit();
        list.remove(0);
        list.undo();
        QCOMPARE(texts(list), QStringList{"x"});
        list.redo();
        QCOMPARE(list.count(), 0);
        list.undo();
        QCOMPARE(undoSteps(list), 1);
    }

    void historyIsCapped() {
        FunctionList list;
        list.add("x");
        for (int i = 0; i < FunctionList::kHistoryLimit + 10; ++i)
            list.setVisible(0, i % 2);
        QCOMPARE(undoSteps(list), FunctionList::kHistoryLimit);
        QCOMPARE(list.count(), 1);
    }

    // Whatever was done, undoing all of it is where it began and redoing all of
    // it is where it ended, which the rows in the steps have to be right for.
    void randomHistoriesHoldTogether() {
        QRandomGenerator random(1);
        const QStringList choices{"", " ", "x", "2x", "sin("};
        for (int run = 0; run < 500; ++run) {
            FunctionList list;
            list.fromJson({QJsonObject{{"text", "a"}}, QJsonObject{{"text", "b"}}});
            const QJsonArray start = list.toJson();
            for (int i = 0; i < 40; ++i) {
                const int row = random.bounded(list.count() + 1);
                switch (random.bounded(8)) {
                case 0: list.add(); break;
                case 1: list.add("x"); break;
                case 2:
                case 3: list.remove(row); break;
                case 4: list.setText(row, choices.at(random.bounded(choices.size()))); break;
                case 5: list.setVisible(row, random.bounded(2)); break;
                case 6: list.endEdit(); break;
                case 7: random.bounded(2) ? list.undo() : list.redo(); break;
                }
            }
            while (list.canRedo())
                list.redo();
            const QJsonArray end = list.toJson();
            undoSteps(list);
            QCOMPARE(list.toJson(), start);
            while (list.canRedo())
                list.redo();
            QCOMPARE(list.toJson(), end);
        }
    }

    void aGhostIsTheLastReadableTextOfTheEdit() {
        FunctionList list;
        list.add("2x");
        QCOMPARE(list.ghostRow(), -1);
        list.setText(0, "2x -");
        QCOMPARE(list.ghostRow(), 0);
        QCOMPARE(ghostAt3(list), 6.);
        list.setText(0, "2x - (");
        QCOMPARE(ghostAt3(list), 6.);
        list.setText(0, "2x - 1");
        QCOMPARE(list.ghostRow(), -1);
        list.setText(0, "2x - 1 +");
        QCOMPARE(ghostAt3(list), 5.);
        // Back where it began, which is no undo step, is still the same edit.
        list.setText(0, "2x");
        list.setText(0, "2x *");
        QCOMPARE(ghostAt3(list), 6.);
    }

    void unclosedTextIsPreviewed() {
        FunctionList list;
        list.add();
        // Letter by letter in a new function, where nothing was readable before.
        type(list, 0, "abs(");
        QCOMPARE(list.ghostRow(), -1);
        list.setText(0, "abs(x");
        QCOMPARE(list.ghostRow(), 0);
        QCOMPARE(ghostAt3(list), 3.);
        // What can't be read in between keeps the last preview, so nothing blinks.
        list.setText(0, "abs(x -");
        QCOMPARE(list.ghostRow(), 0);
        QCOMPARE(ghostAt3(list), 3.);
        list.setText(0, "abs(x - 5");
        QCOMPARE(ghostAt3(list), 2.);
        list.setText(0, "abs(x - 5)");
        QCOMPARE(list.ghostRow(), -1);
        QVERIFY(list.functions().first().expression.isValid());

        for (const auto &[text, value] : QList<std::pair<QString, double>>{
                 {"y = 2 ( x + 1 ", 8.}, {"|x - 5", 2.}, {"sqrt(abs(x - 7", 2.}, {"max(1, |x - (4", 1.}}) {
            list.setText(0, "");
            list.setText(0, text);
            QCOMPARE(list.ghostRow(), 0);
            QCOMPARE(ghostAt3(list), value);
            // Only a picture of it: the text and what is wrong with it stay.
            QCOMPARE(read(list, 0, "text"), text);
            QCOMPARE(read(list, 0, "valid"), false);
            QVERIFY(read(list, 0, "error").toString().startsWith("Missing closing"));
        }
    }

    void aPreviewWinsOverTheLastReadableText() {
        FunctionList list;
        list.add("x");
        list.setText(0, "x(");
        QCOMPARE(ghostAt3(list), 3.);
        list.setText(0, "x(x");
        QCOMPARE(ghostAt3(list), 9.);
        // The preview was the last curve on the graph, so it stays, not the older one.
        list.setText(0, "x(x +");
        QCOMPARE(ghostAt3(list), 9.);
        list.setText(0, "x(x + 1");
        QCOMPARE(ghostAt3(list), 12.);
        // An emptied field still starts over.
        list.setText(0, "");
        list.setText(0, "(");
        QCOMPARE(list.ghostRow(), -1);
    }

    void aPreviewEndsAsAGhostDoes() {
        FunctionList list;
        list.add("x");
        list.add();
        list.setText(1, "2(x");
        QCOMPARE(list.ghostRow(), 1);
        list.setVisible(1, false);
        QCOMPARE(list.ghostRow(), -1);
        list.setVisible(1, true);
        QCOMPARE(ghostAt3(list), 6.);
        list.remove(0);
        QCOMPARE(list.ghostRow(), 0);
        QCOMPARE(ghostAt3(list), 6.);
        QSignalSpy changed(&list, &FunctionList::changed);
        list.endEdit();
        QCOMPARE(list.ghostRow(), -1);
        QCOMPARE(changed.count(), 1);

        list.setText(0, "2(x + 1");
        QCOMPARE(ghostAt3(list), 8.);
        list.undo();
        QCOMPARE(list.ghostRow(), -1);
        list.redo();
        QCOMPARE(texts(list), QStringList{"2(x + 1"});
        QCOMPARE(list.ghostRow(), -1);

        // One that was added or loaded is not being typed.
        list.add("3(x");
        QCOMPARE(list.ghostRow(), -1);
        list.setText(1, "4(x");
        QCOMPARE(list.ghostRow(), 1);
        list.fromJson(list.toJson());
        QCOMPARE(list.ghostRow(), -1);
    }

    void aGhostEndsWithTheEdit() {
        FunctionList list;
        list.add("x");
        list.setText(0, "x +");
        QSignalSpy changed(&list, &FunctionList::changed);
        list.endEdit();
        QCOMPARE(list.ghostRow(), -1);
        QCOMPARE(changed.count(), 1); // to repaint without it
        list.endEdit();
        QCOMPARE(changed.count(), 1);
        // The next edit begins with a row that draws nothing.
        list.setText(0, "x + (");
        QCOMPARE(list.ghostRow(), -1);
        list.setText(0, "x + 1");
        list.setText(0, "x + 1 +");
        QCOMPARE(ghostAt3(list), 4.);
    }

    void onlyAnErrorHasAGhost() {
        FunctionList list;
        list.add();
        type(list, 0, "sin(");
        QCOMPARE(list.ghostRow(), -1);

        list.setText(0, "x");
        for (const char *empty : {"", "  ", "y ="}) {
            list.setText(0, "x");
            list.setText(0, empty);
            QCOMPARE(list.ghostRow(), -1);
            // Something new begins, and the old curve stays gone.
            list.setText(0, "(");
            QCOMPARE(list.ghostRow(), -1);
        }
        // Typed over in one go, the field was never empty.
        list.setText(0, "x");
        list.setText(0, "(");
        QCOMPARE(ghostAt3(list), 3.);
    }

    void aHiddenRowHasNoGhost() {
        FunctionList list;
        list.add("x");
        list.setText(0, "x +");
        list.setVisible(0, false);
        QCOMPARE(list.ghostRow(), -1);
        list.setVisible(0, true);
        QCOMPARE(ghostAt3(list), 3.);
    }

    void aGhostStaysWithItsRow() {
        FunctionList list;
        list.add("x");
        list.add("2x");
        list.add("3x");
        list.setText(1, "2x +");
        list.remove(0);
        QCOMPARE(list.ghostRow(), 0);
        QCOMPARE(ghostAt3(list), 6.);
        list.remove(0);
        QCOMPARE(list.ghostRow(), -1);
        // One row is typed in at a time.
        list.setText(0, "3x +");
        QCOMPARE(ghostAt3(list), 9.);
        list.add("x");
        list.setText(1, "x +");
        QCOMPARE(list.ghostRow(), 1);
        QCOMPARE(ghostAt3(list), 3.);
        list.fromJson(list.toJson());
        QCOMPARE(list.ghostRow(), -1);
    }

    void undoAndRedoLeaveNoGhost() {
        FunctionList list;
        list.add("x");
        list.setText(0, "x +");
        list.undo();
        QCOMPARE(texts(list), QStringList{"x"});
        QCOMPARE(list.ghostRow(), -1);
        list.redo();
        QCOMPARE(texts(list), QStringList{"x +"});
        QCOMPARE(list.ghostRow(), -1);
        QCOMPARE(undoSteps(list), 2);
    }

    void outOfViewIsForReadableVisibleFunctions() {
        FunctionList list;
        list.add("x + 50");
        list.add("x");
        const QJsonArray saved = list.toJson();
        QSignalSpy changed(&list, &FunctionList::changed), data(&list, &QAbstractItemModel::dataChanged);
        list.setOutOfView(0, true);
        list.setOutOfView(0, true);
        list.setOutOfView(7, true);
        QCOMPARE(data.count(), 1);
        QCOMPARE(read(list, 0, "outOfView"), true);
        QCOMPARE(read(list, 1, "outOfView"), false);
        // Nothing to save, undo, or repaint.
        QCOMPARE(changed.count(), 0);
        QCOMPARE(list.toJson(), saved);

        // It stays through typing, until the text can't be read.
        list.setText(0, "x + 500");
        QCOMPARE(read(list, 0, "outOfView"), true);
        list.setText(0, "x + ");
        QCOMPARE(read(list, 0, "outOfView"), false);
        list.setText(0, "x + 5");
        QCOMPARE(read(list, 0, "outOfView"), false);

        list.setOutOfView(0, true);
        list.setVisible(0, false);
        QCOMPARE(read(list, 0, "outOfView"), false);
        list.setVisible(0, true);
        QCOMPARE(read(list, 0, "outOfView"), false);

        list.setOutOfView(0, true);
        list.remove(0);
        list.undo();
        QCOMPARE(read(list, 0, "outOfView"), false);
        QCOMPARE(read(list, 0, "text"), "x + 5");
    }

    void retranslateRefreshesErrors() {
        FunctionList list;
        QSignalSpy data(&list, &QAbstractItemModel::dataChanged);
        QSignalSpy changed(&list, &FunctionList::changed);
        list.retranslate();
        QCOMPARE(data.count(), 0);
        list.add("$");
        list.add("x");
        changed.clear();
        list.retranslate();
        QCOMPARE(data.count(), 1);
        QCOMPARE(data.last().at(0).toModelIndex().row(), 0);
        QCOMPARE(data.last().at(1).toModelIndex().row(), 1);
        QCOMPARE(data.last().at(2).value<QList<int>>(), QList<int>{FunctionList::ErrorRole});
        QCOMPARE(changed.count(), 0);
    }

    void jsonRoundTrip() {
        FunctionList list;
        list.add("sin(x) / x");
        list.add("π x²");
        list.add("not (finished");
        list.setVisible(1, false);
        list.remove(0);

        FunctionList copy;
        QAbstractItemModelTester tester(&copy, QAbstractItemModelTester::FailureReportingMode::QtTest);
        copy.add("old");
        QSignalSpy reset(&copy, &QAbstractItemModel::modelReset);
        QSignalSpy changed(&copy, &FunctionList::changed);
        QSignalSpy counted(&copy, &FunctionList::countChanged);
        copy.fromJson(list.toJson());
        QCOMPARE(reset.count(), 1);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(counted.count(), 1);
        QVERIFY(!copy.canUndo());
        QCOMPARE(copy.toJson(), list.toJson());
        QCOMPARE(texts(copy), (QStringList{"π x²", "not (finished"}));
        QCOMPARE(colors(copy), (QList<int>{1, 2}));
        QVERIFY(!copy.functions().at(0).visible);
    }

    void jsonJunkIsSkipped() {
        FunctionList list;
        list.fromJson({
            1, "x", QJsonValue::Null, QJsonArray{"x"}, QJsonObject{}, QJsonObject{{"text", 4}}, QJsonObject{{"text", "  "}},
            QJsonObject{{"text", "a"}, {"color", 1e300}, {"visible", "no"}},
            QJsonObject{{"text", "b"}, {"color", -5}},
            QJsonObject{{"text", "c"}, {"color", 0}, {"visible", false}},
            QJsonObject{{"text", "d"}, {"color", "red"}},
            QJsonObject{{"text", "e"}, {"color", 8}},
        });
        QCOMPARE(texts(list), (QStringList{"a", "b", "c", "d", "e"}));
        QCOMPARE(colors(list), (QList<int>{1, 2, 0, 3, 4}));
        QVERIFY(list.functions().at(0).visible);
        QVERIFY(!list.functions().at(2).visible);
    }

    void jsonIsLimited() {
        QJsonArray many;
        for (int i = 0; i < 5000; ++i)
            many.append(QJsonObject{{"text", "x"}});
        FunctionList list;
        list.fromJson(many);
        QCOMPARE(list.count(), FunctionList::kMaxLoaded);
    }
};

QTEST_MAIN(FunctionListTests)
#include "functionlist_tests.moc"
