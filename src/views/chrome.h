// chrome.h — what a window shell is, seen from MainWindow.
//
// The pages — overview, tweak list, settings, journal, cleaner and the rest — are built
// once and live in one QStackedWidget. Everything around that stack is the chrome: the
// title bar, the navigation, the header over the page, the bar that applies. Two of
// them exist, the classic sidebar shell and the Fluent rail-and-pane one, and the window
// talks to whichever is wearing the stack through this interface so that swapping them
// is a rebuild of the chrome and nothing else.
//
// A Chrome owns the widgets it creates on the card and deletes them with itself; the
// card's root layout is the window's to replace.

#pragma once

#include <QObject>
#include <QRect>
#include <QRegion>
#include <QString>

class QWidget;
struct Sample;

class Chrome : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    /// Lays this shell out on \a card around \a stack, which the shell reparents as it
    /// needs. \a card has no layout when this is called.
    virtual void build(QWidget *card, QWidget *stack) = 0;

    /// The title bar's rectangle in card coordinates: the one strip the apply overlay
    /// leaves uncovered, so the window stays movable while a write runs. In the Fluent
    /// shell that bar spans only the content column — the search box and the rail share
    /// its band on the left and are covered like everything else, since typing into the
    /// search box would rebuild the list under the scrim.
    virtual QRect titleBarRect() const = 0;

    /// Everything in \a inner (the card inside its border) the overlay must cover. The
    /// bar's right edge is taken from \a inner rather than from the bar: a window
    /// resize reaches the overlay before the layout has widened the bar, and the strip
    /// left open must be the whole row either way.
    QRegion overlayRegion(const QRect &inner) const
    {
        QRect bar = titleBarRect();
        if (!bar.isValid())
            return QRegion(inner);
        bar.setRight(inner.right());
        return QRegion(inner) - bar;
    }

    /// The maximise button's rectangle in card coordinates, for the window's native
    /// hit-test: Windows 11 shows its Snap Layouts flyout over whatever answers
    /// HTMAXBUTTON there. Empty when the shell has no such button.
    virtual QRect maximizeButtonRect() const { return {}; }
    /// The hover state the window relays while the pointer is over that rectangle — the
    /// button gets no mouse events of its own once the hit-test has claimed it.
    virtual void setMaximizeHovered(bool hovered) { Q_UNUSED(hovered); }

    virtual void setMaximized(bool maximized) = 0;
    virtual void setSystemSummary(const QString &summary) { Q_UNUSED(summary); }

    // navigation
    virtual void setSelected(const QString &id) = 0;
    virtual void setCategoryCount(const QString &id, const QString &text) = 0;

    // the header over the page
    virtual void setTitle(const QString &title) = 0;
    virtual void setSubtitle(const QString &subtitle) = 0;
    virtual void setPendingLabel(const QString &label) = 0;
    virtual void setControlsVisible(bool visible) = 0;
    /// The filter and the sort control, put where AppState says they are. Both shells
    /// initialise their controls from the state in build() and follow its filterChanged
    /// and sortChanged from then on, so a shell switch cannot desync the list from the
    /// controls over it. Neither call re-emits filterChanged() or sortToggled().
    virtual void setFilterIndex(int filter) = 0;
    virtual void setSortActive(bool alphabetical) = 0;
    /// The three filter positions' counts for the page on screen. The classic header
    /// has no place for them.
    virtual void setFilterCounts(int all, int enabled, int changed)
    { Q_UNUSED(all); Q_UNUSED(enabled); Q_UNUSED(changed); }

    // the bar that applies
    virtual void setPending(int count) = 0;
    virtual void setSummary(const QString &summary) { Q_UNUSED(summary); }
    virtual void setNotice(const QString &text) = 0;

    // search
    virtual QString searchText() const = 0;
    virtual void setSearchText(const QString &text) = 0;
    virtual void clearSearch() = 0;
    virtual void focusSearch() = 0;

    // the live machine, for a shell that shows it
    virtual void setSample(const Sample &sample) { Q_UNUSED(sample); }
    virtual void setRestorePoint(const QString &text) { Q_UNUSED(text); }

Q_SIGNALS:
    void categoryActivated(const QString &id);
    void queryChanged(const QString &query);
    /// An AppState::Filter, as an int.
    void filterChanged(int filter);
    void sortToggled(bool alphabetical);
    void applyRequested();
    void revertRequested();
    void minimizeRequested();
    void maximizeToggleRequested();
    void closeRequested();
    void restorePointRequested();
};
