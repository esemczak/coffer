#include "browser.h"

#include <QQmlEngine>
#include <QSignalBlocker>

#include <algorithm>
#include <utility>

#include "vimfield.h"

namespace {

// Held down, a key repeats only if all it does is move.
bool onlyMoves(int key, Qt::KeyboardModifiers modifiers, const QString &text) {
    switch (key) {
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
        return true;
    case Qt::Key_D:
    case Qt::Key_U:
        return modifiers == Qt::ControlModifier;
    default:
        return text == "j" || text == "k";
    }
}

// The rows of the sidebar for what a filter says.
QString placeKey(const Filter &filter) {
    switch (filter.place) {
    case Filter::Favourites:
        return "favourites";
    case Filter::Folder:
        return "folder:" + filter.folderId;
    case Filter::NoFolder:
        return "none";
    case Filter::Archive:
        return "archive";
    case Filter::Trash:
        return "trash";
    default:
        return "all";
    }
}

QString typeKey(const Filter &filter) {
    return filter.type ? QString("type:%1").arg(filter.type) : QString();
}

// The one the cursor belongs on: a type only if it is that of the whole vault.
QString rowKey(const Filter &filter) {
    return filter.type && filter.place == Filter::All ? typeKey(filter) : placeKey(filter);
}

} // namespace

Browser::Browser(VaultApi *api, Session *session, Settings *settings, QObject *parent)
    : QObject(parent), m_session(session), m_settings(settings), m_vault(api), m_terminal(&m_vault),
      m_actions(api, session, &m_vault, &m_terminal), m_editor(api) {
    qmlRegisterType<VimField>("Coffer", 1, 0, "VimField");
    connect(&m_vault, &Vault::changed, this, &Browser::refresh);
    connect(item(), &OpenItem::changed, this, &Browser::updateFields);
    connect(&m_actions, &ItemActions::changed, this, &Browser::changed);
    connect(&m_actions, &ItemActions::copied, this, &Browser::copied);
    connect(&m_actions, &ItemActions::takingKeyboard, this, &Browser::interrupt);
    connect(&m_actions, &ItemActions::said, this, [this](const QString &message, bool refused) {
        refused ? refuse(message) : say(message);
    });
    // Back to the fields, or on to the one after or before.
    connect(&m_actions, &ItemActions::textLeft, this, [this](int towards) {
        if (towards)
            moveBy(towards);
    });
    m_editor.setFolders([this] { return folderNames(); });
    connect(&m_editor, &Editor::changed, this, &Browser::changed);
    connect(&m_editor, &Editor::openChanged, this, &Browser::showForm);
    connect(&m_editor, &Editor::copying, &m_actions, &ItemActions::copyFromForm);
    connect(&m_editor, &Editor::said, this, [this](const QString &message, bool refused) {
        refused ? refuse(message) : say(message);
    });
    connect(clipboard(), &Clipboard::secondsLeftChanged, this, [this] {
        if (clipboard()->secondsLeft() == 0)
            m_terminal.clipboardCleared();
    });
    connect(session, &Session::aboutToLock, this, &Browser::forget);
    // Session syncs by itself once, right after this.
    connect(session, &Session::stateChanged, this, [this] {
        const bool tried = std::exchange(m_unlocking, m_session->state() == Session::Unlocking);
        if (tried && m_session->state() == Session::Locked && !m_session->message().isEmpty())
            m_terminal.denied();
        if (m_session->state() != Session::Unlocked)
            return;
        m_firstSync = m_syncing = true;
        m_terminal.unlocked();
        m_terminal.syncStarted();
        load();
    });
    connect(session, &Session::changed, this, [this] {
        if (!m_firstSync || m_session->state() != Session::Unlocked)
            return;
        m_firstSync = m_syncing = false;
        m_offline = m_session->offline();
        m_terminal.syncEnded(!m_offline);
        emit changed();
    });
    connect(session, &Session::synced, this, &Browser::load);
}

void Browser::forget() {
    ++m_epoch;
    m_loaded = m_loading = m_failed = false;
    m_firstSync = m_syncing = m_offline = false;
    m_keys.reset();
    m_editor.forget();
    m_actions.forget();
    m_helping = m_searching = m_wholeVault = m_refused = false;
    for (QString *text : {&m_search, &m_folderSearch, &m_fieldKey, &m_pending, &m_message})
        text->clear();
    m_placeKey = "all";
    m_pane = ListKeys::Items;
    m_touched = m_leftInFolders = m_saidEmpty = false;
    m_vault.clear();
    m_terminal.clear(); // last, for what the rest may have told it
    emit changed();
    emit forgotten();
}

// Reading and syncing

void Browser::load() {
    m_loading = true;
    emit changed();
    m_vault.load([this, epoch = m_epoch](bool ok) {
        if (m_epoch != epoch)
            return;
        m_loading = false;
        m_failed = !ok;
        if (ok && !std::exchange(m_loaded, true))
            m_terminal.vaultRead();
        if (m_saidEmpty) // it may no longer be so
            say({});
        choosePane();
        emit changed();
    });
}

void Browser::sync() {
    if (m_syncing) {
        say(tr("Syncing…"));
        return;
    }
    m_syncing = true;
    m_terminal.syncStarted();
    m_vault.sync([this, epoch = m_epoch](bool ok) {
        if (m_epoch != epoch)
            return;
        m_syncing = false;
        m_offline = !ok;
        m_terminal.syncEnded(ok);
        if (ok) {
            m_loaded = true;
            m_failed = false;
            say(tr("Synced."));
        } else {
            load(); // what bw has here, and to tell which of the two failed
        }
        emit changed();
    });
    emit changed();
}

QString Browser::problem() const {
    if (m_failed)
        return tr("The vault could not be read. Press gs to try again.");
    return m_offline ? tr("Syncing failed, so this may be out of date. Press gs to try again.") : QString();
}

// The vault's contents or what is shown of them changed: finds the cursors'
// rows again.
void Browser::refresh() {
    m_placeRow = places()->rowOf(m_placeKey);
    if (m_placeRow < 0 && m_searching && m_pane == ListKeys::Sidebar && !m_folderSearch.isEmpty()) {
        m_placeKey = foundPlace();
        m_placeRow = places()->rowOf(m_placeKey);
    } else if (m_placeRow < 0) {
        cursorToOpenPlace();
    }
    const int row = items()->rowOf(item()->id());
    if (row >= 0) {
        m_itemRow = row;
        m_actions.open(item()->id());
    } else {
        // The one that has its place now.
        m_itemRow = qMin(qMax(0, m_itemRow), items()->rowCount() - 1);
        m_fieldKey.clear();
        m_actions.open(items()->keys().value(m_itemRow));
    }
    if (m_saidEmpty && items()->rowCount() > 0)
        say({});
    emit changed();
}

// Where the keyboard starts: with the items, or with the folders beside them
// if there are none. Once the person did anything, it is where they put it.
void Browser::choosePane() {
    if (m_touched || !m_loaded)
        return;
    m_leftInFolders = m_foldersBeside && items()->rowCount() == 0;
    m_pane = m_leftInFolders ? ListKeys::Sidebar : ListKeys::Items;
    emit changed();
}

void Browser::setFoldersBeside(bool beside) {
    if (beside == m_foldersBeside)
        return;
    m_foldersBeside = beside;
    choosePane();
    if (!beside && m_leftInFolders) // they would cover what was opened
        setPane(ListKeys::Items);
    emit changed();
}

// What is shown

bool Browser::idle() const {
    return !m_searching && !m_helping && !asking() && textKey().isEmpty() && m_pending.isEmpty() && !m_editor.busy();
}

QString Browser::openPlace() const {
    return placeKey(m_vault.filter());
}

QString Browser::openType() const {
    return typeKey(m_vault.filter());
}

QString Browser::heading() const {
    const Filter filter = m_vault.filter();
    const QString place = ItemActions::oneLine(m_vault.name({filter.place, filter.folderId, 0}));
    return filter.type ? place + " · " + m_vault.name({Filter::All, {}, filter.type}) : place;
}

QString Browser::placesNote() const {
    return m_vault.sidebar()->rowCount() == 0 && !m_folderSearch.isEmpty() ? tr("No folder is called that.") : QString();
}

QString Browser::itemsNote() const {
    if (m_vault.items()->rowCount() > 0)
        return {};
    if (!m_loaded)
        return m_loading ? tr("Reading the vault…") : problem();
    if (!m_search.isEmpty())
        return tr("Nothing found.");
    const Filter filter = m_vault.filter();
    if (filter == Filter() && m_vault.count({Filter::Trash}) + m_vault.count({Filter::Archive}) == 0)
        return tr("The vault is empty.");
    if (filter.type == 0 && filter.place == Filter::Folder)
        return tr("This folder is empty.");
    if (filter.type == 0 && filter.place == Filter::Trash)
        return tr("The trash is empty.");
    return tr("No items here.");
}

void Browser::say(const QString &message) {
    m_message = message;
    m_refused = m_saidEmpty = false;
    emit changed();
}

void Browser::refuse(const QString &message) {
    m_message = message;
    m_refused = true;
    m_saidEmpty = false;
    emit changed();
}

// For a key that has no item to go to.
void Browser::refuseEmpty() {
    if (m_loaded)
        refuse(tr("Nothing here. Press h to go to the folders."));
    else if (m_loading)
        say(itemsNote());
    else
        refuse(itemsNote());
    m_saidEmpty = true;
}

// Keys

void Browser::press(int key, int modifiers, const QString &text, bool repeated, int rows) {
    const auto held = Qt::KeyboardModifiers(modifiers);
    if (repeated && !onlyMoves(key, held & ~Qt::KeyboardModifiers(Qt::KeypadModifier), text))
        return;
    m_touched = true;
    emit keyPressed();
    if (m_session->state() != Session::Unlocked || asking() || m_helping || m_editor.busy())
        return;
    const bool inTrash = m_vault.filter().place == Filter::Trash;
    const auto [action, count] = m_keys.press(ListKeys::Pane(m_pane), inTrash, key, held, text);
    if (action == ListKeys::Pending) {
        m_pending += text;
        emit changed();
        return;
    }
    m_pending.clear();
    if (action != ListKeys::None) {
        say({});
        act(action, count, rows);
    }
    emit changed();
}

void Browser::interrupt() {
    m_keys.reset();
    m_pending.clear();
    emit changed();
}

void Browser::act(ListKeys::Action action, int count, int rows) {
    const bool inSidebar = m_pane == ListKeys::Sidebar;
    const int half = qMax(1, rows / 2) * count;
    if (m_pane == ListKeys::Items && items()->rowCount() == 0) {
        switch (action) {
        case ListKeys::Down:
        case ListKeys::Up:
        case ListKeys::Top:
        case ListKeys::Bottom:
        case ListKeys::HalfDown:
        case ListKeys::HalfUp:
        case ListKeys::PaneRight:
        case ListKeys::Open:
            refuseEmpty();
            return;
        default:
            break;
        }
    }
    switch (action) {
    case ListKeys::None:
    case ListKeys::Pending:
        break;
    case ListKeys::Down:
        moveBy(count);
        break;
    case ListKeys::Up:
        moveBy(-count);
        break;
    case ListKeys::Top:
        moveTo(count - 1);
        break;
    case ListKeys::Bottom:
        moveTo(count == 0 ? INT_MAX : count - 1);
        break;
    case ListKeys::HalfDown:
    case ListKeys::HalfUp: {
        const int direction = action == ListKeys::HalfDown ? 1 : -1;
        if (m_pane == ListKeys::Details)
            emit scrolled(direction * count);
        else
            moveBy(direction * half);
        break;
    }
    case ListKeys::PaneLeft:
        setPane(qMax(0, m_pane - count));
        break;
    case ListKeys::PaneRight:
        setPane(qMin(2, m_pane + count));
        break;
    case ListKeys::Open:
        if (inSidebar)
            enterPlace();
        else
            setPane(ListKeys::Details);
        break;
    case ListKeys::Search:
        startSearch(inSidebar ? ListKeys::Sidebar : ListKeys::Items, false);
        break;
    case ListKeys::SearchAll:
        startSearch(ListKeys::Items, true);
        break;
    case ListKeys::NextHit:
        nextHit(count);
        break;
    case ListKeys::PrevHit:
        nextHit(-count);
        break;
    case ListKeys::Copy:
        copyHere();
        break;
    case ListKeys::CopyPassword:
    case ListKeys::CopyUser:
    case ListKeys::CopyCode:
    case ListKeys::CopyNotes:
        m_actions.copyKind(action);
        break;
    case ListKeys::Reveal:
        m_actions.toggleSecrets();
        break;
    case ListKeys::Drawer:
        setPane(inSidebar ? ListKeys::Items : ListKeys::Sidebar);
        break;
    case ListKeys::OpenUrl:
        m_actions.openWebsite(fieldHere(), false);
        break;
    case ListKeys::OpenUrlAndCopy:
        m_actions.openWebsite(fieldHere(), true);
        break;
    case ListKeys::EnterText:
        enterText({});
        break;
    case ListKeys::SelectText:
        enterText("v");
        break;
    case ListKeys::SelectLines:
        enterText("V");
        break;
    case ListKeys::Restore:
    case ListKeys::DeleteForever:
        if (inSidebar)
            refuse(tr("This works on items. Press l to go to them."));
        else
            refuse(tr("Editing is not available yet."));
        break;
    case ListKeys::New:
        inSidebar ? refuse(tr("Editing is not available yet.")) : startNew();
        break;
    case ListKeys::Edit:
        inSidebar ? refuse(tr("This works on items. Press l to go to them.")) : startEditing();
        break;
    case ListKeys::NewInside:
    case ListKeys::Rename:
    case ListKeys::Move:
    case ListKeys::Favourite:
    case ListKeys::Delete:
    case ListKeys::Undo:
        refuse(tr("Editing is not available yet."));
        break;
    case ListKeys::Sync:
        sync();
        break;
    case ListKeys::Lock:
        m_session->lock();
        break;
    case ListKeys::ToggleTerminal:
        m_settings->setTerminal(!m_settings->terminal());
        say(m_settings->terminal() ? tr("The terminal is on.") : tr("The terminal is off."));
        break;
    case ListKeys::ToggleEffects:
        m_settings->setEffects(!m_settings->effects());
        say(m_settings->effects() ? tr("Effects are on.") : tr("Effects are off."));
        m_terminal.effectsTurned(m_settings->effects());
        break;
    case ListKeys::Help:
        help(true);
        break;
    case ListKeys::Cancel:
        cancel();
        break;
    }
}

void Browser::moveBy(int rows) {
    const int from = m_pane == ListKeys::Sidebar ? m_placeRow : m_pane == ListKeys::Items ? m_itemRow : m_fieldRow;
    moveTo(qMax(0, from + rows));
}

void Browser::moveTo(int row) {
    if (m_pane == ListKeys::Items) {
        selectItem(row);
        return;
    }
    RowModel *const model = m_pane == ListKeys::Sidebar ? places() : item()->rows();
    row = qMin(row, model->rowCount() - 1);
    if (row < 0)
        return;
    const QString key = model->keys().at(row);
    if (m_pane == ListKeys::Sidebar) {
        m_leftInFolders = false;
        const Filter filter = filterOf(row);
        if (filter == m_vault.filter()) {
            m_placeRow = row;
            m_placeKey = key;
        } else {
            showPlace(key, filter);
            m_terminal.placeReached();
        }
    } else {
        m_fieldRow = row;
        m_fieldKey = key;
    }
    emit changed();
    emit moved(m_pane);
}

void Browser::selectItem(int row) {
    row = qMin(row, items()->rowCount() - 1);
    if (row < 0)
        return;
    const QString id = items()->keys().at(row);
    if (id != item()->id())
        m_fieldKey.clear();
    m_itemRow = row;
    m_actions.open(id);
    if (!m_searching) // or it only is the first that was found so far
        m_terminal.reached(id);
    emit changed();
    emit moved(ListKeys::Items);
}

void Browser::nextHit(int count) {
    const bool inSidebar = m_pane == ListKeys::Sidebar;
    if ((inSidebar ? m_folderSearch : m_search).isEmpty()) {
        refuse(tr("Search first, with /."));
        return;
    }
    QStringList hits = inSidebar ? places()->keys() : items()->keys();
    if (inSidebar)
        hits.removeIf([this](const QString &key) { return !m_vault.foundFolder(key); });
    const int all = int(hits.size());
    if (all == 0) {
        if (!inSidebar)
            refuseEmpty();
        return;
    }
    const int from = int(hits.indexOf(inSidebar ? m_placeKey : item()->id()));
    // From the parent of what was found, on to the first.
    const int to = (((from < 0 && count > 0 ? -1 : qMax(0, from)) + count % all) % all + all) % all;
    if (inSidebar)
        moveTo(places()->rowOf(hits[to]));
    else
        selectItem(to);
}

// Esc with no command begun.
void Browser::cancel() {
    if (m_pane == ListKeys::Details) {
        setPane(ListKeys::Items);
    } else if (m_pane == ListKeys::Items && !m_search.isEmpty()) {
        m_wholeVault = false;
        m_search.clear();
        m_vault.setSearch({});
        emit moved(ListKeys::Items);
    } else if (m_pane == ListKeys::Sidebar && !m_folderSearch.isEmpty()) {
        m_folderSearch.clear();
        m_vault.setFolderSearch({});
        cursorToOpenPlace();
        emit moved(ListKeys::Sidebar);
    } else if (m_pane == ListKeys::Sidebar) {
        setPane(ListKeys::Items);
    }
}

// The only way another place is opened, by key or by mouse: the cursor and the
// list go there together, or neither does.
void Browser::showPlace(const QString &cursor, const Filter &filter) {
    m_placeKey = cursor;
    m_actions.open({});
    m_itemRow = 0;
    if (filter == m_vault.filter())
        refresh();
    else
        m_vault.setFilter(filter);
    emit moved(ListKeys::Items);
}

Filter Browser::filterOf(int row) {
    return places()->index(row).data(places()->roleNames().key("filter")).value<Filter>();
}

// Enter: on to the items, which are listed already.
void Browser::enterPlace() {
    leaveInFolders(false);
    if (m_pane == ListKeys::Sidebar) {
        say(itemsNote());
        m_saidEmpty = true;
    }
}

// On to the items, if there are any. With `stay` the keyboard stays with the
// folders, unless they cover what is open.
void Browser::leaveInFolders(bool stay) {
    const bool left = m_foldersBeside && (stay || items()->rowCount() == 0);
    setPane(left ? ListKeys::Sidebar : ListKeys::Items);
    m_leftInFolders = left;
}

void Browser::cursorToOpenPlace() {
    m_placeKey = rowKey(m_vault.filter());
    m_placeRow = places()->rowOf(m_placeKey);
}

// The first folder that was found, not its parent above it.
QString Browser::foundPlace() const {
    const QStringList keys = m_vault.sidebar()->keys();
    const auto hit = std::find_if(keys.begin(), keys.end(), [this](const QString &key) {
        return m_vault.foundFolder(key);
    });
    return hit == keys.end() ? QString() : *hit;
}

void Browser::setPane(int pane) {
    m_touched = true;
    m_leftInFolders = false;
    interrupt();
    m_actions.closeText();
    leaveSearch();
    if (pane == ListKeys::Sidebar && m_pane != ListKeys::Sidebar)
        cursorToOpenPlace();
    if (pane == ListKeys::Details && !item()->item())
        pane = ListKeys::Items;
    m_pane = pane;
    if (pane == ListKeys::Details)
        m_terminal.reached(item()->id());
    emit changed();
    emit moved(pane);
}

// The mouse

void Browser::clicked() {
    m_touched = true;
    interrupt();
}

void Browser::goTo(int pane) {
    if (waitsForForm([this, pane] { goTo(pane); }))
        return;
    say({});
    setPane(qBound(0, pane, 2));
}

void Browser::clickPlace(int row) {
    // A sync may move the rows while it waits.
    if (waitsForForm([this, key = places()->keys().value(row)] {
            const int now = places()->rowOf(key);
            now < 0 ? refuse(tr("The folder is no longer in this list.")) : clickPlace(now);
        }))
        return;
    goTo(ListKeys::Sidebar);
    row = qMin(qMax(0, row), places()->rowCount() - 1);
    if (row < 0)
        return;
    const QString key = places()->keys().at(row);
    Filter next = filterOf(row);
    if (next.type) { // narrows what is open, or no longer does
        const int type = next.type;
        next = m_vault.filter();
        next.type = next.type == type ? 0 : type;
    }
    showPlace(next.type ? key : rowKey(next), next);
    m_terminal.placeOpened();
    leaveInFolders(true);
}

void Browser::clickItem(int row) {
    if (waitsForForm([this, id = items()->keys().value(row)] {
            const int now = items()->rowOf(id);
            now < 0 ? refuse(tr("The item is no longer in this list.")) : clickItem(now);
        }))
        return;
    goTo(ListKeys::Items);
    selectItem(qMax(0, row));
}

void Browser::clickField(int row) {
    goTo(ListKeys::Details);
    if (m_pane == ListKeys::Details)
        moveTo(qMax(0, row));
}

void Browser::reachField(int row) {
    const QString key = item()->rows()->keys().value(row);
    if (key.isEmpty())
        return;
    m_fieldRow = row;
    m_fieldKey = key;
    emit changed();
}

void Browser::openText(int row) {
    clickField(row);
    enterText({});
}

void Browser::copyRow(int row) {
    clickField(row);
    copyHere();
}

void Browser::openSite(int row) {
    clickField(row);
    m_actions.openWebsite(fieldHere(), false);
}

// After the item's fields changed too.
void Browser::updateFields() {
    const QStringList keys = item()->rows()->keys();
    m_fieldRow = int(keys.indexOf(m_fieldKey));
    if (m_fieldRow < 0) {
        m_fieldRow = keys.isEmpty() ? -1 : 0;
        m_fieldKey = keys.value(0);
    }
    if (!item()->item() && m_pane == ListKeys::Details && !m_editor.isOpen())
        m_pane = ListKeys::Items;
    emit changed();
}

void Browser::help(bool shown) {
    interrupt();
    m_helping = shown;
    emit changed();
}

// Searching

void Browser::startSearch(int pane, bool wholeVault) {
    if ((m_searching && m_pane == pane)
        || waitsForForm([this, pane, wholeVault] { startSearch(pane, wholeVault); }))
        return;
    if (m_saidEmpty)
        say({});
    setPane(pane);
    m_searching = true;
    if (pane == ListKeys::Items && wholeVault != m_wholeVault) {
        m_wholeVault = wholeVault;
        m_vault.setSearch(m_search, wholeVault);
    }
    emit changed();
}

void Browser::setSearch(int pane, const QString &text) {
    if (m_session->state() != Session::Unlocked)
        return;
    if (pane == ListKeys::Sidebar) {
        if (text == m_folderSearch)
            return;
        m_folderSearch = text;
        m_vault.setFolderSearch(text);
        m_placeKey = text.isEmpty() ? rowKey(m_vault.filter()) : foundPlace();
        refresh();
    } else {
        if (text == m_search)
            return;
        m_search = text;
        m_vault.setSearch(text, m_wholeVault);
        selectItem(0);
    }
    emit changed();
    emit moved(pane);
}

void Browser::endSearch() {
    const bool folders = m_searching && m_pane == ListKeys::Sidebar && !m_folderSearch.isEmpty();
    const QString found = folders ? m_placeKey : QString();
    leaveSearch();
    interrupt();
    if (!found.isEmpty())
        moveTo(places()->rowOf(found));
}

void Browser::leaveSearch() {
    if (!std::exchange(m_searching, false))
        return;
    if (m_pane == ListKeys::Items && !m_search.isEmpty()) {
        m_terminal.searched(items()->rowCount());
    } else if (m_pane == ListKeys::Sidebar && !m_folderSearch.isEmpty()) {
        const QStringList keys = places()->keys();
        m_terminal.searched(int(std::count_if(keys.begin(), keys.end(), [this](const QString &key) {
            return m_vault.foundFolder(key);
        })));
        cursorToOpenPlace(); // what was found is not open yet
    }
}

// Copying what the cursor is on

void Browser::copyHere() {
    if (m_pane == ListKeys::Details) {
        m_actions.copyField(m_fieldKey);
        return;
    }
    RowModel *const model = m_pane == ListKeys::Sidebar ? places() : items();
    const int row = m_pane == ListKeys::Sidebar ? m_placeRow : m_itemRow;
    if (row < 0)
        refuse(tr("There is nothing to copy."));
    else
        m_actions.copyName(model->index(row).data(model->roleNames().key("name")).toString(), m_pane,
                           model->keys().at(row));
}

void Browser::enterText(const QString &keys) {
    const QString key = m_fieldKey;
    m_actions.enterText(key, keys, [this, key] {
        return m_fieldKey == key && idle() && m_pane == ListKeys::Details;
    });
}

// The cursor's field, for what asks where it is; empty in the other panes.
QString Browser::fieldHere() const {
    return m_pane == ListKeys::Details ? m_fieldKey : QString();
}

// The form

void Browser::startEditing() {
    if (!m_settings->editingEnabled()) {
        refuse(tr("Editing is off."));
        return;
    }
    if (!item()->item()) {
        refuse(tr("There is nothing to edit."));
        return;
    }
    const auto refused = [this] {
        const QString why = item()->item() ? Editor::whyNot(*item()->item()) : tr("The item is no longer here.");
        if (!why.isEmpty())
            refuse(why);
        return !why.isEmpty();
    };
    if (refused())
        return;
    m_actions.afterPassword([this, refused, field = fieldHere()] {
        if (!refused()) // a sync may have changed it during the question
            m_editor.edit(*item()->item(), field);
    });
}

void Browser::startNew() {
    if (!m_settings->editingEnabled()) {
        refuse(tr("Editing is off."));
        return;
    }
    const Filter filter = m_vault.filter();
    m_editor.create(filter.type, filter.place == Filter::Folder ? filter.folderId : QString());
}

// It opened, in the details pane, or closed.
void Browser::showForm() {
    interrupt();
    if (m_editor.isOpen()) {
        m_paneBefore = m_pane;
        m_pane = ListKeys::Details;
    } else {
        m_pane = m_paneBefore == ListKeys::Details && !item()->item() ? int(ListKeys::Items) : m_paneBefore;
    }
    emit changed();
}

// Whether what is asked for has to wait for the form to close. It then runs
// by itself, or never if the person stays.
bool Browser::waitsForForm(std::function<void()> then) {
    if (!m_editor.isOpen())
        return false;
    m_editor.leave(std::move(then));
    return true;
}

bool Browser::mayClose() {
    if (!m_editor.dirty() && !m_editor.saving())
        return true;
    m_editor.leave([this] { emit closable(); });
    return false;
}

// From the sidebar, which has them in order and says how deep each is. While a
// folder search hides some, all are brought back for a moment that nobody sees.
QList<std::pair<QString, QString>> Browser::folderNames() {
    const QSignalBlocker vault(&m_vault), sidebar(places());
    m_vault.setFolderSearch({});
    QList<std::pair<QString, QString>> all;
    QStringList parents;
    const auto roles = places()->roleNames();
    for (int row = 0; row < places()->rowCount(); ++row) {
        const QModelIndex at = places()->index(row);
        const auto filter = at.data(roles.key("filter")).value<Filter>();
        if (filter.place != Filter::Folder)
            continue;
        parents.resize(at.data(roles.key("depth")).toInt());
        parents << at.data(roles.key("name")).toString();
        all.emplace_back(filter.folderId, parents.join('/'));
    }
    m_vault.setFolderSearch(m_folderSearch);
    return all;
}
