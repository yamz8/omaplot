#include "backend.h"

#include <QFileInfo>
#include <QFontInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

#include "filepicker.h"
#include "fit.h"
#include "theme.h"

namespace {

// Whether two views differ by less than anyone can see. Moving away and back
// leaves a rounding error behind, and undoing one would seem to do nothing.
bool looksLike(const PlotView &a, const PlotView &b) {
    const double x = (a.xMax - a.xMin) * 1e-6, y = (a.yMax - a.yMin) * 1e-6;
    return std::abs(a.xMin - b.xMin) < x && std::abs(a.xMax - b.xMax) < x && std::abs(a.yMin - b.yMin) < y
           && std::abs(a.yMax - b.yMax) < y;
}

// A system's or library's own words come after ours, never alone.
QString withDetail(const QString &sentence, const QString &detail) {
    return detail.isEmpty() ? sentence : sentence + ": " + detail;
}

// While typing, a text is often out of view on its way to one that isn't, as 50
// is before 50x. The same pause as an error gets.
constexpr int kTypingRest = 600;

// Whether any of the line from a to b is inside the box.
bool crosses(const QPointF &a, const QPointF &b, const QRectF &box) {
    double from = 0, to = 1;
    const auto clip = [&](double start, double along, double low, double high) {
        if (along == 0)
            return start >= low && start <= high;
        const double one = (low - start) / along, other = (high - start) / along;
        from = std::max(from, std::min(one, other));
        to = std::min(to, std::max(one, other));
        return from <= to;
    };
    return clip(a.x(), b.x() - a.x(), box.left(), box.right()) && clip(a.y(), b.y() - a.y(), box.top(), box.bottom());
}

} // namespace

Backend::Backend(Theme *theme, FilePicker *picker, const QString &sessionPath, QObject *parent)
    : QObject(parent), m_theme(theme), m_picker(picker), m_session(sessionPath) {
    updateStyle();
    connect(m_theme, &Theme::changed, this, &Backend::updateStyle);

    // Before anything listens for changes: what was just read needs no saving.
    load();

    connect(&m_functions, &FunctionList::changed, this, [this] {
        // A curve just typed into view must not be denied for even a moment. That
        // one is not in view is only said after a pause.
        for (int row = 0; row < m_functions.count(); ++row)
            if (m_functions.functions().at(row).outOfView && isInView(m_functions.functions().at(row).expression))
                m_functions.setOutOfView(row, false);
        m_rest.start(kTypingRest);
        markChanged();
        emit graphChanged();
    });
    connect(&m_functions, &FunctionList::historyMoved, this, &Backend::select);

    connect(m_picker, &FilePicker::exportSelected, this, &Backend::writeImage);
    connect(m_picker, &FilePicker::failed, this,
            [this](const QString &message) { show({Notice::PickerFailed, {}, message}); });

    m_noticeTimeout.setSingleShot(true);
    m_noticeTimeout.setInterval(5000);
    connect(&m_noticeTimeout, &QTimer::timeout, this, [this] { show({}); });

    m_rest.setSingleShot(true);
    connect(&m_rest, &QTimer::timeout, this, &Backend::comeToRest);

    m_saveDelay.setSingleShot(true);
    m_saveDelay.setInterval(400);
    connect(&m_saveDelay, &QTimer::timeout, this, &Backend::flush);
    // A file that load() set aside leaves nothing in its place. What could be
    // read goes there without waiting for a change, since a window that is ended
    // by force before the first one saves nothing as it goes.
    if (m_dirty)
        m_saveDelay.start();
}

Backend::~Backend() {
    // Nobody is left to tell about it.
    disconnect();
    flush();
}

// ---- Functions

void Backend::select(int row) {
    row = m_functions.count() ? qBound(0, row, m_functions.count() - 1) : -1;
    if (row == m_selected)
        return;
    m_selected = row;
    ++m_changes;
    emit selectedChanged();
    emit graphChanged();
}

int Backend::addFunction() {
    const int row = m_functions.add();
    select(row);
    return row;
}

void Backend::addExpressions(const QStringList &expressions) {
    for (const QString &expression : expressions) {
        // A field holds one line.
        const QString text = expression.simplified();
        if (text.isEmpty())
            continue;
        const auto &functions = m_functions.functions();
        const auto same = std::find_if(functions.cbegin(), functions.cend(),
                                       [&](const FunctionList::Function &function) { return function.text() == text; });
        select(same != functions.cend() ? int(same - functions.cbegin()) : m_functions.add(text));
    }
}

void Backend::removeFunction(int row) {
    if (row < 0 || row >= m_functions.count())
        return;
    m_functions.remove(row);
    // The selection stays with its function, or goes to the one that took
    // the removed one's place.
    select(row < m_selected ? m_selected - 1 : m_selected);
}

void Backend::toggleFunction(int row) {
    if (row >= 0 && row < m_functions.count())
        m_functions.setVisible(row, !m_functions.functions().at(row).visible);
}

void Backend::step(int by) {
    if (const int count = m_functions.count())
        select(((m_selected + by) % count + count) % count);
}

void Backend::removeBlankRows(int except) {
    for (int row = m_functions.count() - 1; row >= 0; --row)
        if (row != except && m_functions.functions().at(row).text().trimmed().isEmpty())
            removeFunction(row);
}

// ---- What the graph shows

QVariantList Backend::curveColors() const {
    QVariantList colors;
    for (const QColor &color : m_style.curveColors)
        colors << color;
    return colors;
}

void Backend::updateStyle() {
    QHash<QString, QColor> colors;
    const QVariantMap palette = m_theme->colors();
    for (auto it = palette.begin(); it != palette.end(); ++it)
        colors.insert(it.key(), it.value().value<QColor>());
    m_style = PlotStyle::fromPalette(colors, m_theme->light());
    m_style.font = QGuiApplication::font();
    m_style.font.setPixelSize(QFontInfo(m_style.font).pixelSize());
    m_style.radius = m_theme->radius();
    m_functions.setColorCount(int(m_style.curveColors.size()));
    emit styleChanged();
    emit graphChanged();
}

PlotScene Backend::scene() const {
    PlotScene scene;
    scene.view = m_view;
    scene.style = m_style;
    scene.locale = QLocale();
    const auto &functions = m_functions.functions();
    for (int row = 0; row < functions.size(); ++row) {
        const auto &function = functions.at(row);
        if (!function.visible || !function.expression.isValid())
            continue;
        scene.curves.append({[expression = function.expression](double x) { return expression.evaluate(x); },
                             m_style.curveColors.at(function.colorIndex % m_style.curveColors.size()),
                             row == m_selected});
    }
    // Last, so that selectedCurve() still counts only the functions themselves.
    if (const int row = m_functions.ghostRow(); row >= 0)
        scene.curves.append({[expression = m_functions.ghost()](double x) { return expression.evaluate(x); },
                             m_style.curveColors.at(functions.at(row).colorIndex % m_style.curveColors.size()),
                             row == m_selected, true});
    return scene;
}

int Backend::curveOf(int function) const {
    int curve = 0;
    const auto &functions = m_functions.functions();
    for (int row = 0; row < functions.size(); ++row) {
        const bool drawn = functions.at(row).visible && functions.at(row).expression.isValid();
        if (row == function)
            return drawn ? curve : -1;
        curve += drawn;
    }
    return -1;
}

void Backend::setGraphSize(const QSizeF &size) {
    if (size.isEmpty() || size == m_size)
        return;
    m_size = size;
    if (m_viewMoved || (m_viewSettled && !m_baseSize.isEmpty())) {
        if (m_baseSize.isEmpty())
            m_baseSize = size;
        m_view = m_baseView.resized(m_baseSize, size);
    } else {
        m_view = m_baseView = PlotView::initial(size);
        m_baseSize = size;
    }
    m_rest.start(kRestDelay);
    emit viewChanged(false);
    emit graphChanged();
}

void Backend::settleView() {
    m_viewSettled = true;
    // Before the window shows its content, so that no row grows as it appears.
    comeToRest();
}

void Backend::comeToRest() {
    m_rest.stop();
    // The size a window has until then is not its own.
    if (!m_viewSettled || m_size.isEmpty())
        return;
    for (int row = 0; row < m_functions.count(); ++row) {
        const auto &function = m_functions.functions().at(row);
        m_functions.setOutOfView(row, function.visible && function.expression.isValid() && !isInView(function.expression));
    }
}

// Asks for the very lines the graph draws, so the two can't disagree about a
// sliver at the edge or what is left of a curve between its poles.
bool Backend::isInView(const Expression &expression) {
    ++m_lookups;
    // Half the width of a curve reaches in from just outside.
    const QRectF box = QRectF({}, m_size).adjusted(-1, -1, 1, 1);
    for (const QPolygonF &line : sampleCurve([&](double x) { return expression.evaluate(x); }, m_view, m_size))
        for (int i = 1; i < line.size(); ++i)
            if (crosses(line.at(i - 1), line.at(i), box))
                return true;
    return false;
}

void Backend::setView(const PlotView &view, Motion motion) {
    if (view == m_view)
        return;
    m_view = m_baseView = view;
    m_baseSize = m_size;
    m_rest.start(kRestDelay);
    markChanged();
    emit viewChanged(motion == Motion::Eased && m_theme->animations());
    emit graphChanged();
}

// Shows a view far from this one, as one step to undo.
void Backend::jumpTo(const PlotView &view, bool moved) {
    const PlotView shown = m_view;
    const Place before = place();
    m_viewMoved = moved;
    setView(view, Motion::Eased);
    if (looksLike(shown, view))
        return;
    m_functions.recordJump([this, before, after = place()](bool forward) { goTo(forward ? after : before); });
}

void Backend::goTo(const Place &place) {
    m_viewMoved = place.moved;
    // The window may have another size by now, and keeps the scale if so.
    setView(place.size == m_size ? place.view : place.view.resized(place.size, m_size), Motion::Eased);
    // Also when the user had already moved back there, since whether the view
    // is saved may differ.
    markChanged();
}

void Backend::mark() {
    m_mark = place();
    m_functions.mark();
}

void Backend::rewind() {
    goTo(m_mark);
    // As it was, down to the size that later resizes start from.
    m_baseView = m_mark.view;
    m_baseSize = m_mark.size;
    m_functions.rewind();
}

void Backend::moveBy(const QPointF &pixels, Motion motion) {
    if (m_size.isEmpty())
        return;
    m_viewMoved = true;
    setView(m_view.panned(pixels, m_size), motion);
}

void Backend::zoomAbout(const QPointF &anchor, qreal factor, bool horizontal, bool vertical, Motion motion) {
    if (m_size.isEmpty())
        return;
    m_viewMoved = true;
    setView(m_view.zoomed(factor, anchor, m_size, horizontal, vertical), motion);
}

void Backend::drag(qreal dx, qreal dy) { moveBy({dx, dy}, Motion::Immediate); }

void Backend::zoomAt(qreal factor, qreal x, qreal y, bool horizontal, bool vertical) {
    zoomAbout({x, y}, factor, horizontal, vertical, Motion::Immediate);
}

void Backend::pan(qreal dx, qreal dy) { moveBy({dx, dy}, Motion::Eased); }

void Backend::zoom(qreal factor) {
    zoomAbout({m_size.width() / 2, m_size.height() / 2}, factor, true, true, Motion::Eased);
}

void Backend::fitFunctions() {
    QList<PlotCurve> curves = scene().curves;
    curves.removeIf([](const PlotCurve &curve) { return curve.ghost; });
    if (m_size.isEmpty() || curves.isEmpty())
        return;
    const PlotView fitted = fitView(m_view, curves, m_size);
    // A function without a value anywhere in view, such as sqrt(-1), leaves
    // the view as it was, and that doesn't count as the user moving it.
    if (fitted == m_view)
        return;
    jumpTo(fitted, true);
}

void Backend::resetView() {
    if (m_size.isEmpty())
        return;
    jumpTo(PlotView::initial(m_size), false);
}

// ---- Export

void Backend::exportImage() {
    m_picture = {m_size.toSize(), scene(), m_pixelRatio};
    m_picture.scene.curves.removeIf([](const PlotCurve &curve) { return curve.ghost; });
    // Without a folder the picker falls back to Pictures.
    m_picker->exportImage(QUrl::fromLocalFile(m_exportFolder.isEmpty() ? QString("graph.png")
                                                                       : m_exportFolder + "/graph.png"));
}

void Backend::writeImage(const QUrl &url) {
    const QString path = url.toLocalFile();
    const PlotExportResult result = exportPlot(path, m_picture.size, m_picture.scene, m_picture.pixelRatio);
    const QString file = QFileInfo(path).fileName();
    switch (result.error) {
    case PlotExportResult::NoError:
        m_exportFolder = QFileInfo(path).absolutePath();
        markChanged();
        show({Notice::Exported, file, {}});
        break;
    case PlotExportResult::UnknownFormat:
        show({Notice::UnknownFormat, file, {}});
        break;
    case PlotExportResult::InvalidSize:
        show({Notice::InvalidSize, file, result.detail});
        break;
    case PlotExportResult::CannotRender:
        show({Notice::CannotRender, file, result.detail});
        break;
    case PlotExportResult::CannotWrite:
        show({Notice::CannotWrite, file, result.detail});
        break;
    }
}

// ---- Messages

void Backend::show(const Notice &notice) {
    m_notice = notice;
    // Good news goes away by itself; what went wrong waits to be read.
    if (notice.kind == Notice::Exported)
        m_noticeTimeout.start();
    else
        m_noticeTimeout.stop();
    emit messageChanged();
}

QString Backend::message() const {
    switch (m_notice.kind) {
    case Notice::None:
        break;
    case Notice::Exported:
        return tr("Exported %1").arg(m_notice.file);
    case Notice::UnknownFormat:
        return tr("Could not export %1: the name has to end in .png or .svg").arg(m_notice.file);
    case Notice::InvalidSize:
        return withDetail(tr("Could not export %1: the graph is too large").arg(m_notice.file), m_notice.detail);
    case Notice::CannotRender:
        return withDetail(tr("Could not draw %1").arg(m_notice.file), m_notice.detail);
    case Notice::CannotWrite:
        return withDetail(tr("Could not save %1").arg(m_notice.file), m_notice.detail);
    case Notice::PickerFailed:
        return withDetail(tr("Could not ask where to save the image"), m_notice.detail);
    }
    if (m_saveFailed && !m_saveFailureDismissed)
        return withDetail(tr("Could not remember your functions for next time"), m_saveFailure);
    return {};
}

bool Backend::messageIsError() const { return m_notice.kind != Notice::Exported && !message().isEmpty(); }

void Backend::dismissMessage() {
    if (m_notice.kind != Notice::None)
        show({});
    else if (m_saveFailed && !m_saveFailureDismissed) {
        m_saveFailureDismissed = true;
        emit messageChanged();
    }
}

void Backend::retranslate() {
    m_functions.retranslate();
    emit messageChanged();
    // The numbers on the axes follow the language too.
    emit graphChanged();
}

// ---- Between launches

void Backend::load() {
    const QJsonObject state = m_session.load();
    const bool whole = m_functions.fromJson(state["functions"].toArray());
    if (!state.isEmpty() && !(whole && state["functions"].isArray())) {
        // The next save would leave out what couldn't be read, so the file is kept
        // for the user to recover it from, and what could be is saved in its place.
        m_session.reject();
        m_dirty = true;
    }
    m_selected = m_functions.count() ? 0 : -1;
    m_exportFolder = state["exportFolder"].toString();

    // Absent when the user never moved it, and then the graph starts out like new.
    const QJsonObject saved = state["view"].toObject();
    const double none = qQNaN();
    const PlotView view{saved["xMin"].toDouble(none), saved["xMax"].toDouble(none), saved["yMin"].toDouble(none),
                        saved["yMax"].toDouble(none)};
    // Not isValid(), or a view saved after a resize at the limit would be lost.
    if (view.isWithinResize()) {
        m_view = m_baseView = view;
        // The window may open at another size, and keeps the scale if so.
        m_baseSize = QSizeF(saved["width"].toDouble(), saved["height"].toDouble());
        m_viewMoved = true;
    }
}

void Backend::markChanged() {
    m_dirty = true;
    ++m_changes;
    // Not restarted, so a long drag is saved along the way.
    if (!m_saveDelay.isActive())
        m_saveDelay.start();
}

void Backend::flush() {
    m_saveDelay.stop();
    if (!m_dirty)
        return;

    QJsonObject state{{"functions", m_functions.toJson()}};
    if (!m_exportFolder.isEmpty())
        state["exportFolder"] = m_exportFolder;
    if (m_viewMoved) {
        state["view"] = QJsonObject{{"xMin", m_baseView.xMin},       {"xMax", m_baseView.xMax},
                                    {"yMin", m_baseView.yMin},       {"yMax", m_baseView.yMax},
                                    {"width", m_baseSize.width()}, {"height", m_baseSize.height()}};
    }

    QString failure;
    const bool saved = m_session.save(state, &failure);
    m_dirty = !saved;
    if (saved ? !m_saveFailed : m_saveFailed && failure == m_saveFailure)
        return;
    m_saveFailed = !saved;
    m_saveFailure = failure;
    // Each new reason is told once; the same one again and again isn't.
    m_saveFailureDismissed = false;
    emit messageChanged();
}
