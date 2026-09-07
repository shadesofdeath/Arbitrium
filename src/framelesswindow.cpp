#include "framelesswindow.h"

#include "settings.h"
#include "theme.h"
#include "widgets/borderglow.h"

#include <QApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QWindow>

#ifdef Q_OS_WIN
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace {

constexpr int GrabInside = 6;    // resize band inside the card edge
constexpr int GrabOutside = 4;   // …and just outside it, over the shadow

/// Three box-blur passes approximate a Gaussian closely enough for a drop shadow and
/// cost a fraction of a real convolution.
void boxBlurAlpha(QImage &image, int radius)
{
    if (radius < 1)
        return;

    const int w = image.width();
    const int h = image.height();
    const int diameter = radius * 2 + 1;

    QVector<int> line(qMax(w, h));

    for (int pass = 0; pass < 3; ++pass) {
        // horizontal
        for (int y = 0; y < h; ++y) {
            auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < w; ++x)
                line[x] = qAlpha(row[x]);

            int sum = 0;
            for (int x = -radius; x <= radius; ++x)
                sum += line[qBound(0, x, w - 1)];

            for (int x = 0; x < w; ++x) {
                row[x] = qRgba(0, 0, 0, sum / diameter);
                sum += line[qBound(0, x + radius + 1, w - 1)];
                sum -= line[qBound(0, x - radius, w - 1)];
            }
        }

        // vertical
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y)
                line[y] = qAlpha(reinterpret_cast<QRgb *>(image.scanLine(y))[x]);

            int sum = 0;
            for (int y = -radius; y <= radius; ++y)
                sum += line[qBound(0, y, h - 1)];

            for (int y = 0; y < h; ++y) {
                reinterpret_cast<QRgb *>(image.scanLine(y))[x] = qRgba(0, 0, 0, sum / diameter);
                sum += line[qBound(0, y + radius + 1, h - 1)];
                sum -= line[qBound(0, y - radius, h - 1)];
            }
        }
    }
}

} // namespace

FramelessWindow::FramelessWindow(QWidget *parent)
    : QWidget(parent)
{
    setWindowFlag(Qt::FramelessWindowHint, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setMouseTracking(true);

    m_card = new QWidget(this);
    m_card->setMouseTracking(true);
    m_card->setAttribute(Qt::WA_TranslucentBackground, true);

    // Created after the card, so it stays above it in the stacking order.
    m_glow = new BorderGlow(this);
    m_glow->setVisible(Settings::instance().borderGlow());
    connect(&Settings::instance(), &Settings::borderGlowChanged,
            m_glow, &QWidget::setVisible);

    // See applyEdgeCursor(): only a filter that sees every mouse move in the app, not just
    // the ones landing on this widget, can reset the cursor once it leaves the edge band
    // onto a child. Qt removes a destroyed object from the filter list on its own, so this
    // needs no matching teardown.
    qApp->installEventFilter(this);
}

QMargins FramelessWindow::shadowMargins() const
{
    using namespace Theme::Metric;
    if (!m_shadowEnabled || m_snapped || isMaximized() || isFullScreen())
        return {};
    return {ShadowMarginX, ShadowMarginTop, ShadowMarginX, ShadowMarginBottom};
}

QRect FramelessWindow::cardRect() const
{
    return rect().marginsRemoved(shadowMargins());
}

void FramelessWindow::setCardMinimumSize(const QSize &size)
{
    m_cardMinimum = size;

    // Give up the shadow rather than the design's minimum size on a short desktop — the
    // desktop this window is on, which on a laptop docked to a monitor is not always the
    // primary one. screen() falls back to the primary before the window is placed.
    if (const QScreen *s = screen()) {
        const QSize available = s->availableGeometry().size();
        const QMargins full{Theme::Metric::ShadowMarginX, Theme::Metric::ShadowMarginTop,
                            Theme::Metric::ShadowMarginX, Theme::Metric::ShadowMarginBottom};
        const QSize withShadow(size.width() + full.left() + full.right(),
                               size.height() + full.top() + full.bottom());
        m_shadowEnabled = withShadow.width() <= available.width()
                          && withShadow.height() <= available.height();
    }

    const QMargins m = shadowMargins();
    setMinimumSize(size.width() + m.left() + m.right(),
                   size.height() + m.top() + m.bottom());
}

void FramelessWindow::toggleMaximize()
{
    if (isMaximized())
        showNormal();
    else
        showMaximized();
}

void FramelessWindow::applyMargins()
{
    const QMargins m = shadowMargins();
    setMinimumSize(m_cardMinimum.width() + m.left() + m.right(),
                   m_cardMinimum.height() + m.top() + m.bottom());
    m_shadow = QPixmap();
    m_card->setGeometry(cardRect());
    layoutGlow();
    update();
}

void FramelessWindow::updateSnapState()
{
    // Snapped means the frame sits on the screen's working-area edges — two of them at
    // least: a half snap shares three, a quarter snap two. A window merely dragged into
    // a corner matches too, and loses its shadow there the same way, which is fine: on
    // the two sides against the edge there was nowhere for it to fall anyway.
    bool snapped = false;
    const QScreen *s = screen();
    if (s && !isMaximized() && !isFullScreen() && !isMinimized()) {
        const QRect frame = frameGeometry();
        const QRect avail = s->availableGeometry();
        const int shared = int(frame.left() == avail.left()) + int(frame.right() == avail.right())
                           + int(frame.top() == avail.top()) + int(frame.bottom() == avail.bottom());
        snapped = shared >= 2;
    }
    if (snapped == m_snapped)
        return;
    m_snapped = snapped;
    applyMargins();
}

void FramelessWindow::changeEvent(QEvent *e)
{
    QWidget::changeEvent(e);

    if (e->type() == QEvent::ActivationChange) {
        m_glow->setActive(isActiveWindow());
        return;
    }

    if (e->type() != QEvent::WindowStateChange)
        return;

    applyMargins();
    m_glow->setSuspended(isMinimized());
    Q_EMIT maximizedChanged(isMaximized());
}

void FramelessWindow::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    updateSnapState();
    m_card->setGeometry(cardRect());
    layoutGlow();
    m_shadow = QPixmap();
}

void FramelessWindow::moveEvent(QMoveEvent *e)
{
    QWidget::moveEvent(e);
    updateSnapState();
}

void FramelessWindow::layoutGlow()
{
    // The same line paintEvent() strokes the border along, so the light sits exactly on
    // it rather than a pixel to either side.
    m_glow->setGeometry(rect());
    m_glow->setTrack(QRectF(cardRect()).adjusted(0.5, 0.5, -0.5, -0.5),
                     isMaximized() ? 0.0 : qreal(Theme::windowRadius()));
    m_glow->raise();
}

void FramelessWindow::rebuildShadow()
{
    using namespace Theme;

    const QRect card = cardRect();
    if (card.isEmpty() || shadowMargins().isNull()) {
        m_shadow = QPixmap();
        return;
    }

    // Rendered at 1× and scaled up on draw: a shadow has no detail to lose, and this
    // keeps the blur cheap on high-dpi screens.
    QImage image(size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, Metric::ShadowAlpha));
        p.drawRoundedRect(card.translated(0, Metric::ShadowOffsetY),
                          windowRadius(), windowRadius());
    }
    boxBlurAlpha(image, Metric::ShadowBlur / 2);

    m_shadow = QPixmap::fromImage(image);
}

void FramelessWindow::paintEvent(QPaintEvent *)
{
    using namespace Theme;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (!shadowMargins().isNull()) {
        if (m_shadow.isNull())
            rebuildShadow();
        if (!m_shadow.isNull())
            p.drawPixmap(0, 0, m_shadow);
    }

    const QRectF card = cardRect();
    const qreal radius = isMaximized() ? 0.0 : windowRadius();

    p.setPen(QPen(Color::BorderWindow(), 1.0));
    p.setBrush(Color::Window());
    p.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

Qt::Edges FramelessWindow::edgeAt(const QPoint &pos, bool insideToo) const
{
    if (isMaximized() || isFullScreen())
        return {};

    const QRect card = cardRect();
    const QRect outer = card.adjusted(-GrabOutside, -GrabOutside, GrabOutside, GrabOutside);
    if (!outer.contains(pos))
        return {};
    if (!insideToo && card.contains(pos))
        return {};

    Qt::Edges edges;
    if (pos.x() <= card.left() + GrabInside)   edges |= Qt::LeftEdge;
    if (pos.x() >= card.right() - GrabInside)  edges |= Qt::RightEdge;
    if (pos.y() <= card.top() + GrabInside)    edges |= Qt::TopEdge;
    if (pos.y() >= card.bottom() - GrabInside) edges |= Qt::BottomEdge;
    return edges;
}

void FramelessWindow::applyEdgeCursor(const QPoint &pos, bool insideToo)
{
    const Qt::Edges edges = edgeAt(pos, insideToo);

    Qt::CursorShape shape = Qt::ArrowCursor;
    if ((edges & Qt::LeftEdge && edges & Qt::TopEdge) || (edges & Qt::RightEdge && edges & Qt::BottomEdge))
        shape = Qt::SizeFDiagCursor;
    else if ((edges & Qt::RightEdge && edges & Qt::TopEdge) || (edges & Qt::LeftEdge && edges & Qt::BottomEdge))
        shape = Qt::SizeBDiagCursor;
    else if (edges & (Qt::LeftEdge | Qt::RightEdge))
        shape = Qt::SizeHorCursor;
    else if (edges & (Qt::TopEdge | Qt::BottomEdge))
        shape = Qt::SizeVerCursor;

    if (cursor().shape() != shape)
        setCursor(shape);
}

void FramelessWindow::mouseMoveEvent(QMouseEvent *e)
{
    // The event filter below already covers this exact case (a move landing directly on
    // this widget is one it sees too); kept as a second path costs nothing and does not
    // depend on the filter having run first.
    applyEdgeCursor(e->pos());
    QWidget::mouseMoveEvent(e);
}

bool FramelessWindow::eventFilter(QObject *watched, QEvent *e)
{
    if (e->type() == QEvent::MouseMove) {
        auto *w = qobject_cast<QWidget *>(watched);
        // Scoped to this window's own tree: with the setup wizard and MainWindow both
        // being a FramelessWindow, each one's filter must ignore the other's mouse moves
        // rather than fight over a cursor shape neither of them currently owns.
        if (w && w->window() == this) {
            auto *me = static_cast<QMouseEvent *>(e);
            // The band inside the card edge only counts over a widget that lets a press
            // fall through to this window: the window itself, the card, a plain container
            // or a label. Over anything that takes the press for itself — the content
            // scrollbar, which sits flush against the right edge, a button, a switch —
            // a resize cursor was a lie: the press it promised went to the scrollbar,
            // and the pointer flickered between "resize" and "arrow" across the
            // scrollbar's outer six pixels. The band over the shadow margin is always
            // this window's own, so it is never withheld.
            const bool passive = w == this || w == m_card
                                 || w->metaObject() == &QWidget::staticMetaObject
                                 || qobject_cast<QLabel *>(w) != nullptr;
            applyEdgeCursor(mapFromGlobal(w->mapToGlobal(me->pos())), passive);
        }
    }
    return QWidget::eventFilter(watched, e);
}

void FramelessWindow::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        if (const Qt::Edges edges = edgeAt(e->pos())) {
            if (QWindow *handle = windowHandle()) {
                handle->startSystemResize(edges);
                e->accept();
                return;
            }
        }
    }
    QWidget::mousePressEvent(e);
}

bool FramelessWindow::event(QEvent *e)
{
    // Clicks that land on the transparent shadow margin must not reach the app.
    if (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) {
        auto *me = static_cast<QMouseEvent *>(e);
        if (!cardRect().contains(me->pos()) && !edgeAt(me->pos())) {
            e->ignore();
            return true;
        }
    }
    return QWidget::event(e);
}

bool FramelessWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (eventType != "windows_generic_MSG")
        return QWidget::nativeEvent(eventType, message, result);
    auto *msg = static_cast<MSG *>(message);

    // The hover relay, in one place: on once the hit-test has claimed the button, off
    // the moment any message says the pointer is somewhere else.
    const auto hover = [this](bool on) {
        if (m_maximizeHovered == on)
            return;
        m_maximizeHovered = on;
        setMaximizeButtonHovered(on);
    };

    switch (msg->message) {
    case WM_NCHITTEST: {
        // Only the maximise button is claimed; everything else stays HTCLIENT and Qt's.
        // The cursor's own position rather than the message's: the message carries
        // physical screen pixels, and this window's mapping is in logical ones.
        const QRect button = maximizeButtonRect();
        if (button.isEmpty())
            return false;
        if (!button.translated(m_card->pos()).contains(mapFromGlobal(QCursor::pos())))
            return false;
        // Snap Layouts also wants the window to have a maximise box. Qt gives a
        // frameless window one, but this is cheap to make certain of, once.
        if (!m_maximizeStyleSet) {
            m_maximizeStyleSet = true;
            const LONG_PTR style = GetWindowLongPtrW(msg->hwnd, GWL_STYLE);
            if (!(style & WS_MAXIMIZEBOX))
                SetWindowLongPtrW(msg->hwnd, GWL_STYLE, style | WS_MAXIMIZEBOX);
        }
        *result = HTMAXBUTTON;
        return true;
    }
    case WM_NCMOUSEMOVE:
        if (msg->wParam == HTMAXBUTTON) {
            hover(true);
            // Ask for WM_NCMOUSELEAVE, or the hover stays lit when the pointer leaves
            // the window through the button's top edge without crossing client area.
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE | TME_NONCLIENT;
            track.hwndTrack = msg->hwnd;
            TrackMouseEvent(&track);
            *result = 0;
            return true;
        }
        hover(false);
        return false;
    case WM_NCMOUSELEAVE:
    case WM_MOUSEMOVE:
        hover(false);
        return false;
    case WM_NCLBUTTONDOWN:
        if (msg->wParam == HTMAXBUTTON) {
            // Handled here rather than by DefWindowProc, whose own tracking of a
            // maximise button assumes a caption this window does not have.
            m_maximizePressed = true;
            *result = 0;
            return true;
        }
        m_maximizePressed = false;
        return false;
    case WM_NCLBUTTONUP:
        if (msg->wParam == HTMAXBUTTON) {
            const bool fire = m_maximizePressed;
            m_maximizePressed = false;
            *result = 0;
            if (fire)
                toggleMaximize();
            return true;
        }
        m_maximizePressed = false;
        return false;
    case WM_NCLBUTTONDBLCLK:
        if (msg->wParam == HTMAXBUTTON) {
            // Swallowed: the title bar's double-click toggle must not fire from a
            // second click on the button that has already toggled.
            *result = 0;
            return true;
        }
        return false;
    default:
        break;
    }
#endif
    return QWidget::nativeEvent(eventType, message, result);
}

void FramelessWindow::resizeCard(const QSize &size)
{
    if (isMaximized() || isFullScreen())
        showNormal();
    const QMargins m = shadowMargins();
    resize(size.width() + m.left() + m.right(), size.height() + m.top() + m.bottom());
}

QPixmap FramelessWindow::grabCard()
{
    // Grab through the window, not the card: the card is translucent and the rounded
    // background plus the 1px border are painted by this widget.
    return grab(cardRect());
}
