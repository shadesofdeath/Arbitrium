// contentheader.h — §3 of the handoff.
//
//   padding 14px 18px 10px · gap 12px
//   left  : title 15px/600/-.01em · sub 11px #6E6E78 · pending 11px accent, all sharing
//           one baseline, 10px apart
//   right : the segmented filter, then a 13px sort glyph
//
// On Genel Bakış the filter, the sort glyph and the pending label are hidden, exactly as
// the mockup's `notOv` guard does — which also makes the header 2px shorter there.

#pragma once

#include <QWidget>

class SegmentedControl;

/// The alphabetical-order glyph at the end of the header row. A widget rather than a
/// rectangle the header hit-tests itself, for the reason FluentSortToggle is one: so it
/// can take Tab focus and be pressed from the keyboard like the filter beside it — the
/// glyph was the one control in the classic chrome a keyboard could not reach. Unfocused
/// it paints what the header painted before, the 13px glyph and nothing around it; the
/// margin it keeps around the glyph exists for the focus ring alone.
class SortToggle : public QWidget
{
    Q_OBJECT

public:
    explicit SortToggle(QWidget *parent = nullptr);

    bool isActive() const { return m_active; }
    /// Puts the toggle where the state says, without toggled() firing.
    void setActive(bool on);

    QSize sizeHint() const override;

Q_SIGNALS:
    void toggled(bool active);

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    /// Space and Return flip the sort; the toggle takes Tab focus for that.
    void keyPressEvent(QKeyEvent *) override;

private:
    void flip();

    bool m_active = false;
    bool m_hovered = false;
    bool m_pressed = false;
};

class ContentHeader : public QWidget
{
    Q_OBJECT

public:
    explicit ContentHeader(QWidget *parent = nullptr);

    void setTitle(const QString &title);
    void setSubtitle(const QString &subtitle);
    void setPendingLabel(const QString &label);   ///< "3 bekliyor"; empty hides it
    void setControlsVisible(bool visible);

    /// The controls put where the state says, without either signal below firing: the
    /// chrome calls these to follow AppState, and AppState is where the signals end up.
    void setFilterIndex(int index);
    void setSortActive(bool alphabetical);

    QSize sizeHint() const override;

Q_SIGNALS:
    void filterChanged(int index);
    void sortToggled(bool alphabetical);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    /// Puts the filter control and the sort toggle where they belong. Called from
    /// resizeEvent and from every path that can change the filter's width — the two are
    /// placed by hand rather than by a layout, so nothing else moves them.
    void layoutFilter();

    qreal contentHeight() const;

    QString m_title;
    QString m_subtitle;
    QString m_pending;
    bool m_controlsVisible = true;
    SegmentedControl *m_filter = nullptr;
    SortToggle *m_sort = nullptr;
};
