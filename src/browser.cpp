#include "browser.h"

#include <QQmlEngine>

#include <algorithm>

#include "vimfield.h"
#include "weblink.h"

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

// Good for one line of text, whatever a name in the vault holds.
QString oneLine(const QString &text) {
    constexpr int enough = 200;
    return VimField::shown(text.left(enough).simplified(), false);
}

} // namespace

Browser::Browser(VaultApi *api, Session *session, Settings *settings, QObject *parent)
    : QObject(parent), m_session(session), m_settings(settings), m_vault(api), m_item(api, &m_vault) {
    qmlRegisterType<VimField>("Coffer", 1, 0, "VimField");
    connect(&m_vault, &Vault::changed, this, &Browser::refresh);
    connect(&m_item, &OpenItem::changed, this, &Browser::updateText);
    connect(session, &Session::aboutToLock, this, &Browser::forget);
    // Session syncs by itself once, right after this.
    connect(session, &Session::stateChanged, this, [this] {
        if (m_session->state() != Session::Unlocked)
            return;
        m_firstSync = m_syncing = true;
        load();
    });
    connect(session, &Session::changed, this, [this] {
        if (!m_firstSync || m_session->state() != Session::Unlocked)
            return;
        m_firstSync = m_syncing = false;
        m_offline = m_session->offline();
        emit changed();
    });
    connect(session, &Session::synced, this, &Browser::load);
}

void Browser::forget() {
    ++m_epoch;
    m_loaded = m_loading = m_failed = false;
    m_firstSync = m_syncing = m_offline = false;
    m_keys.reset();
    closeText();
    m_asked = {};
    m_checking = m_helping = m_searching = m_wholeVault = m_refused = false;
    for (QString *text : {&m_search, &m_folderSearch, &m_fieldKey, &m_askMessage, &m_pending, &m_message, &m_secretCopied})
        text->clear();
    m_placeKey = "all";
    m_pane = ListKeys::Items;
    m_vault.clear();
    m_item.clear();
    VimText::clearRegister();
    m_clipboard.clearNow();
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
        m_loaded = m_loaded || ok;
        emit changed();
    });
}

void Browser::sync() {
    if (m_syncing) {
        say(tr("Syncing…"));
        return;
    }
    m_syncing = true;
    m_vault.sync([this, epoch = m_epoch](bool ok) {
        if (m_epoch != epoch)
            return;
        m_syncing = false;
        m_offline = !ok;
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
    if (m_folderSearch.isEmpty() && m_placeRow < 0) {
        m_placeKey = openPlace();
        m_placeRow = places()->rowOf(m_placeKey);
    }
    const int row = items()->rowOf(m_item.id());
    if (row >= 0) {
        m_itemRow = row;
        m_item.open(m_item.id());
    } else {
        // The one that has its place now.
        m_itemRow = qMin(qMax(0, m_itemRow), items()->rowCount() - 1);
        m_fieldKey.clear();
        m_item.open(items()->keys().value(m_itemRow));
    }
    emit changed();
}

// After the item's fields changed too.
void Browser::updateText() {
    const QStringList keys = m_item.rows()->keys();
    m_fieldRow = int(keys.indexOf(m_fieldKey));
    if (m_fieldRow < 0) {
        m_fieldRow = keys.isEmpty() ? -1 : 0;
        m_fieldKey = keys.value(0);
    }
    if (!m_item.item() && m_pane == ListKeys::Details)
        m_pane = ListKeys::Items;
    if (!m_textKey.isEmpty()) {
        const auto field = m_item.field(m_textKey);
        if (!field) {
            closeText();
        } else if (m_text) {
            const QString text = OpenItem::isCode(*field) ? m_item.code() : field->value;
            // A code is gone for a moment when the next is due.
            if (text != m_text->text() && !(OpenItem::isCode(*field) && text.isEmpty()))
                m_text->open(text, OpenItem::hasLines(*field), true);
        }
    }
    emit changed();
}

// What is shown

bool Browser::idle() const {
    return !m_searching && !m_helping && !asking() && m_textKey.isEmpty() && m_pending.isEmpty();
}

QString Browser::openPlace() const {
    const Filter filter = m_vault.filter();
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

QString Browser::openType() const {
    const int type = m_vault.filter().type;
    return type ? QString("type:%1").arg(type) : QString();
}

QString Browser::heading() const {
    const Filter filter = m_vault.filter();
    const QString place = oneLine(m_vault.name({filter.place, filter.folderId, 0}));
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
    m_refused = false;
    emit changed();
}

void Browser::refuse(const QString &message) {
    m_message = message;
    m_refused = true;
    emit changed();
}

// Keys

void Browser::press(int key, int modifiers, const QString &text, bool repeated, int rows) {
    const auto held = Qt::KeyboardModifiers(modifiers);
    if (m_session->state() != Session::Unlocked || asking() || m_helping
        || (repeated && !onlyMoves(key, held & ~Qt::KeyboardModifiers(Qt::KeypadModifier), text)))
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
            openPlaceRow();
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
        copyKind(action);
        break;
    case ListKeys::Reveal:
        toggleSecrets();
        break;
    case ListKeys::Drawer:
        setPane(inSidebar ? ListKeys::Items : ListKeys::Sidebar);
        break;
    case ListKeys::OpenUrl:
        openWebsite(false);
        break;
    case ListKeys::OpenUrlAndCopy:
        openWebsite(true);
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
    case ListKeys::NewInside:
    case ListKeys::Edit:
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
        refuse(tr("The terminal is not available yet."));
        break;
    case ListKeys::ToggleEffects:
        m_settings->setEffects(!m_settings->effects());
        say(m_settings->effects() ? tr("Effects are on.") : tr("Effects are off."));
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
    RowModel *const model = m_pane == ListKeys::Sidebar ? places() : m_item.rows();
    row = qMin(row, model->rowCount() - 1);
    if (row < 0)
        return;
    const QString key = model->keys().at(row);
    if (m_pane == ListKeys::Sidebar) {
        m_placeRow = row;
        m_placeKey = key;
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
    if (id != m_item.id())
        m_fieldKey.clear();
    m_itemRow = row;
    m_item.open(id);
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
    if (all == 0)
        return;
    const int from = int(hits.indexOf(inSidebar ? m_placeKey : m_item.id()));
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
        if (m_placeKey.isEmpty())
            m_placeKey = openPlace();
        m_vault.setFolderSearch({});
        emit moved(ListKeys::Sidebar);
    } else if (m_pane == ListKeys::Sidebar) {
        setPane(ListKeys::Items);
    }
}

void Browser::openPlaceRow() {
    if (m_placeRow < 0)
        return;
    const auto filter = places()->index(m_placeRow).data(places()->roleNames().key("filter")).value<Filter>();
    Filter next = filter;
    if (filter.type) { // narrows what is open, or no longer does
        next = m_vault.filter();
        next.type = next.type == filter.type ? 0 : filter.type;
    }
    m_item.open({});
    m_itemRow = 0;
    if (next == m_vault.filter())
        refresh();
    else
        m_vault.setFilter(next);
    setPane(ListKeys::Items);
    emit moved(ListKeys::Items);
}

void Browser::setPane(int pane) {
    interrupt();
    closeText();
    m_searching = false;
    if (pane == ListKeys::Details && !m_item.item())
        pane = ListKeys::Items;
    m_pane = pane;
    emit changed();
    emit moved(pane);
}

// The mouse

void Browser::goTo(int pane) {
    say({});
    setPane(qBound(0, pane, 2));
}

void Browser::clickPlace(int row) {
    goTo(ListKeys::Sidebar);
    moveTo(qMax(0, row));
    openPlaceRow();
}

void Browser::clickItem(int row) {
    goTo(ListKeys::Items);
    selectItem(qMax(0, row));
}

void Browser::clickField(int row) {
    goTo(ListKeys::Details);
    if (m_pane == ListKeys::Details)
        moveTo(qMax(0, row));
}

void Browser::reachField(int row) {
    const QString key = m_item.rows()->keys().value(row);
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
    openWebsite(false);
}

void Browser::toggleSecrets() {
    const auto fields = m_item.fields();
    if (std::none_of(fields.begin(), fields.end(), OpenItem::isSecret)) {
        refuse(tr("Nothing is hidden here."));
        return;
    }
    if (m_item.revealed())
        m_item.reveal(false);
    else
        withPassword([this] { m_item.reveal(true); });
}

void Browser::help(bool shown) {
    interrupt();
    m_helping = shown;
    emit changed();
}

// Searching

void Browser::startSearch(int pane, bool wholeVault) {
    if (m_searching && m_pane == pane)
        return;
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
        // The first that was found, not its parent above it.
        if (!text.isEmpty()) {
            const QStringList keys = places()->keys();
            const auto hit = std::find_if(keys.begin(), keys.end(), [this](const QString &key) {
                return m_vault.foundFolder(key);
            });
            m_placeKey = hit == keys.end() ? QString() : *hit;
        } else if (m_placeKey.isEmpty()) {
            m_placeKey = openPlace();
        }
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
    m_searching = false;
    interrupt();
}

// The text of a field

void Browser::enterText(const QString &keys) {
    const auto field = m_item.field(m_fieldKey);
    if (!field)
        return;
    if (!OpenItem::isSecret(*field)) {
        showText(field->key, keys);
        return;
    }
    withPassword([this, key = field->key, code = OpenItem::isCode(*field), keys] {
        if (!code || !m_item.code().isEmpty()) {
            showText(key, keys);
            return;
        }
        // There is no text to enter before the code is here.
        say(tr("Asking bw for the code…"));
        m_item.requestCode([this, key, keys, id = m_item.id()](const QString &text) {
            if (m_item.id() != id || m_item.needsPassword() || m_fieldKey != key || !idle()
                || m_pane != ListKeys::Details)
                return;
            if (text.isEmpty()) {
                refuse(tr("bw gave no one-time code for this item."));
                return;
            }
            say({});
            m_item.takeCode(text);
            showText(key, keys);
        });
    });
}

// QML makes a VimField where `textKey` says, which comes back to attach().
void Browser::showText(const QString &key, const QString &keys) {
    interrupt();
    m_item.peek(key);
    m_textKeys = keys;
    m_textKey = key;
    emit changed();
}

void Browser::attach(VimField *text) {
    const auto field = m_item.field(m_textKey);
    if (!field || !text)
        return;
    m_text = text;
    text->open(OpenItem::isCode(*field) ? m_item.code() : field->value, OpenItem::hasLines(*field), true);
    text->press(std::exchange(m_textKeys, {}));
    connect(text, &VimField::yanked, this, &Browser::copyPart);
    connect(text, &VimField::leaving, this, &Browser::closeText);
    connect(text, &VimField::passwordWanted, this, [this] { copyKind(ListKeys::CopyPassword); });
}

// Back to the fields, or on to the one after or before.
void Browser::closeText(int towards) {
    if (m_textKey.isEmpty())
        return;
    if (m_text)
        m_text->close();
    m_text = nullptr;
    m_textKey.clear();
    m_textKeys.clear();
    m_item.peek({});
    if (towards)
        moveBy(towards);
    emit changed();
}

// Copying

QString Browser::passwordKey() const {
    const Item *const item = m_item.item();
    const QString key = !item ? QString() : item->type() == Item::Login ? "login.password"
                                          : item->type() == Item::Card  ? "card.number" : "";
    return m_item.field(key) ? key : QString();
}

void Browser::copyHere() {
    if (m_pane == ListKeys::Details) {
        copyField(m_fieldKey);
        return;
    }
    RowModel *const model = m_pane == ListKeys::Sidebar ? places() : items();
    const int row = m_pane == ListKeys::Sidebar ? m_placeRow : m_itemRow;
    if (row < 0)
        refuse(tr("There is nothing to copy."));
    else
        deliver(tr("Name"), model->index(row).data(model->roleNames().key("name")).toString(), false, m_pane,
                model->keys().at(row));
}

void Browser::copyKind(ListKeys::Action what) {
    if (!m_item.item()) {
        refuse(tr("There is nothing to copy."));
        return;
    }
    const auto copyIfThere = [this](const QString &key, const QString &otherwise) {
        if (m_item.field(key))
            copyField(key);
        else
            refuse(otherwise);
    };
    switch (what) {
    case ListKeys::CopyUser:
        copyIfThere(m_item.item()->type() == Item::Identity ? "identity.username" : "login.username",
                    tr("This item has no username."));
        break;
    case ListKeys::CopyCode:
        copyIfThere("login.totp", tr("This item has no one-time code."));
        break;
    case ListKeys::CopyNotes:
        copyIfThere("notes", tr("This item has no notes."));
        break;
    default:
        copyIfThere(passwordKey(), tr("This item has no password."));
    }
}

void Browser::copyField(const QString &key) {
    const auto field = m_item.field(key);
    if (!field)
        return;
    if (!OpenItem::isSecret(*field)) {
        deliver(field->label, field->value, false, ListKeys::Details, key);
        return;
    }
    withPassword([this, field = *field] {
        if (!OpenItem::isCode(field)) {
            deliver(field.label, field.value, true, ListKeys::Details, field.key);
            return;
        }
        say(tr("Asking bw for the code…"));
        m_item.requestCode([this, field, copies = ++m_copies](const QString &code) {
            if (m_copies != copies)
                return;
            if (code.isEmpty())
                refuse(tr("bw gave no one-time code for this item."));
            else
                deliver(field.label, code, true, ListKeys::Details, field.key);
        });
    });
}

void Browser::copyPart(const QString &text) {
    const auto field = m_item.field(m_textKey);
    if (!field)
        return;
    const bool whole = m_text && text == m_text->text();
    deliver(whole ? field->label : tr("Part of %1").arg(field->label), text, OpenItem::isSecret(*field),
            ListKeys::Details, {}); // the text flashes by itself
}

void Browser::deliver(const QString &name, const QString &text, bool secret, int pane, const QString &key) {
    ++m_copies;
    if (text.isEmpty()) {
        refuse(tr("There is nothing to copy."));
        return;
    }
    if (secret) {
        m_secretCopied = oneLine(name);
        m_clipboard.copySecret(text);
    } else {
        m_clipboard.copyPlain(text);
    }
    say(tr("%1 copied").arg(oneLine(name)));
    if (!key.isEmpty())
        emit copied(pane, key);
}

// Websites

// Where gx leads now. If nowhere it says why, and the address is empty.
QUrl Browser::website() {
    const QString notHttp = tr("Only http and https addresses can be opened.");
    const auto here = m_item.field(m_fieldKey);
    if (m_pane == ListKeys::Details && here && here->key.startsWith("login.uris.")) {
        const QUrl url = here->url ? webAddress(here->value) : QUrl();
        if (url.isEmpty())
            refuse(here->url ? notHttp : tr("This is a rule that matches addresses, not an address to open."));
        return url;
    }
    bool any = false;
    for (const Item::Field &field : m_item.fields()) {
        if (!field.key.startsWith("login.uris."))
            continue;
        any = true;
        const QUrl url = field.url ? webAddress(field.value) : QUrl();
        if (!url.isEmpty())
            return url;
    }
    refuse(any ? notHttp : tr("This item has no website."));
    return {};
}

void Browser::openWebsite(bool copyPassword) {
    const QUrl url = website();
    if (url.isEmpty())
        return;
    const auto start = [this, url] { return m_opener && m_opener(url); };
    const QString failed = tr("The browser could not be started.");
    if (!copyPassword) {
        if (start())
            say(tr("Opening the website."));
        else
            refuse(failed);
        return;
    }
    withPassword([this, start, failed] {
        // First, as the clipboard is only ours while the window has the keyboard.
        const QString key = passwordKey();
        if (!key.isEmpty())
            copyField(key);
        if (!start())
            refuse(failed);
        else
            say(key.isEmpty() ? tr("This item has no password. Opening the website.")
                              : tr("Password copied, opening the website"));
    });
}

// The master password, for an item that wants it again

// Does it at once, or after the question if the item asks one.
void Browser::withPassword(std::function<void()> then) {
    if (!m_item.needsPassword()) {
        then();
        return;
    }
    interrupt();
    ++m_question;
    m_checking = false;
    m_askMessage.clear();
    m_asked = std::move(then);
    emit changed();
}

void Browser::answer(const QString &password) {
    if (!asking() || m_checking || password.isEmpty())
        return;
    m_checking = true;
    m_askMessage.clear();
    emit changed();
    m_session->checkPassword(password, [self = QPointer<Browser>(this), question = m_question,
                                        id = m_item.id()](bool right) {
        if (!self || self->m_question != question || !self->asking())
            return;
        self->m_checking = false;
        if (self->m_item.id() != id) { // a sync took it away
            self->cancelAsking();
        } else if (right) {
            self->m_item.permit();
            const auto then = std::exchange(self->m_asked, {});
            then();
        } else {
            self->m_askMessage = tr("Wrong master password.");
        }
        emit self->changed();
    });
}

void Browser::cancelAsking() {
    ++m_question;
    m_asked = {};
    m_checking = false;
    m_askMessage.clear();
    emit changed();
}
