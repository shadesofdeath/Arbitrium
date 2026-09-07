// smoothscrollarea.h — scroll container for the main content column.
//
// Carries the mockup's scrollbar skin — a transparent track the width of
// Theme::Metric::ScrollBarWidth, holding a thumb in the palette's scroll colour inset by a
// 2px window-coloured border and capped at half the track — and eases wheel scrolling
// instead of jumping in three-line steps.
//
// The two numbers are named rather than written down here because they moved once already:
// the mockup's 8px track left a 4px thumb after the border, and a comment that repeats a
// constant is a comment that will disagree with it.

#pragma once

#include <QScrollArea>

class QPropertyAnimation;

class SmoothScrollArea : public QScrollArea
{
    Q_OBJECT

public:
    explicit SmoothScrollArea(QWidget *parent = nullptr);

    /// QScrollArea::setWidget, then the widget's background switched off again — the
    /// base turns it on, and every page here paints on the card behind it. Hides the
    /// base's non-virtual method; every caller holds a SmoothScrollArea.
    void setWidget(QWidget *widget);

    void scrollToTop();

private Q_SLOTS:
    /// The scrollbar skin is a stylesheet, so it has to be rebuilt when the palette
    /// changes. Set on the two bars, never on the area — see the .cpp.
    void applyStyle();

protected:
    void wheelEvent(QWheelEvent *) override;

private:
    QPropertyAnimation *m_anim = nullptr;
    int m_target = 0;
    int m_wheelRemainder = 0;   ///< eighths of a degree not yet turned into a step
};
