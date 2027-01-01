#include "browser.h"

#include <QJsonDocument>
#include <QQmlEngine>

#include <algorithm>
#include <utility>

#include "vaultchanges.h"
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

// Those that change the vault.
bool isEditing(ListKeys::Action action) {
    switch (action) {
    case ListKeys::New:
    case ListKeys::NewInside:
    case ListKeys::Edit:
    case ListKeys::Rename:
    case ListKeys::Move:
    case ListKeys::Favourite:
    case ListKeys::Delete:
    case ListKeys::Undo:
    case ListKeys::Restore:
    case ListKeys::DeleteForever:
        return true;
    default:
        return false;
    }
}

} // namespace

Browser::Browser(VaultApi *api, Session *session, Settings *settings, QObject *parent)
    : QObject(parent), m_session(session), m_settings(settings), m_vault(api), m_terminal(&m_vault),
      m_actions(api, session, &m_vault, &m_terminal), m_editor(api),
      m_picker([this](const QString &search) { return m_vault.folders(search); },
               [this](const QString &name, auto done) { m_organiser.createFolder(name, done); }),
      m_settingsBox(settings, &m_questions), m_flow(&m_vault, &m_questions, &m_conflict),
      m_organiser(&m_vault, &m_terminal, &m_questions, &m_picker, &m_names) {
    qmlRegisterType<VimField>("Coffer", 1, 0, "VimField");
    m_hint.setSingleShot(true);
    m_hint.setInterval(1000); // as long as nvim waits for the next key
    connect(&m_hint, &QTimer::timeout, this, &Browser::offerKeys);
    connect(this, &Browser::changed, this, &Browser::watchPending);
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
    m_editor.setFolders([this] { return m_vault.folders(); });
    m_editor.setSaver([this](Draft *draft, EditFlow::Done done) { m_flow.save(draft, std::move(done)); });
    m_flow.setPasswordQuestion([this](const QString &id, auto answered) { m_actions.askPassword(id, std::move(answered)); });
    m_editor.setFolderPicker([this](const QString &heading, const QString &current, auto chosen) {
        m_picker.ask({heading, current, std::move(chosen)});
    });
    connect(&m_editor, &Editor::changed, this, &Browser::changed);
    connect(&m_editor, &Editor::openChanged, this, &Browser::showForm);
    connect(&m_editor, &Editor::copying, &m_actions, &ItemActions::copyFromForm);
    connect(&m_editor, &Editor::said, this, [this](const QString &message, bool refused) {
        refused ? refuse(message) : say(message);
    });
    const auto tell = [this](const QString &message, bool refused) { refused ? refuse(message) : say(message); };
    connect(&m_questions, &ChoiceBox::changed, this, &Browser::changed);
    connect(&m_conflict, &Conflict::changed, this, &Browser::changed);
    connect(&m_names, &NameBox::changed, this, &Browser::changed);
    connect(&m_picker, &FolderPicker::changed, this, &Browser::changed);
    connect(&m_picker, &FolderPicker::ended, this, &Browser::refuse);
    connect(&m_picker, &FolderPicker::failed, this, [this](const QString &message) {
        refuse(message);
        m_failure = message;
    });
    connect(&m_settingsBox, &SettingsBox::changed, this, &Browser::changed);
    connect(&m_settingsBox, &SettingsBox::effectsTurned, &m_terminal, &TerminalLog::effectsTurned);
    connect(settings, &Settings::changed, this, &Browser::changed);
    connect(&m_flow, &EditFlow::changed, this, &Browser::changed);
    connect(&m_flow, &EditFlow::said, this, tell);
    connect(&m_flow, &EditFlow::ready, this, &Browser::openForm);
    connect(&m_flow, &EditFlow::saved, this, &Browser::showSaved);
    connect(&m_organiser, &Organiser::changed, this, [this] {
        emit changed();
        closeWhenDone();
    });
    connect(&m_organiser, &Organiser::said, this, tell);
    connect(&m_organiser, &Organiser::failed, this, [this](const QString &message) {
        m_failure = message;
        m_closing = false; // so that somebody sees it
    });
    connect(&m_organiser, &Organiser::worked, this, [this] { m_failure.clear(); });
    connect(&m_organiser, &Organiser::itemBack, this, [this](const QString &id) {
        if (items()->rowOf(id) >= 0 && untouched())
            showItem(id);
    });
    connect(&m_organiser, &Organiser::folderMade, this, [this](const QString &id) {
        if (untouched())
            showFolder(id);
    });
    connect(&m_organiser, &Organiser::folderRenamed, this, [this](const QString &id) {
        // It keeps its row, unless it was searched for by the old name.
        if (places()->rowOf("folder:" + id) < 0 && m_vault.filter().folderId == id && untouched())
            showFolder(id);
    });
    connect(&m_organiser, &Organiser::folderGone, this, &Browser::leaveFolder);
    connect(clipboard(), &Clipboard::secondsLeftChanged, this, [this] {
        if (clipboard()->secondsLeft() == 0)
            m_terminal.clipboardCleared();
    });
    session->setPasswordUse([this](const QString &password) { m_sealed.makeKeys(password); });
    connect(&m_sealed, &SealedDraft::made, this, &Browser::bringBack);
    connect(session, &Session::accountTold, this, &Browser::bringBack);
    connect(session, &Session::aboutToLock, this, &Browser::lock);
    connect(session, &Session::stateChanged, this, &Browser::followSession);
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
        m_vault.setOffline(m_session->offline());
        m_terminal.syncEnded(!m_session->offline());
        emit changed();
    });
    connect(session, &Session::synced, this, &Browser::load);
}

// A draft over a lock

void Browser::lock() {
    keepDraft(); // while it is still there, and the key too
    m_sealed.dropKeys();
    clear();
}

// Nothing to keep if nothing was changed. One that still waits from the lock
// before goes on waiting: then no form is open.
void Browser::keepDraft() {
    if (!m_editor.isOpen())
        return;
    // A save ends here, and says whether anything of it was sent.
    m_organiser.forget();
    m_vault.changes()->clear();
    const QJsonObject form = m_editor.store();
    const QJsonValue doubt = m_flow.doubt(m_editor.draft());
    if (!m_editor.dirty() && doubt.isNull())
        return;
    QByteArray plain = QJsonDocument(QJsonObject{{"form", form}, {"doubt", doubt}}).toJson(QJsonDocument::Compact);
    m_draftLost = !m_sealed.seal(plain, m_session->account());
}

void Browser::followSession() {
    const Session::State state = m_session->state(), before = std::exchange(m_sessionWas, state);
    if (state == Session::Unlocked || before == Session::LoggedOut)
        m_draftLost = false; // it was said, and the next account may be another
    if (state == Session::Unlocking || state == Session::Unlocked)
        return;
    m_sealed.dropKeys(); // the password was wrong, or the vault is locked
    if (state == Session::LoggedOut) {
        m_draftLost = m_sealed.waiting() && !m_session->logOutAsked();
        m_sealed.drop();
        m_questions.dismiss();
    }
    emit changed();
}

// Whether an unlock has settled what becomes of a draft: the keys were made or
// not, and `bw` said whose vault this is or didn't.
bool Browser::canTell() const {
    return m_session->state() == Session::Unlocked && m_sealed.ready() && !m_session->askingAccount();
}

// What stands in the way of a draft since then; empty if nothing does.
QString Browser::draftProblem() const {
    if (!canTell() || (m_sealed.canSeal() && !m_session->account().isEmpty() && (!m_sealed.waiting() || m_sealed.canOpen())))
        return {};
    if (m_sealed.waiting())
        return tr("Your unsaved changes are still kept, but can't be brought back now. Lock and unlock to try again.");
    return m_vault.changes()->editingEnabled()
               ? tr("Unsaved changes would be lost at a lock now. Lock and unlock before you edit anything.") : QString();
}

// Once the vault was read, or could not be, and the next lock could keep it
// again.
void Browser::bringBack() {
    if (!canTell() || !(m_loaded || m_failed))
        return;
    // The password alone says nothing: another account can have the same.
    if (m_sealed.waiting() && !m_session->account().isEmpty() && !m_sealed.belongsTo(m_session->account())) {
        m_sealed.drop();
        m_questions.dismiss();
        m_failure = tr("The unsaved changes were made in another account or server, so they are lost.");
        refuse(m_failure);
        return;
    }
    if (const QString why = draftProblem(); !why.isEmpty()) {
        if (!std::exchange(m_problemSaid, true))
            refuse(why);
        return;
    }
    if (!m_sealed.waiting())
        return;
    std::optional<QByteArray> plain = m_sealed.open(m_session->account());
    const QJsonObject kept = QJsonDocument::fromJson(plain.value_or(QByteArray())).object();
    if (plain)
        SealedDraft::wipe(*plain);
    m_questions.dismiss(); // whether to close all the same
    m_actions.closeText();
    interrupt();
    const QJsonObject form = kept.value("form").toObject();
    if (const QString id = form["draft"]["original"]["id"].toString(); items()->rowOf(id) >= 0)
        showItem(id);
    Draft *const draft = m_editor.restore(form);
    if (!draft) {
        m_failure = tr("The unsaved changes could not be brought back.");
        refuse(m_failure);
        return;
    }
    m_touched = true; // the keyboard stays in the form
    m_flow.setDoubt(draft, kept.value("doubt"));
    if (kept.value("doubt").isObject())
        m_editor.setProblem(tr("The last save may or may not have arrived. Saving again first looks whether it did."));
    say(tr("Your unsaved changes are back."));
}

// For that moment nothing else is begun: the form would come over it, and take
// the keys that were meant for it.
bool Browser::waitsForDraft() {
    if (!m_sealed.waiting() || !draftProblem().isEmpty())
        return false;
    say(tr("Your unsaved changes are coming back. Wait a moment."));
    return true;
}

// One form at a time, also if the other can't come back before the next unlock:
// this one's draft would take its place at a lock.
bool Browser::formIsKept() {
    if (!m_sealed.waiting())
        return false;
    refuse(tr("Your unsaved changes are still kept. Lock and unlock to bring them back before you edit anything else."));
    return true;
}

QString Browser::keptNote() const {
    if (m_sealed.waiting())
        return tr("Unsaved changes are kept.");
    return m_draftLost ? tr("Unsaved changes were lost.") : QString();
}

void Browser::forget() {
    m_sealed.drop();
    m_sealed.dropKeys();
    m_draftLost = false;
    clear();
}

void Browser::clear() {
    ++m_epoch;
    m_loaded = m_loading = m_failed = m_problemSaid = false;
    m_firstSync = m_syncing = m_closing = false;
    m_keys.reset();
    m_flow.forget(); // before what would answer it
    m_organiser.forget();
    m_questions.dismiss();
    closePanels();
    m_editor.forget();
    m_actions.forget();
    m_helping = m_searching = m_wholeVault = m_refused = false;
    for (QString *text : {&m_search, &m_folderSearch, &m_fieldKey, &m_pending, &m_message, &m_failure, &m_folderAfter})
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
        bringBack();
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
        m_terminal.syncEnded(ok);
        if (ok) {
            m_loaded = true;
            m_failed = false;
            m_failure.clear(); // what is here now is so
            say(tr("Synced."));
        } else {
            load(); // what bw has here, and to tell which of the two failed
        }
        emit changed();
    });
    emit changed();
}

QString Browser::problem() const {
    if (!m_failure.isEmpty())
        return m_failure;
    if (m_vault.loginEnded())
        return m_vault.loginNote();
    if (m_failed)
        return tr("The vault could not be read. Press gs to try again.");
    QStringList problems{draftProblem()};
    if (m_vault.offline())
        problems << tr("Syncing failed, so this may be out of date. Press gs to try again.") << m_vault.loginNote();
    problems.removeAll(QString());
    return problems.join(' ');
}

// The vault's contents or what is shown of them changed: finds the cursors'
// rows again.
void Browser::refresh() {
    if (m_failed && !m_loaded && m_vault.loaded()) { // read by a save, once it could be
        m_loaded = true;
        m_failed = false;
        m_terminal.vaultRead();
    }
    m_editor.updateFolders();
    const QString place = m_placeKey, open = item()->id();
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
    // Half a command was meant for what is no longer there.
    if ((!open.isEmpty() && item()->id() != open) || m_placeKey != place) {
        m_keys.reset();
        m_pending.clear();
    }
    if (m_saidEmpty && items()->rowCount() > 0)
        say({});
    m_picker.refresh();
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
    return !m_searching && !m_helping && !asking() && textKey().isEmpty() && m_pending.isEmpty() && !m_editor.busy()
           && !panelOpen();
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
        return tr("The vault is empty.") + howToAdd();
    if (filter.type == 0 && filter.place == Filter::Folder)
        return tr("This folder is empty.") + howToAdd();
    if (filter.type == 0 && filter.place == Filter::Trash)
        return tr("The trash is empty.");
    const bool addable = filter.place == Filter::All || filter.place == Filter::Folder || filter.place == Filter::NoFolder;
    return tr("No items here.") + (addable ? howToAdd() : QString());
}

// For an empty list, with the keys that work from where the keyboard is.
QString Browser::howToAdd() const {
    if (!m_settings->editingEnabled())
        return ' ' + tr("To add an item, turn editing on in the settings: press g, for them.");
    if (m_vault.offline() || !Item::canMake(m_vault.filter().type))
        return {};
    return ' ' + (m_pane == ListKeys::Sidebar ? tr("Press l and then o to add an item.") : tr("Press o to add an item."));
}

QString Browser::doing() const {
    if (m_flow.reading())
        return tr("Reading the item…");
    return m_organiser.running() || (m_editor.saving() && !m_flow.asking()) ? tr("Saving…") : QString();
}

bool Browser::canEdit() {
    return item()->item() && m_vault.changes()->refusal(VaultChanges::Edit, item()->id()).isEmpty();
}

bool Browser::canMake() {
    const int type = m_vault.filter().type;
    return m_vault.changes()->refusal().isEmpty() && Item::canMake(type);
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
    if (m_session->state() != Session::Unlocked || asking() || m_helping || m_editor.busy() || panelOpen())
        return;
    const bool inTrash = m_vault.filter().place == Filter::Trash;
    const auto [action, count] = m_keys.press(ListKeys::Pane(m_pane), inTrash, key, held, text);
    if (m_flow.reading()) { // the rest is meant for the form, which isn't there yet
        m_keys.reset();
        if (action == ListKeys::Cancel) {
            m_flow.giveUp();
            say(tr("The item was not opened."));
        } else if (action == ListKeys::Lock) {
            act(action, count, rows);
        }
        return;
    }
    ++m_moves;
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

// Starts waiting for the next key of a command, or stops.
void Browser::watchPending() {
    const QString now = pending();
    if (now == m_hinting)
        return;
    m_hinting = now;
    m_hint.stop();
    if (!now.isEmpty())
        m_hint.start();
    if (!m_pendingHelp.isEmpty()) {
        m_pendingHelp.clear();
        emit changed();
    }
}

// The next key is long in coming: says which there are.
void Browser::offerKeys() {
    if (pending().isEmpty())
        return;
    const bool inTrash = m_vault.filter().place == Filter::Trash;
    QList<std::pair<QString, QString>> all;
    QStringList words;
    for (const auto &[keys, action] : m_editor.isOpen() ? m_editor.options() : m_keys.options(ListKeys::Pane(m_pane), inTrash)) {
        const QString what = whatItDoes(action);
        if (what.isEmpty() || (action == ListKeys::Delete && inTrash && m_pane != ListKeys::Sidebar))
            continue;
        all << std::pair(keys, what);
        words << (keys + "  " + what).replace(u' ', QChar(QChar::Nbsp)); // a line ends between two
    }
    m_terminal.offered(pending(), all);
    m_pendingHelp = words.join("    ");
    emit changed();
}

// In two or three words: there may be little room. Empty for what no command
// of several keys does here.
QString Browser::whatItDoes(ListKeys::Action action) const {
    const bool inForm = m_editor.isOpen();
    const bool inSidebar = m_pane == ListKeys::Sidebar;
    switch (action) {
    case ListKeys::Top: return tr("to the top");
    case ListKeys::Reveal: return tr("show or hide");
    case ListKeys::Delete:
        return inForm ? tr("remove this") : inSidebar ? tr("delete the folder") : tr("move to the trash");
    default: break;
    }
    if (inForm)
        return {};
    switch (action) {
    case ListKeys::SearchAll: return tr("search all");
    case ListKeys::Copy: return m_pane == ListKeys::Details ? tr("copy this field") : tr("copy this name");
    case ListKeys::CopyPassword: return tr("copy the password");
    case ListKeys::CopyUser: return tr("copy the username");
    case ListKeys::CopyCode: return tr("copy the code");
    case ListKeys::CopyNotes: return tr("copy the notes");
    case ListKeys::Drawer: return inSidebar ? tr("back to the items") : tr("to the folders");
    case ListKeys::OpenUrl: return tr("open website");
    case ListKeys::OpenUrlAndCopy: return tr("site + password");
    case ListKeys::Rename: return tr("rename the folder");
    case ListKeys::Sync: return tr("sync");
    case ListKeys::Settings: return tr("settings");
    default: return {};
    }
}

void Browser::interrupt() {
    m_keys.reset();
    m_pending.clear();
    emit changed();
}

void Browser::act(ListKeys::Action action, int count, int rows) {
    if (action != ListKeys::Lock && waitsForDraft())
        return;
    const bool inSidebar = m_pane == ListKeys::Sidebar;
    const int half = qMax(1, rows / 2) * count;
    if (!m_organiser.running()) // or it would be taken for that one
        m_begun = m_moves;
    if (isEditing(action) && !m_settings->editingEnabled()) {
        refuse(tr("Editing is off. Press g, for the settings, where you can turn it on."));
        return;
    }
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
    case ListKeys::New:
        inSidebar ? changeFolder(action) : startNew();
        break;
    case ListKeys::NewInside:
    case ListKeys::Rename:
        changeFolder(action);
        break;
    case ListKeys::Delete:
        inSidebar ? changeFolder(action) : changeItem(action);
        break;
    case ListKeys::Edit:
    case ListKeys::Move:
    case ListKeys::Favourite:
    case ListKeys::Restore:
    case ListKeys::DeleteForever:
        inSidebar ? refuse(tr("This works on items. Press l to go to them.")) : changeItem(action);
        break;
    case ListKeys::Undo:
        m_organiser.undoTrash();
        break;
    case ListKeys::Settings:
        openSettings();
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
    m_failure.clear(); // it was seen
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
    ++m_moves;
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
    ++m_moves;
    if (m_flow.reading())
        m_flow.giveUp();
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
    toField(row);
}

// False if the keyboard did not get there: then nothing may be done to what is
// under it.
bool Browser::toField(int row) {
    if (waitsForForm([this] { goTo(ListKeys::Details); }))
        return false;
    goTo(ListKeys::Details);
    if (m_pane != ListKeys::Details)
        return false;
    moveTo(qMax(0, row));
    return true;
}

void Browser::toggleSecrets() {
    if (!waitsForDraft())
        m_actions.toggleSecrets();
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
    if (toField(row))
        enterText({});
}

void Browser::copyRow(int row) {
    if (toField(row))
        copyHere();
}

void Browser::openSite(int row) {
    if (toField(row))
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
    if (shown && waitsForDraft())
        return;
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
    if (formIsKept())
        return;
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
            m_flow.open(item()->id(), field);
    });
}

void Browser::startNew() {
    if (formIsKept())
        return;
    if (const QString why = m_vault.changes()->refusal(); !why.isEmpty()) {
        refuse(why);
        return;
    }
    const Filter filter = m_vault.filter();
    m_editor.create(filter.type, filter.place == Filter::Folder ? filter.folderId : QString());
}

void Browser::editItem() {
    goTo(ListKeys::Details);
    if (!m_editor.isOpen() && m_pane == ListKeys::Details)
        act(ListKeys::Edit, 1, 0);
}

void Browser::newItem() {
    if (waitsForForm([this] { newItem(); }))
        return;
    goTo(ListKeys::Items);
    act(ListKeys::New, 1, 0);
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

// The item was read again, and may be edited.
void Browser::openForm(std::shared_ptr<Draft> draft, const QString &field) {
    const QString id = Item(draft->toJson()).id();
    if (panelOpen() || m_helping || asking() || m_editor.busy())
        return; // somebody went on to something else
    if (!mayTouch(id)) // it asks for the password since
        refuse(tr("The item was changed. Try again."));
    else
        m_editor.edit(std::move(draft), field);
}

void Browser::showSaved(const QString &id, bool isNew) {
    m_terminal.itemSaved(id);
    if (isNew)
        showItem(id);
}

// Whether what is asked for has to wait for the form to close. It then runs
// by itself, or never if the person stays.
bool Browser::waitsForForm(std::function<void()> then) {
    if (!m_editor.isOpen())
        return waitsForDraft();
    m_editor.leave(std::move(then));
    return true;
}

bool Browser::mayClose() {
    m_questions.dismiss();
    closePanels();
    if (m_sealed.waiting()) {
        m_questions.ask({tr("Unsaved changes"),
                         tr("Unsaved changes are kept until you unlock. If you close Coffer now, they are lost."),
                         {tr("Close and lose them"), tr("Stay")}, 1, [this](int answer) {
                             if (answer != 0)
                                 return;
                             m_sealed.drop();
                             emit closable();
                         }});
        return false;
    }
    if (m_editor.dirty() || m_editor.saving()) {
        m_editor.leave([this] { emit closable(); });
        return false;
    }
    if (m_organiser.running()) {
        m_closing = true;
        say(tr("Saving… The window closes once that is done."));
        return false;
    }
    return true;
}

// Later, as this may be in the middle of the vault's own work.
void Browser::closeWhenDone() {
    if (!m_closing || m_organiser.running())
        return;
    m_closing = false;
    QMetaObject::invokeMethod(this, [this, epoch = m_epoch] {
        if (m_epoch == epoch && !m_questions.isOpen())
            emit closable();
    }, Qt::QueuedConnection);
}

// Items and folders as a whole

void Browser::changeItem(ListKeys::Action action) {
    if (!item()->item()) {
        items()->rowCount() == 0 ? refuseEmpty() : refuse(tr("No item is selected."));
        return;
    }
    const QString id = item()->id();
    switch (action) {
    case ListKeys::Edit:
        startEditing();
        break;
    case ListKeys::Move:
        m_organiser.move(id);
        break;
    case ListKeys::Favourite:
        m_organiser.toggleFavourite(id);
        break;
    case ListKeys::Restore:
        m_organiser.restore(id);
        break;
    default: {
        const bool lasting = action == ListKeys::DeleteForever;
        const auto refusal = [this, id, lasting] {
            return m_vault.changes()->refusal(lasting ? VaultChanges::DeleteForever : VaultChanges::Organise, id);
        };
        const auto go = [this, id, lasting] {
            if (lasting)
                m_organiser.deleteForever(id, [this, id] { return mayTouch(id); });
            else
                m_organiser.trash(id);
        };
        if (refusal().isEmpty())
            m_actions.afterPassword(go);
        else
            go(); // says why not, without asking for a password first
    }
    }
}

bool Browser::mayTouch(const QString &id) {
    const Item *const now = m_vault.item(id);
    return !now || !now->reprompt() || (item()->id() == id && !item()->needsPassword());
}

void Browser::changeFolder(ListKeys::Action action) {
    const Filter here = m_placeRow < 0 ? Filter() : filterOf(m_placeRow);
    const bool onFolder = here.place == Filter::Folder;
    if (!onFolder && action != ListKeys::New) {
        refuse(tr("This works on folders."));
        return;
    }
    const QString name = m_vault.folderName(here.folderId);
    switch (action) {
    case ListKeys::New:
        m_organiser.newFolder(name.section('/', 0, -2));
        break;
    case ListKeys::NewInside:
        m_organiser.newFolder(name);
        break;
    case ListKeys::Rename:
        m_organiser.renameFolder(here.folderId);
        break;
    default: {
        const QStringList keys = places()->keys();
        m_folderAfter.clear();
        for (const int row : {m_placeRow + 1, m_placeRow - 1})
            if (m_folderAfter.isEmpty() && keys.value(row).startsWith("folder:"))
                m_folderAfter = keys[row];
        m_organiser.deleteFolder(here.folderId);
    }
    }
}

// The folder the cursor was on is no more, and Vault shows all items.
void Browser::leaveFolder() {
    if (!untouched())
        return;
    const int row = places()->rowOf(std::exchange(m_folderAfter, {}));
    if (row >= 0 && m_pane == ListKeys::Sidebar && !m_searching && m_vault.filter().place == Filter::All
        && m_vault.filter().type == 0)
        moveTo(row);
}

// Selects the item in the list, in its folder if it isn't in what is open.
void Browser::showItem(const QString &id) {
    const Item *const now = m_vault.item(id);
    if (!now)
        return;
    if (items()->rowOf(id) < 0) {
        m_search.clear();
        m_wholeVault = false;
        m_vault.setSearch({});
    }
    if (items()->rowOf(id) < 0) {
        const Filter filter{now->folderId().isEmpty() ? Filter::NoFolder : Filter::Folder, now->folderId()};
        showPlace(placeKey(filter), filter);
    }
    m_itemRow = items()->rowOf(id);
    m_actions.open(id);
    emit changed();
    emit moved(ListKeys::Items);
}

// Puts the folder list's cursor on it.
void Browser::showFolder(const QString &id) {
    const QString key = "folder:" + id;
    if (places()->rowOf(key) < 0 && !m_folderSearch.isEmpty()) {
        m_folderSearch.clear();
        m_vault.setFolderSearch({});
    }
    if (places()->rowOf(key) >= 0)
        showPlace(key, {Filter::Folder, id});
    emit changed();
    emit moved(ListKeys::Sidebar);
}

// Nobody did anything since, so the cursor may still go where the answer is.
bool Browser::untouched() const {
    return m_begun == m_moves && idle();
}

void Browser::openSettings() {
    if (waitsForDraft())
        return;
    interrupt();
    m_settingsBox.show();
}

bool Browser::panelOpen() const {
    return m_questions.isOpen() || m_conflict.isOpen() || m_names.isOpen() || m_picker.isOpen() || m_settingsBox.isOpen();
}

// All but the questions, which somebody waits for an answer to.
void Browser::closePanels() {
    m_names.close();
    m_picker.close();
    m_settingsBox.close();
}
