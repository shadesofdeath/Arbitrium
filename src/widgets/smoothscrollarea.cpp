#include "smoothscrollarea.h"
#include "../settings.h"
#include "../theme.h"

#include <QPropertyAnimation>
#include <QScrollBar>
#include <QWheelEvent>

SmoothScrollArea::SmoothScrollArea(QWidget *parent)
    : QScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setWidgetResizable(true);
    viewport()->setAutoFillBackground(false);
    applyStyle();
    connect(Theme::notifier(), &Theme::Notifier::appearanceChanged,
            this, &SmoothScrollArea::applyStyle);

    m_anim = new QPropertyAnimation(verticalScrollBar(), "value", this);
    m_anim->setDuration(190);
    m_anim->setEasingCurve(QEasingCurve::OutCubic);
}

void SmoothScrollArea::setWidget(QWidget *widget)
{
    QScrollArea::setWidget(widget);
    // QScrollArea::setWidget turns autoFillBackground on for the widget it is given, and
    // the stylesheet that used to make it transparent again is gone (see applyStyle):
    // the page would otherwise paint the palette's window colour over the card.
    if (widget)
        widget->setAutoFillBackground(false);
}

void SmoothScrollArea::applyStyle()
{
    // On the bars themselves, not on the area. A sheet set on the area with a descendant
    // selector is re-polished onto every widget under it — each of the ~700 catalogue
    // rows and their controls — on every appearance change, for every one of the twelve
    // areas; the bars are the only thing the sheet ever styled. The area and the viewport
    // paint nothing of their own (autoFillBackground is off on both, and on the widget
    // by setWidget above), so the transparent-background rule was doing nothing either.
    const QString sheet = QStringLiteral(R"(
        QScrollBar:vertical {
            background: transparent;
            width: %1px;
            margin: 0;
        }
        QScrollBar::handle:vertical {
            background: %2;
            border: 2px solid %3;
            border-radius: %4px;
            min-height: 28px;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0; width: 0; background: transparent; border: none;
        }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
            background: transparent;
        }
    )")
                              .arg(Theme::Metric::ScrollBarWidth)
                              .arg(Theme::Color::ScrollThumb().name(), Theme::Color::Window().name())
                              // Half the track, so the handle stays a capsule whatever
                              // the track is widened to. It was a literal 4 next to a
                              // literal 8 and the two were the same number by
                              // coincidence, not by construction.
                              .arg(Theme::Metric::ScrollBarWidth / 2);
    verticalScrollBar()->setStyleSheet(sheet);
    horizontalScrollBar()->setStyleSheet(sheet);
}

void SmoothScrollArea::scrollToTop()
{
    m_anim->stop();
    verticalScrollBar()->setValue(0);
    m_target = 0;
}

void SmoothScrollArea::wheelEvent(QWheelEvent *e)
{
    QScrollBar *bar = verticalScrollBar();
    if (!Settings::instance().smoothScroll() || !bar->isVisible()
        || bar->maximum() == 0 || e->angleDelta().y() == 0) {
        QScrollArea::wheelEvent(e);
        return;
    }

    // Three "lines" per notch, matching Qt's default step, but eased.
    //
    // Accumulated rather than divided per event. A precision touchpad and a free-spinning
    // wheel deliver deltas well under the 120 of one notch — 20, 40 — and "delta / 120"
    // is zero for every one of them, so the event was accepted and the page did not move:
    // with smooth scrolling on, which is the default, those devices scrolled nothing at
    // all. The remainder is carried into the next event, so a notch's worth of small
    // deltas still adds up to one notch.
    const int step = bar->singleStep() * 3;
    m_wheelRemainder += e->angleDelta().y();
    const int notches = m_wheelRemainder / 120;
    m_wheelRemainder -= notches * 120;
    const int delta = notches * step;
    if (delta == 0) {
        e->accept();   // less than a notch so far; the rest arrives with the next event
        return;
    }

    if (m_anim->state() != QAbstractAnimation::Running)
        m_target = bar->value();
    m_target = qBound(bar->minimum(), m_target - delta, bar->maximum());

    m_anim->stop();
    m_anim->setStartValue(bar->value());
    m_anim->setEndValue(m_target);
    m_anim->start();

    e->accept();
}
