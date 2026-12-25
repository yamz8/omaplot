#pragma once

#include <QObject>
#include <QSizeF>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

#include "functionlist.h"
#include "plot.h"
#include "session.h"

class FilePicker;
class Theme;

// Everything the window shows and does, apart from where it puts it: the
// functions, which one is selected, the visible range, the export, and keeping
// it all between launches. Nothing here needs saving by hand.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(FunctionList *functions READ functions CONSTANT)
    Q_PROPERTY(int selected READ selected WRITE select NOTIFY selectedChanged)
    // By a function's colorIndex, modulo the length.
    Q_PROPERTY(QVariantList curveColors READ curveColors NOTIFY styleChanged)
    // The sentence to show over the graph, or empty.
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)
    Q_PROPERTY(bool messageIsError READ messageIsError NOTIFY messageChanged)
    Q_PROPERTY(QStringList functionNames READ functionNames CONSTANT)
    Q_PROPERTY(QStringList constantNames READ constantNames CONSTANT)

public:
    // The theme and the picker are the caller's, and outlive this.
    Backend(Theme *theme, FilePicker *picker, const QString &sessionPath = Session::defaultPath(),
            QObject *parent = nullptr);
    ~Backend() override;

    FunctionList *functions() { return &m_functions; }
    int selected() const { return m_selected; }
    void select(int row);
    QVariantList curveColors() const;
    QString message() const;
    bool messageIsError() const;
    QStringList functionNames() const { return Expression::functionNames(); }
    QStringList constantNames() const { return Expression::constantNames(); }

    // Functions given on the command line, without those already in the list.
    // Selects the last one.
    void addExpressions(const QStringList &expressions);

    Q_INVOKABLE int addFunction();
    Q_INVOKABLE void removeFunction(int row);
    Q_INVOKABLE void toggleFunction(int row);
    // Selects the next or previous function, around the ends.
    Q_INVOKABLE void step(int by);
    // Clears away the rows left blank, except the one being typed in.
    Q_INVOKABLE void removeBlankRows(int except = -1);

    // What the graph shows right now, without a trace.
    PlotScene scene() const;
    // A function's place in scene().curves, or -1 if it isn't drawn.
    int curveOf(int function) const;
    int selectedCurve() const { return curveOf(m_selected); }
    // Where the view is, or is on its way to: a change takes effect here at once,
    // and only the picture may take a moment to arrive.
    const PlotView &view() const { return m_view; }
    QSizeF graphSize() const { return m_size; }

    // The graph tells how much room it has and how fine its pixels are.
    void setGraphSize(const QSizeF &size);
    void setPixelRatio(qreal ratio) { m_pixelRatio = ratio; }
    // Until this is called the first view follows the size, because a tiling
    // window gets its real size only after it has opened.
    Q_INVOKABLE void settleView();
    // Tells the list which functions the graph shows nothing of. That follows each
    // curve across the graph as drawing it does, too much for every frame, so it
    // waits until the view has been still for a moment, longer than an eased key
    // takes to arrive. Tests call it themselves instead of waiting.
    static constexpr int kRestDelay = 200;
    void comeToRest();
    // How many curves have been looked for so far, for tests to see what it costs.
    int lookups() const { return m_lookups; }
    // For the hand on the graph, by mouse, wheel or touchpad. The picture stays
    // glued to it, so these show at once.
    Q_INVOKABLE void drag(qreal dx, qreal dy);
    Q_INVOKABLE void zoomAt(qreal factor, qreal x, qreal y, bool horizontal = true, bool vertical = true);
    // For the keys, whose jumps are eased.
    Q_INVOKABLE void pan(qreal dx, qreal dy);
    Q_INVOKABLE void zoom(qreal factor);
    // Shows the drawn functions' heights over the x range in view. Does nothing
    // when there are none. This and resetView() are jumps, which functions()->undo()
    // takes back in their turn; moving about by hand or key is not undone.
    Q_INVOKABLE void fitFunctions();
    Q_INVOKABLE void resetView();

    // A key that zooms, jumps or hides a function acts at once, and may then turn
    // out to have been the first character of a function. The window marks the
    // state before such keys, and rewind() makes it as if they were never pressed,
    // also for undo and redo. Only meant for when changes() is still what it was
    // after the last of them: what was done by other means is not to be taken back.
    Q_INVOKABLE void mark();
    Q_INVOKABLE void rewind();
    // Counts what is done to the functions, the selection and the view.
    Q_INVOKABLE int changes() const { return m_changes; }

    Q_INVOKABLE void exportImage();
    Q_INVOKABLE void dismissMessage();

    // Writes the session now if anything changed since the last time.
    void flush();

public slots:
    // Call after the language has changed.
    void retranslate();

signals:
    void selectedChanged();
    void styleChanged();
    // Eased when the picture should glide to the new view rather than jump. Never
    // when the user has turned animations off.
    void viewChanged(bool eased);
    void messageChanged();
    // Anything that makes scene() look different.
    void graphChanged();

private:
    // Kept as what happened rather than as a sentence, so it follows a switch
    // of language.
    struct Notice {
        enum Kind { None, Exported, UnknownFormat, InvalidSize, CannotRender, CannotWrite, PickerFailed };
        Kind kind = None;
        QString file;
        QString detail;
    };

    bool isInView(const Expression &expression);
    void load();
    void markChanged();
    void updateStyle();
    // A view, the size it was chosen at, and whether it is the user's own.
    struct Place {
        PlotView view;
        QSizeF size;
        bool moved = false;
    };
    Place place() const { return {m_baseView, m_baseSize, m_viewMoved}; }
    enum class Motion { Immediate, Eased };
    void goTo(const Place &place);
    void setView(const PlotView &view, Motion motion);
    void jumpTo(const PlotView &view, bool moved);
    void moveBy(const QPointF &pixels, Motion motion);
    void zoomAbout(const QPointF &anchor, qreal factor, bool horizontal, bool vertical, Motion motion);
    void writeImage(const QUrl &url);
    void show(const Notice &notice);

    Theme *m_theme;
    FilePicker *m_picker;
    Session m_session;
    FunctionList m_functions;
    int m_selected = -1;
    PlotStyle m_style;

    PlotView m_view;
    QSizeF m_size;
    qreal m_pixelRatio = 1;
    // The view the user last chose and the size it was chosen at. Every resize
    // starts from it, so resizing back and forth adds up no error.
    PlotView m_baseView;
    QSizeF m_baseSize;
    // Whether the view is the user's own, to save and to keep through a resize.
    bool m_viewMoved = false;
    bool m_viewSettled = false;
    Place m_mark;
    int m_changes = 0;
    QTimer m_rest;
    int m_lookups = 0;

    // The graph as it was when Export was asked for. The dialog may tile beside
    // the window and resize it, which must not change what is saved.
    struct Picture {
        QSize size;
        PlotScene scene;
        qreal pixelRatio = 1;
    };
    Picture m_picture;
    QString m_exportFolder;
    Notice m_notice;
    QTimer m_noticeTimeout;
    bool m_saveFailed = false;
    bool m_saveFailureDismissed = false;
    QString m_saveFailure;

    bool m_dirty = false;
    QTimer m_saveDelay;
};
