#include "classicchrome.h"
#include "contentheader.h"
#include "sidebar.h"
#include "statusbar.h"
#include "titlebar.h"
#include "../appstate.h"
#include "../widgets/searchfield.h"

#include <QHBoxLayout>
#include <QVBoxLayout>

ClassicChrome::ClassicChrome(AppState *state, QObject *parent)
    : Chrome(parent)
    , m_state(state)
{
}

ClassicChrome::~ClassicChrome()
{
    delete m_titleBar;
    delete m_sidebar;
    delete m_header;
    delete m_statusBar;
}

void ClassicChrome::build(QWidget *card, QWidget *stack)
{
    auto *root = new QVBoxLayout(card);
    root->setContentsMargins(1, 1, 1, 1);   // the card's own 1px border
    root->setSpacing(0);

    m_titleBar = new TitleBar(card);
    root->addWidget(m_titleBar);

    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    root->addLayout(row, 1);

    m_sidebar = new Sidebar(m_state, card);
    row->addWidget(m_sidebar);

    auto *main = new QVBoxLayout;
    main->setContentsMargins(0, 0, 0, 0);
    main->setSpacing(0);
    row->addLayout(main, 1);

    m_header = new ContentHeader(card);
    main->addWidget(m_header);

    stack->setParent(card);
    main->addWidget(stack, 1);
    stack->show();

    m_statusBar = new StatusBar(card);
    main->addWidget(m_statusBar);

    for (QWidget *w : {static_cast<QWidget *>(m_titleBar), static_cast<QWidget *>(m_sidebar),
                       static_cast<QWidget *>(m_header), static_cast<QWidget *>(m_statusBar)})
        w->show();

    connect(m_titleBar, &TitleBar::minimizeRequested, this, &Chrome::minimizeRequested);
    connect(m_titleBar, &TitleBar::maximizeToggleRequested, this, &Chrome::maximizeToggleRequested);
    connect(m_titleBar, &TitleBar::closeRequested, this, &Chrome::closeRequested);
    connect(m_sidebar, &Sidebar::categoryActivated, this, &Chrome::categoryActivated);
    connect(m_sidebar->search(), &SearchField::textChanged, this, &Chrome::queryChanged);
    // The classic filter is in AppState's own order: Tümü, Etkin, Değişen.
    connect(m_header, &ContentHeader::filterChanged, this, &Chrome::filterChanged);
    connect(m_header, &ContentHeader::sortToggled, this, &Chrome::sortToggled);
    connect(m_statusBar, &StatusBar::applyRequested, this, &Chrome::applyRequested);
    connect(m_statusBar, &StatusBar::revertRequested, this, &Chrome::revertRequested);

    // The state is the one copy of the filter and the sort; the controls are a view of
    // it. Read once here — a chrome built after a shell switch inherits whatever the
    // other shell's controls had set — and followed from then on. Both setters swallow
    // their control's own signal, so this cannot bounce back through filterChanged().
    setFilterIndex(int(m_state->filter()));
    setSortActive(m_state->alphabetical());
    connect(m_state, &AppState::filterChanged, this,
            [this] { setFilterIndex(int(m_state->filter())); });
    connect(m_state, &AppState::sortChanged, this,
            [this] { setSortActive(m_state->alphabetical()); });
}

QRect ClassicChrome::titleBarRect() const
{
    return m_titleBar ? m_titleBar->geometry() : QRect();
}

QRect ClassicChrome::maximizeButtonRect() const
{
    return m_titleBar ? m_titleBar->maximizeButtonRect() : QRect();
}

void ClassicChrome::setMaximizeHovered(bool hovered)
{
    if (m_titleBar)
        m_titleBar->setMaximizeHovered(hovered);
}

// Every setter below is guarded: the card deletes these widgets as its children when
// the window closes, and a queued signal — the monitor's sample, a scan finishing — can
// still land on the chrome between that and its own destruction.

void ClassicChrome::setMaximized(bool maximized)
{
    if (m_titleBar)
        m_titleBar->setMaximized(maximized);
}

void ClassicChrome::setSystemSummary(const QString &summary)
{
    if (m_titleBar)
        m_titleBar->setSystemSummary(summary);
}

void ClassicChrome::setSelected(const QString &id)
{
    if (m_sidebar)
        m_sidebar->setSelected(id);
}

void ClassicChrome::setCategoryCount(const QString &id, const QString &text)
{
    if (m_sidebar)
        m_sidebar->setCategoryCount(id, text);
}

void ClassicChrome::setTitle(const QString &title)
{
    if (m_header)
        m_header->setTitle(title);
}

void ClassicChrome::setSubtitle(const QString &subtitle)
{
    if (m_header)
        m_header->setSubtitle(subtitle);
}

void ClassicChrome::setPendingLabel(const QString &label)
{
    if (m_header)
        m_header->setPendingLabel(label);
}

void ClassicChrome::setControlsVisible(bool visible)
{
    if (m_header)
        m_header->setControlsVisible(visible);
}

void ClassicChrome::setFilterIndex(int filter)
{
    if (m_header)
        m_header->setFilterIndex(filter);
}

void ClassicChrome::setSortActive(bool alphabetical)
{
    if (m_header)
        m_header->setSortActive(alphabetical);
}

void ClassicChrome::setPending(int count)
{
    if (m_statusBar)
        m_statusBar->setPending(count);
}

void ClassicChrome::setSummary(const QString &summary)
{
    if (m_statusBar)
        m_statusBar->setSummary(summary);
}

void ClassicChrome::setNotice(const QString &text)
{
    if (m_statusBar)
        m_statusBar->setNotice(text);
}

QString ClassicChrome::searchText() const
{
    return m_sidebar ? m_sidebar->search()->text() : QString();
}

void ClassicChrome::setSearchText(const QString &text)
{
    if (m_sidebar)
        m_sidebar->search()->setText(text);
}

void ClassicChrome::clearSearch()
{
    if (m_sidebar)
        m_sidebar->search()->clearText();
}

void ClassicChrome::focusSearch()
{
    if (m_sidebar)
        m_sidebar->search()->focusField();
}
