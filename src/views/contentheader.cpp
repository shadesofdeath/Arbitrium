#include "contentheader.h"
#include "../css.h"
#include "../icons.h"
#include "../i18n.h"
#include "../theme.h"
#include "../widgets/segmentedcontrol.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>

namespace {
constexpr qreal PadX = 18.0;
constexpr qreal PadTop = 14.0;
constexpr qreal PadBottom = 10.0;
constexpr qreal Gap = 12.0;        // between the left group, the filter and the glyph
constexpr qreal TextGap = 10.0;    // between title, subtitle and pending label
constexpr int SortSize = 13;
// The margin SortToggle keeps around its glyph: room for the focus ring, which the
// 13px glyph alone has none for. The glyph lands where the header used to paint it —
// its right edge at the padding — and the margin spills into the gap before it.
constexpr int SortRing = 4;

/// Space, Return and Enter are the keys that press a button.
bool isActivateKey(const QKeyEvent *e)
{
    return e->key() == Qt::Key_Space || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
}
} // namespace

// ----------------------------------------------------------- sort toggle ---

SortToggle::SortToggle(QWidget *parent)
    : QWidget(parent)
{
    setCursor(Qt::ArrowCursor);   // the mockup keeps `cursor:default` on the glyph
    setAttribute(Qt::WA_Hover, true);
    // Tab, not click: the focus ring is for the keyboard user, and a mouse click that
    // took focus would leave it painted on the glyph just pressed.
    setFocusPolicy(Qt::TabFocus);
    setFixedSize(sizeHint());
    // The glyph is the whole control, so its name is the only thing a screen reader can
    // say about it — and the only thing a hovering pointer is told.
    const auto retranslate = [this] {
        setToolTip(Locale::tr(QStringLiteral("content.sort")));
        setAccessibleName(Locale::tr(QStringLiteral("content.sort")));
    };
    retranslate();
    connect(Locale::notifier(), &Locale::Notifier::languageChanged, this, retranslate);
    connect(Theme::notifier(), &Theme::Notifier::accentChanged, this, qOverload<>(&QWidget::update));
}

QSize SortToggle::sizeHint() const
{
    return {SortSize + 2 * SortRing, SortSize + 2 * SortRing};
}

void SortToggle::setActive(bool on)
{
    if (m_active == on)
        return;
    m_active = on;
    update();
}

void SortToggle::flip()
{
    m_active = !m_active;
    update();
    Q_EMIT toggled(m_active);
}

void SortToggle::enterEvent(QEnterEvent *e)
{
    m_hovered = true;
    update();
    QWidget::enterEvent(e);
}

void SortToggle::leaveEvent(QEvent *e)
{
    m_hovered = false;
    m_pressed = false;
    update();
    QWidget::leaveEvent(e);
}

void SortToggle::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        m_pressed = true;
        e->accept();
        return;
    }
    QWidget::mousePressEvent(e);
}

void SortToggle::mouseReleaseEvent(QMouseEvent *e)
{
    const bool wasPressed = m_pressed;
    m_pressed = false;
    if (e->button() == Qt::LeftButton) {
        e->accept();
        if (wasPressed && rect().contains(e->pos()))
            flip();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}

void SortToggle::keyPressEvent(QKeyEvent *e)
{
    if (isActivateKey(e)) {
        e->accept();
        flip();
        return;
    }
    QWidget::keyPressEvent(e);
}

void SortToggle::paintEvent(QPaintEvent *)
{
    using namespace Theme;

    QPainter p(this);
    const QColor c = m_active ? Theme::accentInk()
                     : m_hovered ? Color::TextMono()
                                 : Color::TextMuted();
    p.drawPixmap(QPointF(SortRing, SortRing), Icons::sort(c, devicePixelRatioF()));

    // Keyboard focus: a hairline ring around the glyph, the way WindowButton draws its
    // own — there is no border here to recolour the way PillButton does.
    if (hasFocus()) {
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Theme::accentInk(), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5),
                          Metric::ControlRadius, Metric::ControlRadius);
    }
}

// ---------------------------------------------------------------- header ---

ContentHeader::ContentHeader(QWidget *parent)
    : QWidget(parent)
{
    m_filter = new SegmentedControl({Locale::tr(QStringLiteral("segment.all")),
                                     Locale::tr(QStringLiteral("segment.active")),
                                     Locale::tr(QStringLiteral("segment.changed"))},
                                    this);
    connect(m_filter, &SegmentedControl::currentIndexChanged, this, &ContentHeader::filterChanged);

    // Made after the filter, so Tab reaches it after the filter: the order the two sit in.
    m_sort = new SortToggle(this);
    connect(m_sort, &SortToggle::toggled, this, &ContentHeader::sortToggled);

    connect(Theme::notifier(), &Theme::Notifier::accentChanged, this, qOverload<>(&QWidget::update));
    connect(Locale::notifier(), &Locale::Notifier::languageChanged, this, [this] {
        m_filter->setLabels({Locale::tr(QStringLiteral("segment.all")),
                             Locale::tr(QStringLiteral("segment.active")),
                             Locale::tr(QStringLiteral("segment.changed"))});
        // setLabels re-measures the control, and setFixedWidth moves only its right edge.
        // Nothing resizes this header on a language change, so without this the control
        // kept its old left edge: "Tumu / Etkin / Degisen" became "All / Active / Changed"
        // and the group either overlapped the sort glyph or left a gap beside it.
        layoutFilter();
        update();
    });
    setFixedHeight(sizeHint().height());
    // Every metric here comes out of the font, so the face changing means measuring again.
    connect(Theme::notifier(), &Theme::Notifier::typefaceChanged, this, [this] {
        layoutFilter();
        setFixedHeight(sizeHint().height());
        updateGeometry();
        update();
    });

}

qreal ContentHeader::contentHeight() const
{
    // `align-items:center` — the row is as tall as its tallest child.
    const qreal group = Css::ascent(Theme::Font::pageTitle()) + Css::descent(Theme::Font::pageTitle());
    return m_controlsVisible ? qMax(group, qreal(m_filter->height())) : group;
}

QSize ContentHeader::sizeHint() const
{
    return {0, qRound(PadTop + contentHeight() + PadBottom)};
}

void ContentHeader::setTitle(const QString &title)
{
    if (m_title == title)
        return;
    m_title = title;
    update();
}

void ContentHeader::setSubtitle(const QString &subtitle)
{
    if (m_subtitle == subtitle)
        return;
    m_subtitle = subtitle;
    update();
}

void ContentHeader::setPendingLabel(const QString &label)
{
    if (m_pending == label)
        return;
    m_pending = label;
    update();
}

void ContentHeader::setControlsVisible(bool visible)
{
    if (m_controlsVisible == visible)
        return;
    m_controlsVisible = visible;
    m_filter->setVisible(visible);
    m_sort->setVisible(visible);
    setFixedHeight(sizeHint().height());
    updateGeometry();
    layoutFilter();
    update();
}

void ContentHeader::setFilterIndex(int index)
{
    // SegmentedControl::setCurrentIndex emits currentIndexChanged, which is wired to
    // filterChanged; blocked here, since this call is the state telling the control
    // where it already is.
    const QSignalBlocker silent(m_filter);
    m_filter->setCurrentIndex(index);
}

void ContentHeader::setSortActive(bool alphabetical)
{
    m_sort->setActive(alphabetical);   // does not emit
}

void ContentHeader::layoutFilter()
{
    const qreal x = width() - PadX - SortSize - Gap - m_filter->width();
    const qreal y = PadTop + (contentHeight() - m_filter->height()) / 2.0;
    m_filter->move(qRound(x), qRound(y));

    // The glyph's right edge at the padding, as it was painted before it was a widget;
    // the toggle's margin sits in the gap between it and the filter.
    const qreal sortY = PadTop + (contentHeight() - m_sort->height()) / 2.0;
    m_sort->move(qRound(width() - PadX - SortSize - SortRing), qRound(sortY));
}

void ContentHeader::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    layoutFilter();
}

void ContentHeader::paintEvent(QPaintEvent *)
{
    using namespace Theme;

    QPainter p(this);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QFont &titleFont = Font::pageTitle();
    const QFont &subFont = Font::pageSub();

    // All three strings share one baseline (`align-items:baseline`), and the group as a
    // whole is centred in the row.
    const qreal groupH = Css::ascent(titleFont) + Css::descent(titleFont);
    const qreal groupTop = PadTop + (contentHeight() - groupH) / 2.0;
    const qreal baseline = groupTop + Css::ascent(titleFont);

    qreal right = width() - PadX;
    if (m_controlsVisible)
        right = m_filter->x() - Gap;

    qreal x = PadX;
    const QRectF titleBox(x, 0, qMax(0.0, right - x), height());
    const qreal titleW = qMin(Css::textWidth(titleFont, m_title), titleBox.width());
    Css::drawText(&p, titleBox, baseline, titleFont, Color::TextPrimary(), m_title,
                  Qt::AlignLeft, true);

    x += titleW + TextGap;
    if (!m_subtitle.isEmpty() && x < right) {
        const QRectF box(x, 0, right - x, height());
        Css::drawText(&p, box, baseline, subFont, Color::TextDim(), m_subtitle, Qt::AlignLeft, true);
        x += qMin(Css::textWidth(subFont, m_subtitle), box.width());
    }

    if (!m_pending.isEmpty()) {
        // Same 10px flex gap as between the title and the subtitle.
        const qreal px = x + (m_subtitle.isEmpty() ? 0.0 : TextGap);
        if (px < right)
            Css::drawText(&p, QRectF(px, 0, right - px, height()), baseline, subFont,
                          Theme::accentInk(), m_pending, Qt::AlignLeft, true);
    }
}
