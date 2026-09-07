// framelesswindow.h — the window shell.
//
//   1060×820 card · radius 9px · border 1px #26262B · background #121214
//   drop shadow, painted by the window itself into a transparent margin
//
// Moving and resizing are delegated to the compositor through QWindow::startSystemMove()
// and startSystemResize(), so Aero Snap, edge-drag maximise and the double-click gesture
// all behave natively even though the frame is ours.
//
// The shadow margin collapses to zero when the window is maximised, when it is snapped
// to an edge of the screen — Windows puts the whole window against that edge, margin
// included, and 28px of empty shadow between the card and the edge was the gap the
// snap exists to close — and also when the screen is too short to afford it: an 820px
// card plus a literal 80px CSS blur does not fit on a 960pt-tall desktop.
//
// Windows 11's Snap Layouts flyout opens over whatever answers HTMAXBUTTON to the
// native hit-test, so the window claims the maximise button's rectangle there and
// nothing else: the drag, the resize bands and every other control stay Qt's. While
// the pointer is over that rectangle Windows sends non-client messages instead of
// client ones, so the hover and the click are relayed to the button from nativeEvent
// through two hooks a subclass fills in from its chrome.
//
// A BorderGlow overlay rides on top of everything and walks a soft light around that
// border; it is switched from the settings page and is purely decorative.

#pragma once

#include <QPixmap>
#include <QWidget>

class BorderGlow;

class FramelessWindow : public QWidget
{
    Q_OBJECT

public:
    explicit FramelessWindow(QWidget *parent = nullptr);

    /// Parent for everything inside the card. Never null.
    QWidget *card() const { return m_card; }

    /// Minimum size of the card itself, excluding the shadow margin.
    void setCardMinimumSize(const QSize &size);

    void toggleMaximize();

    /// Resizes the window so the card is  size, leaving the maximized state first if
    /// need be. The --window switch, which exists to photograph the layout at a width.
    void resizeCard(const QSize &size);

    /// Renders just the card (no shadow) — used by the --screenshot switch.
    QPixmap grabCard();

Q_SIGNALS:
    void maximizedChanged(bool maximized);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void moveEvent(QMoveEvent *) override;
    void changeEvent(QEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    bool event(QEvent *) override;
    bool eventFilter(QObject *watched, QEvent *e) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;

    /// The maximise button in card coordinates, for the native hit-test; empty when the
    /// window has none, which is the default and leaves the hit-test alone.
    virtual QRect maximizeButtonRect() const { return {}; }
    /// The hover the hit-test relays while the pointer is over that rectangle.
    virtual void setMaximizeButtonHovered(bool hovered) { Q_UNUSED(hovered); }

private:
    QMargins shadowMargins() const;
    QRect cardRect() const;

    /// Re-reads whether the window sits snapped against the screen's edges and, when
    /// that changed, collapses or restores the shadow margin. From every move and resize.
    void updateSnapState();
    /// The minimum size, the card and the glow put where the current margins say.
    void applyMargins();

    /// The resize edges under  pos.  insideToo says whether the band just inside the
    /// card edge counts as well as the one over the shadow; see eventFilter() for when it
    /// must not.
    Qt::Edges edgeAt(const QPoint &pos, bool insideToo = true) const;
    void rebuildShadow();
    void layoutGlow();

    /// Sets the resize cursor for \a edges, or puts it back to the arrow when \a edges is
    /// empty. Driven from an application-wide event filter rather than this widget's own
    /// mouseMoveEvent: that only fires while the pointer is directly over FramelessWindow's
    /// own (mostly unclad) area, so the moment it crosses onto any child — a scrollbar, a
    /// row, a button — nothing here would otherwise run again to put the cursor back.
    void applyEdgeCursor(const QPoint &pos, bool insideToo = true);

    QWidget *m_card = nullptr;
    BorderGlow *m_glow = nullptr;
    QSize m_cardMinimum;
    QPixmap m_shadow;
    bool m_shadowEnabled = true;
    bool m_snapped = false;           ///< against the screen's edges; the margin is off
    bool m_maximizeHovered = false;   ///< the pointer is over the button the hit-test owns
    bool m_maximizePressed = false;   ///< a non-client press on it, awaiting its release
    bool m_maximizeStyleSet = false;  ///< WS_MAXIMIZEBOX confirmed on the native window
};
