#include "editor.h"

#include <QTimer>
#include <algorithm>
#include <utility>

namespace {

enum FieldType { Text, Hidden, Checkbox, Linked };

const QString sites = "login.uris", customs = "fields";

QString typeName(int type) {
    switch (type) {
    case Item::Login:
        return Editor::tr("Login");
    case Item::SecureNote:
        return Editor::tr("Secure note");
    case Item::Card:
        return Editor::tr("Card");
    default:
        return Editor::tr("Identity");
    }
}

// Held down, a key repeats only if all it does is move.
bool onlyMoves(int key, Qt::KeyboardModifiers modifiers, const QString &text) {
    switch (key) {
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return true;
    case Qt::Key_D:
    case Qt::Key_U:
        return modifiers == Qt::ControlModifier;
    default:
        return text == "j" || text == "k";
    }
}

} // namespace

Editor::Editor(VaultApi *api, QObject *parent)
    : QObject(parent), m_generator(api),
      m_model({"label", "value", "kind", "hidden", "secret", "removable", "first"}) {
    connect(&m_choices, &ChoiceBox::changed, this, &Editor::changed);
    connect(&m_generator, &Generator::changed, this, &Editor::changed);
}

QString Editor::whyNot(const Item &item) {
    if (item.canEdit())
        return {};
    if (item.shared())
        return tr("Items of an organisation can only be viewed and copied here.");
    if (item.trashed())
        return tr("This item is in the trash. Restore it first.");
    if (item.archived())
        return tr("Archived items can't be edited here.");
    if (item.type() == Item::SshKey)
        return tr("SSH keys can't be edited here.");
    return tr("This kind of item can't be edited here.");
}

// Opening and leaving

void Editor::edit(std::shared_ptr<Draft> draft, const QString &field) {
    if (isOpen())
        return;
    const QString path = draft->pathOf(field);
    open(std::move(draft), path);
}

void Editor::create(int type, const QString &folderId) {
    if (isOpen())
        return;
    if (type == 0) {
        QStringList names;
        for (int one = Item::Login; one <= Item::Identity; ++one)
            names << typeName(one);
        m_choices.ask({tr("New item"), {}, names, 0, [this, folderId](int row) { create(Item::Login + row, folderId); }});
        return;
    }
    if (Draft *const draft = Draft::create(type, folderId))
        open(std::shared_ptr<Draft>(draft), {});
    else
        refuse(tr("Items of this type can't be made here."));
}

void Editor::open(std::shared_ptr<Draft> draft, const QString &path, const QJsonObject &stored) {
    ++m_form;
    const Item item(draft->toJson());
    m_type = item.type();
    m_reprompt = item.reprompt();
    m_draft = std::move(draft);
    m_ownSites = sitesNow();
    m_folderNames = m_folders ? m_folders() : QList<std::pair<QString, QString>>();
    m_custom.clear();
    m_added.clear();
    if (!stored.isEmpty()) { // before a row is drawn: it tells which are secret
        m_ownSites = stored.value("sites").toArray();
        for (const QJsonValue &one : stored.value("custom").toArray())
            m_custom << Custom{one["secret"].toBool(), one["link"].isDouble() ? QVariant(one["link"].toInt()) : QVariant()};
        for (const QJsonValue &one : stored.value("added").toArray())
            m_added << one.toBool();
    }
    m_problem.clear();
    // Before update(), as QML makes the current row's text in the middle of it.
    startLists();
    m_rows = layout();
    m_current = find(path) ? path : "name";
    m_textPlace = m_current == path ? stored.value("place").toInt(-1) : -1;
    update();
    say({});
    emit openChanged();
    emit changed();
    emit moved();
}

QJsonObject Editor::store() {
    if (!m_draft)
        return {};
    if (std::exchange(m_saving, false)) {
        if (revision() == m_savedFrom) {
            putBackEmptySites();
        } else { // merged by that save, so as in rebased()
            dropText();
            m_current = "name";
            startRows();
        }
    }
    commitInput();
    QJsonArray customFields, added;
    for (const Custom &one : std::as_const(m_custom))
        customFields << QJsonObject{{"secret", one.secret}, {"link", QJsonValue::fromVariant(one.link)}};
    for (const bool one : std::as_const(m_added))
        added << one;
    return {{"draft", m_draft->store()}, {"row", m_current}, {"place", m_text ? m_text->cursorStart() : m_textPlace},
            {"custom", customFields}, {"added", added}, {"sites", m_ownSites}};
}

Draft *Editor::restore(const QJsonObject &stored) {
    std::shared_ptr<Draft> draft(isOpen() ? nullptr : Draft::restore(stored.value("draft").toObject()));
    if (!draft)
        return nullptr;
    m_choices.dismiss();
    open(std::move(draft), stored.value("row").toString(), stored);
    return m_draft.get();
}

void Editor::updateFolders() {
    if (!m_draft || !m_folders)
        return;
    const auto names = m_folders();
    if (names == m_folderNames)
        return;
    m_folderNames = names;
    update();
    emit changed();
}

void Editor::setProblem(const QString &problem) {
    m_problem = problem;
    emit changed();
}

void Editor::close() {
    ++m_form;
    dropText();
    m_choices.dismiss();
    m_generator.close();
    m_keys.reset();
    m_commands.setText({});
    m_draft.reset();
    m_ownSites = {};
    m_leftOut.clear();
    m_folderNames.clear();
    m_custom.clear();
    m_added.clear();
    m_revealed = m_entered = m_saving = m_closing = false;
    m_leaving = false;
    m_after.clear();
    for (QString *text : {&m_current, &m_pending, &m_problem})
        text->clear();
    update();
    emit openChanged();
    emit changed();
}

void Editor::forget() {
    close();
    m_generator.forget();
}

void Editor::leave(Then then) {
    endCommand();
    commitInput();
    if (!m_leaving && !m_saving)
        m_after.clear();
    if (then)
        m_after << then;
    if (m_leaving || m_saving)
        return;
    if (!dirty()) {
        closeAndGoOn();
        return;
    }
    m_generator.close();
    const auto stay = [this] {
        m_leaving = false;
        m_after.clear();
    };
    m_choices.ask({tr("Unsaved changes"), tr("This item has changes that are not saved."),
                   {tr("Save"), tr("Discard"), tr("Stay")}, 2,
                   [this, stay](int answer) {
                       m_leaving = false;
                       if (answer == 0)
                           save(true);
                       else if (answer == 1)
                           closeAndGoOn();
                       if (isOpen() && !m_saving)
                           stay();
                   }, stay});
    m_leaving = true;
}

void Editor::closeAndGoOn() {
    const QList<Then> after = std::exchange(m_after, {});
    if (isOpen())
        close();
    for (const Then &then : after)
        then();
}

QString Editor::heading() const {
    if (!m_draft)
        return {};
    return (m_draft->isNew() ? tr("New: %1") : tr("Edit: %1")).arg(typeName(m_type));
}

// Saving

void Editor::save(bool closing) {
    if (!m_draft || m_saving)
        return;
    endCommand();
    commitInput();
    m_problem = m_draft->problems().join(' ');
    if (m_problem.isEmpty())
        leaveOutEmptySites();
    if (m_problem.isEmpty() && !dirty() && !m_draft->isNew()) {
        if (closing) {
            closeAndGoOn();
        } else {
            showSaved();
            say(tr("Nothing was changed."));
        }
        return;
    }
    if (m_problem.isEmpty() && !m_saver) {
        putBackEmptySites();
        m_problem = tr("Saving is not available yet.");
    }
    if (!m_problem.isEmpty()) {
        emit changed();
        return;
    }
    m_generator.close();
    m_choices.dismiss();
    m_saving = true;
    m_closing = closing;
    emit changed();
    // It may be merged with the server's version on the way.
    const auto values = [](const Editor &form) {
        QVariantList all;
        for (const Row &row : form.layout())
            all << row.key << form.m_draft->value(row.key);
        for (const QString &list : {sites, customs})
            all << form.m_draft->value(list);
        return all;
    };
    m_savedFrom = revision();
    m_saver(m_draft.get(), [self = QPointer<Editor>(this), form = m_form, values,
                            sent = values(*this)](bool worked, const QString &message) {
        if (!self || self->m_form != form || !self->m_saving)
            return;
        self->saved(worked, message, worked ? values(*self) != sent : self->revision() != self->m_savedFrom);
    });
}

QString Editor::revision() const {
    return m_draft->toJson().value("revisionDate").toString();
}

QJsonArray Editor::sitesNow() const {
    return m_draft->toJson().value("login").toObject().value("uris").toArray();
}

// Takes those that were added here and never filled in out of the draft, for as
// long as it is being saved. The form goes on showing them.
void Editor::leaveOutEmptySites() {
    for (int i = int(m_added.size()) - 1; i >= 0; --i) {
        const QString row = QString("%1.%2.").arg(sites).arg(i);
        if (!m_added[i] || !m_draft->value(row + "uri").toString().isEmpty() || m_draft->value(row + "match").isValid()
            || !m_draft->removeRow(sites, i))
            continue;
        m_added.removeAt(i);
        m_leftOut.prepend(i);
    }
}

// Rows can only be added at the end, so what followed moves down again. All of
// that was added here too, and has nothing but these two values.
void Editor::putBackEmptySites() {
    if (m_leftOut.isEmpty())
        return;
    const QList<int> places = std::exchange(m_leftOut, {});
    const int count = m_draft->value(sites).toInt();
    QList<std::pair<QVariant, QVariant>> rows;
    for (int i = places.first(); i < count; ++i) {
        const QString row = QString("%1.%2.").arg(sites).arg(i);
        rows << std::pair(m_draft->value(row + "uri"), m_draft->value(row + "match"));
    }
    for (const int place : places) {
        rows.insert(place - places.first(), {QString(), QVariant()});
        addSite();
    }
    for (int i = 0; i < rows.size(); ++i) {
        const QString row = QString("%1.%2.").arg(sites).arg(places.first() + i);
        set(row + "uri", rows[i].first);
        set(row + "match", rows[i].second);
    }
}

bool Editor::addSite() {
    if (!m_draft->addRow(sites))
        return false;
    m_added << true;
    return true;
}

// The form as it is once the draft is what the vault has: without the websites
// that were left out, and with the cursor and the mode where they were.
void Editor::showSaved() {
    QString current = m_current;
    const QList<int> places = std::exchange(m_leftOut, {});
    if (current.startsWith(sites + ".")) {
        const int at = current.section('.', 2, 2).toInt();
        const int before = int(std::lower_bound(places.begin(), places.end(), at) - places.begin());
        current = places.contains(at) ? "add:" + sites
                                      : QString("%1.%2.%3").arg(sites).arg(at - before).arg(current.section('.', 3));
    }
    m_ownSites = sitesNow();
    m_added.fill(false, m_draft->value(sites).toInt());
    if (current != m_current) {
        startOn(current, true);
    } else {
        update();
        emit changed();
    }
}

void Editor::saved(bool worked, const QString &message, bool merged) {
    const bool whole = worked && !dirty(), closing = std::exchange(m_closing, false) || !m_after.isEmpty();
    const QString done = message.isEmpty() ? tr("Saved.") : message;
    if (whole && closing) {
        say(done); // first: what waited for this may have more to say
        closeAndGoOn();
        return;
    }
    m_after.clear();
    m_saving = false;
    if (worked && Item(m_draft->toJson()).reprompt() && !m_reprompt)
        merged = true; // its notes and custom values are secrets now
    if (worked && merged)
        m_leftOut.clear(); // these are not wanted back
    // Before anything is drawn by what was known of the old rows.
    if (merged)
        rebased();
    else if (worked)
        showSaved();
    else
        putBackEmptySites();
    if (worked)
        m_problem = whole ? QString() : tr("Saved, but the server did not take all of it. What it left out is still here, unsaved.");
    else
        m_problem = message.isEmpty() ? tr("The item was not saved.") : message;
    if (whole)
        say(done);
    endCommand();
    update();
    emit changed();
    if (typing() && !m_text)
        startOn(m_current);
}

// Which row is which is not known any more, so nothing that was remembered of
// one may be used for another.
void Editor::rebased() {
    if (!m_draft)
        return;
    m_generator.close();
    m_choices.dismiss();
    endCommand();
    m_commands.setText({});
    m_revealed = false;
    startRows();
    startOn("name");
    emit moved();
}

// What is known of the rows of a draft that was rebased.
void Editor::startRows() {
    m_reprompt = Item(m_draft->toJson()).reprompt();
    m_custom.fill({true, {}}, m_draft->value(customs).toInt());
    const QJsonArray all = sitesNow();
    m_ownSites = {};
    m_added.clear();
    for (int i = 0; i < all.size(); ++i) {
        m_added << m_draft->isAdded(sites, i);
        if (!m_added[i])
            m_ownSites << all[i];
    }
    for (qsizetype left = std::exchange(m_leftOut, {}).size(); left > 0; --left)
        addSite();
}

// The rows

bool Editor::exists(const QString &path) const {
    return m_draft && (m_draft->value(path).isValid() || m_draft->pathOf(path) == path);
}

const Editor::Row *Editor::find(const QString &key) const {
    const auto row = std::find_if(m_rows.begin(), m_rows.end(), [&](const Row &one) { return one.key == key; });
    return row == m_rows.end() ? nullptr : &*row;
}

QList<Editor::Row> Editor::layout() const {
    QList<Row> all;
    if (!m_draft)
        return all;
    const auto add = [&](const Row &row) {
        if (row.kind == "action" || exists(row.key))
            all << row;
    };
    add({"name", tr("Name"), "line"});
    for (const Item::Field &field : Item::ownFields(m_type)) {
        const bool code = field.key == "login.totp"; // here it is what codes are made from
        add({field.key, code ? tr("One-time code secret") : field.label, "line", {}, -1, field.secret || code});
        if (field.key == "login.password")
            add({"generate", tr("Generate a password"), "action"});
    }
    if (exists(sites)) {
        for (int i = 0; i < m_draft->value(sites).toInt(); ++i) {
            const QString row = QString("%1.%2.").arg(sites).arg(i);
            add({row + "uri", tr("Website"), "line", sites, i, false, true});
            add({row + "match", tr("Match"), "choice", sites, i});
        }
        add({"add:" + sites, tr("Add a website"), "action"});
    }
    const bool lines = m_draft->value("notes").toString().contains('\n');
    add({"notes", tr("Notes"), "text", {}, -1, m_reprompt, m_type != Item::SecureNote || lines});
    add({"folderId", tr("Folder"), "choice"});
    add({"favorite", tr("Favourite"), "switch"});
    if (exists(customs)) {
        for (int i = 0; i < m_draft->value(customs).toInt(); ++i) {
            const QString row = QString("%1.%2.").arg(customs).arg(i);
            const int type = m_draft->value(row + "type").toInt();
            add({row + "name", tr("Field name"), "line", customs, i, false, true});
            add({row + "type", tr("Field type"), "choice", customs, i});
            if (type == Linked)
                add({row + "linkedId", tr("Linked to"), "choice", customs, i});
            else
                add({row + "value", tr("Value"), type == Checkbox ? "switch"
                                                 : m_draft->value(row + "value").toString().contains('\n') ? "text" : "line",
                     customs, i, m_reprompt || m_custom.value(i).secret});
        }
        add({"add:" + customs, tr("Add a custom field"), "action"});
    }
    return all;
}

// Once hidden, a value stays so until it is shown, whatever its type is now.
void Editor::startLists() {
    m_added.resize(m_draft ? m_draft->value(sites).toInt() : 0);
    // Once they are the item's own again, none counts as added.
    if (m_added.contains(true) && sitesNow() == m_ownSites)
        m_added.fill(false);
    const int count = m_draft ? m_draft->value(customs).toInt() : 0;
    m_custom.resize(count);
    for (int i = 0; i < count; ++i)
        if (m_draft->value(QString("fields.%1.type").arg(i)).toInt() == Hidden)
            m_custom[i].secret = true;
}

bool Editor::isHidden(const Row &row) const {
    return row.secret && !m_revealed && !(m_entered && row.key == m_current)
           && !m_draft->value(row.key).toString().isEmpty();
}

bool Editor::typing() const {
    const Row *const row = find(m_current);
    return row && (row->kind == "line" || row->kind == "text") && !isHidden(*row);
}

QString Editor::drawn(const Row &row) const {
    if (row.kind == "action")
        return {};
    // While it is typed in, the text itself is what shows.
    if (isHidden(row) || (row.secret && row.key == m_current && typing()))
        return m_draft->value(row.key).toString().isEmpty() ? QString() : QString(12, u'•');
    if (row.kind == "choice") {
        const auto all = options(row.key);
        const int at = optionOf(row.key, all);
        return VimField::shown(at < 0 ? tr("Unknown") : all[at].name, false);
    }
    const QVariant value = m_draft->value(row.key);
    if (row.kind == "switch")
        return value.toString() == "true" ? tr("Yes") : tr("No");
    return VimField::shown(value.toString(), row.kind == "text");
}

void Editor::update() {
    startLists();
    const int before = int(std::find_if(m_rows.begin(), m_rows.end(), [this](const Row &row) {
        return row.key == m_current;
    }) - m_rows.begin());
    m_rows = layout();
    if (!m_rows.isEmpty() && !find(m_current)) {
        m_entered = false;
        m_current = m_rows[qMin(before, int(m_rows.size()) - 1)].key;
    }
    QList<RowModel::Row> rows;
    for (const Row &row : std::as_const(m_rows)) {
        const bool removable = row.index >= 0 && row.kind == "choice" && !row.key.endsWith("linkedId");
        rows.append({row.key, {row.label, drawn(row), row.kind, isHidden(row), row.secret, removable, row.first}});
    }
    m_model.update(rows);
}

// Choices

QList<Editor::Option> Editor::options(const QString &path) const {
    if (path == "folderId") {
        QList<Option> all{{QString(), tr("No folder")}};
        for (const auto &[id, name] : m_folderNames)
            all << Option{id, name};
        return all;
    }
    if (path.endsWith(".match"))
        return {{{}, tr("Default")}, {0, tr("Base domain")}, {1, tr("Host")}, {2, tr("Starts with")},
                {3, tr("Exact")}, {4, tr("Regular expression")}, {5, tr("Never")}};
    if (path.endsWith(".type")) {
        QList<Option> all{{Text, tr("Text")}, {Hidden, tr("Hidden")}, {Checkbox, tr("Checkbox")}};
        if (!Item::linkTargets(m_type).isEmpty() || m_draft->value(path).toInt() == Linked)
            all << Option{Linked, tr("Linked")};
        return all;
    }
    QList<Option> all;
    for (const auto &[id, name] : Item::linkTargets(m_type))
        all << Option{id, name};
    return all;
}

int Editor::optionOf(const QString &path, const QList<Option> &options) const {
    const QVariant now = m_draft->value(path);
    const auto option = std::find_if(options.begin(), options.end(), [&](const Option &one) { return one.value == now; });
    return option == options.end() ? -1 : int(option - options.begin());
}

void Editor::set(const QString &path, const QVariant &value) {
    if (m_draft->set(path, value))
        m_problem.clear();
    else
        refuse(tr("This can't be changed here."));
}

void Editor::choose(const QString &path, const Option &option) {
    if (path.endsWith(".type")) {
        // Only a linked field is linked to something, and it always is.
        const QString link = path.chopped(4) + "linkedId";
        QVariant &last = m_custom[path.section('.', 1, 1).toInt()].link;
        const bool was = m_draft->value(path).toInt() == Linked, is = option.value.toInt() == Linked;
        const auto targets = Item::linkTargets(m_type);
        if (was && !is) {
            last = m_draft->value(link);
            set(link, QVariant());
        } else if (is && !was && !m_draft->value(link).isValid()) {
            set(link, last.isValid() || targets.isEmpty() ? last : QVariant(targets.first().first));
        }
    }
    set(path, option.value);
    update();
    emit changed();
}

void Editor::change(int by) {
    const Row *const row = find(m_current);
    if (!row || isHidden(*row))
        return;
    if (row->kind == "switch") {
        activate();
    } else if (row->kind == "choice") {
        const auto all = options(row->key);
        const int now = optionOf(row->key, all);
        if (row->key == "folderId" && now < 0)
            activate(); // no step leads away from a folder that isn't known: the list is asked
        else if (!all.isEmpty())
            choose(row->key, all[qBound(0, now + by, int(all.size()) - 1)]);
    }
}

// Moving about

void Editor::goTo(QString key, bool fromBelow) {
    if (key == m_current)
        return;
    endCommand();
    commitInput();
    dropText();
    if (fromBelow)
        m_textKeys = "G";
    m_entered = false;
    m_current = key;
    m_commands.setText({});
    say({});
    emit moved();
    update();
    emit changed();
}

// Away and back, so that a new text is made even for the same row.
void Editor::startOn(QString key, bool keepPlace) {
    const bool inserting = m_text && m_text->mode() == "insert";
    const int place = m_text ? m_text->cursorStart() : -1;
    dropText();
    if (keepPlace && place >= 0) {
        m_textKeys = inserting ? "i" : "";
        m_textPlace = place;
    }
    m_entered = false;
    m_current.clear();
    emit changed();
    m_current = key;
    update();
    emit changed();
}

void Editor::endCommand() {
    m_keys.reset();
    m_pending.clear();
}

// What an input method has not finished counts as typed.
void Editor::commitInput() {
    if (m_text && !m_saving)
        m_text->commitInput();
}

void Editor::moveBy(int rows) {
    const Row *const row = find(m_current);
    if (row)
        goTo(m_rows[qBound(0, int(row - m_rows.constData()) + rows, int(m_rows.size()) - 1)].key, rows < 0);
}

void Editor::reveal(const QString &keys) {
    m_entered = true;
    m_textKeys = keys;
    update();
    emit changed();
}

void Editor::toggleSecrets() {
    if (!m_draft || m_saving)
        return;
    endCommand();
    m_revealed = !m_revealed;
    // The row that is typed in stays open until it is left.
    if (!m_revealed && !(m_text && (m_text->mode() != "normal" || m_text->text().isEmpty()))) {
        m_entered = false;
        const Row *const row = find(m_current);
        if (row && isHidden(*row))
            dropText();
    }
    update();
    emit changed();
}

void Editor::activate() {
    const Row *const found = find(m_current);
    if (!found)
        return;
    const Row row = *found;
    if (isHidden(row)) {
        reveal({});
    } else if (row.kind == "switch") {
        const bool on = m_draft->value(row.key).toString() == "true";
        set(row.key, row.key == "favorite" ? QVariant(!on) : QVariant(on ? "false" : "true"));
        update();
        emit changed();
    } else if (row.key == "folderId" && m_folderPicker) {
        m_folderPicker(row.label, m_draft->value(row.key).toString(), [self = QPointer<Editor>(this), form = m_form](const QString &id) {
            if (!self || self->m_form != form || self->m_saving)
                return;
            self->m_folderNames = self->m_folders(); // it may be a new one
            self->set("folderId", id);
            self->update();
            emit self->changed();
        });
    } else if (row.kind == "choice") {
        const auto all = options(row.key);
        QStringList names;
        for (const Option &option : all)
            names << VimField::shown(option.name, false);
        m_choices.ask({row.label, {}, names, qMax(0, optionOf(row.key, all)),
                       [this, key = row.key, all](int chosen) { choose(key, all[chosen]); }});
    } else if (row.key == "generate") {
        m_generator.start([this](const QString &password) {
            set("login.password", password);
            goTo("login.password");
            update();
            say(tr("The new password is in the form, and not saved yet."));
        });
    } else if (row.kind == "action") {
        add(row.key.section(':', 1));
    }
}

void Editor::add(const QString &list) {
    const int index = m_draft->value(list).toInt();
    if (!(list == sites ? addSite() : m_draft->addRow(list))) {
        refuse(tr("This can't be changed here."));
        return;
    }
    m_problem.clear();
    update();
    goTo(QString("%1.%2.%3").arg(list).arg(index).arg(list == sites ? "uri" : "name"));
}

void Editor::remove(const QString &key) {
    const Row *const found = find(key);
    if (!found || m_saving)
        return;
    endCommand();
    if (found->index < 0) {
        refuse(tr("Only websites and custom fields can be removed."));
        return;
    }
    const Row row = *found;
    goTo(key); // closes a text, as its place may soon be another's
    if (!m_draft->removeRow(row.list, row.index)) {
        refuse(tr("This can't be changed here."));
        return;
    }
    if (row.list == customs)
        m_custom.removeAt(row.index);
    else
        m_added.removeAt(row.index);
    m_entered = false;
    m_problem.clear();
    update();
    say(row.list == sites ? tr("Website removed from the form.") : tr("Custom field removed from the form."));
    emit changed();
    emit moved();
}

void Editor::click(const QString &key) {
    if (!find(key) || m_saving)
        return;
    endCommand();
    const bool here = key == m_current;
    goTo(key);
    const Row *const row = find(key);
    if (!isHidden(*row) || here)
        activate();
}

// Keys

void Editor::press(int key, int modifiers, const QString &text, bool repeated) {
    if (!m_draft)
        return;
    const auto held = Qt::KeyboardModifiers(modifiers) & ~Qt::KeyboardModifiers(Qt::KeypadModifier);
    if (repeated && !onlyMoves(key, held, text))
        return;
    if (!m_saving && typing())
        return; // it was for a text that isn't there yet
    const bool commanding = m_commands.mode() == VimText::Command;
    if (!m_saving && (commanding || text == ":" || key == Qt::Key_Tab || key == Qt::Key_Backtab
                      || (key == Qt::Key_S && held == Qt::ControlModifier))) {
        m_keys.reset();
        m_pending.clear();
        const VimText::Event event = m_commands.press(key, held, text);
        emit changed();
        if (event == VimText::NextField || event == VimText::PrevField)
            moveBy(event == VimText::NextField ? 1 : -1);
        else if (event != VimText::Unhandled)
            ask(event);
        return;
    }
    m_commands.setText({}); // and its message
    // Into a hidden secret: opens it, as Enter does.
    const Row *const at = find(m_current);
    if (!m_saving && m_pending.isEmpty() && at && isHidden(*at) && (at->kind == "line" || at->kind == "text")) {
        const bool pasting = VimField::pastes(key, held);
        if (pasting || text == "p" || text == "P") {
            say({});
            reveal(pasting ? QString(QChar(VimField::pasteKey)) : text);
            return;
        }
    }
    const auto [action, count] = m_keys.press(ListKeys::Details, false, key, held, text);
    if (m_saving) {
        const bool down = action == ListKeys::HalfDown || action == ListKeys::Down;
        if (down || action == ListKeys::HalfUp || action == ListKeys::Up)
            emit scrolled(down ? 1 : -1);
        return;
    }
    if (action == ListKeys::Pending) {
        m_pending += text;
        emit changed();
        return;
    }
    m_pending.clear();
    if (action != ListKeys::None)
        say({});
    switch (action) {
    case ListKeys::Down:
        moveBy(count);
        break;
    case ListKeys::Up:
        moveBy(-count);
        break;
    case ListKeys::Top:
        goTo(m_rows.value(qMin(count, int(m_rows.size())) - 1).key);
        break;
    case ListKeys::Bottom:
        goTo(m_rows.value((count == 0 ? int(m_rows.size()) : qMin(count, int(m_rows.size()))) - 1).key);
        break;
    case ListKeys::HalfDown:
    case ListKeys::HalfUp:
        emit scrolled(action == ListKeys::HalfDown ? count : -count);
        break;
    case ListKeys::PaneLeft:
        change(-count);
        break;
    case ListKeys::PaneRight:
        change(count);
        break;
    case ListKeys::EnterText:
        activate();
        break;
    case ListKeys::Edit: {
        const Row *const row = find(m_current);
        if (isHidden(*row) && row->kind != "switch")
            reveal("i");
        break;
    }
    case ListKeys::Delete:
        remove(m_current);
        break;
    case ListKeys::Reveal:
        toggleSecrets();
        break;
    case ListKeys::Cancel:
        ask(VimText::Unhandled);
        break;
    default:
        if (key == Qt::Key_Space && !held)
            activate();
    }
    emit changed();
}

// What VimText found that it can't do by itself.
void Editor::ask(int event) {
    switch (event) {
    case VimText::Save:
        save(false);
        break;
    case VimText::SaveAndClose:
        save(true);
        break;
    case VimText::Close:
        leave({});
        break;
    case VimText::Discard:
        close();
        break;
    case VimText::Unhandled: // Esc with nothing to end
        say(tr(":w saves, :q closes the form."));
        break;
    default:
        break;
    }
}

QString Editor::hint() const {
    const Row *const row = find(m_current);
    if (!row || m_saving)
        return {};
    const QString always = tr("Tab next   :w save   :q close");
    if (typing())
        return tr("i insert") + "   " + always;
    if (isHidden(*row))
        return tr("Enter edit   gr show") + "   " + always;
    if (row->kind == "action")
        return tr("Enter do this") + "   " + always;
    const QString change = row->kind == "switch" ? tr("Space change") : tr("h l change   Enter list");
    return change + "   " + (row->index >= 0 ? tr("dd remove") + "   " : QString()) + always;
}

// The text of the current row

void Editor::attach(VimField *text) {
    if (!text || !typing())
        return;
    const QString keys = m_textKeys;
    const int place = m_textPlace;
    dropText();
    const Row row = *find(m_current);
    m_text = text;
    m_entered = true; // or a secret would hide at its first character
    text->open(m_draft->value(row.key).toString(), row.kind == "text", false);
    connect(text, &VimField::changed, this, &Editor::takeText);
    connect(text, &VimField::asked, this, &Editor::ask);
    connect(text, &VimField::leaving, this, &Editor::moveBy);
    connect(text, &VimField::copying, this, [this, row](const QString &part) {
        // As the details call it.
        const bool custom = row.list == customs && row.key.endsWith(".value");
        const QString name = custom ? m_draft->value(row.key.chopped(5) + "name").toString() : row.label;
        emit copying(name.isEmpty() ? tr("Custom field") : VimField::shown(name, false), part,
                     row.secret || custom || row.key == "notes");
    });
    // A change has to wait until QML has made this.
    if (keys == "p" || keys == "P" || keys == QChar(VimField::pasteKey))
        QTimer::singleShot(0, text, [this, text, keys] {
            if (text == m_text && !m_saving)
                text->press(keys);
        });
    else
        text->press(keys);
    if (place >= 0)
        text->pointAt(place, false);
    // no changed(): QML is in the middle of making this
}

void Editor::takeText() {
    if (!m_text || !m_draft || m_saving)
        return;
    const QString text = m_text->text();
    if (text == m_draft->value(m_current).toString())
        return;
    say({});
    set(m_current, text);
    update();
    emit changed();
}

void Editor::dropText() {
    if (m_text) {
        m_text->disconnect(this);
        m_text->close();
    }
    m_text = nullptr;
    m_textKeys.clear();
    m_textPlace = -1;
}
