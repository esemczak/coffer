#include "vaultchanges.h"

#include <QDateTime>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <utility>

#include "vault.h"

namespace {

const QString folderKey = "folders";

QByteArray pathTo(const char *start, const QString &id) {
    return start + QUrl::toPercentEncoding(id);
}

bool notFound(const ApiReply &reply) {
    return reply.kind == ApiReply::Refused && reply.message == "Not found.";
}

// The same letters, however they are put together.
QString plain(const QString &name) {
    return name.normalized(QString::NormalizationForm_C);
}

// A folder's name with no blanks around its parts, or empty if it can't be one.
QString cleanName(const QString &name) {
    QStringList parts = name.split('/');
    for (QString &part : parts) {
        part = part.trimmed();
        if (part.isEmpty())
            return {};
    }
    return parts.join('/');
}

// The server's own words are never shown: they may hold anything.
QString inPlainWords(const ApiReply &reply) {
    using Changes = VaultChanges;
    if (reply.kind == ApiReply::Locked)
        return Changes::tr("The vault is locked, so nothing was changed.");
    const auto says = [&](const char *pattern) {
        return QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption).match(reply.message);
    };
    if (says("maximum (encrypted value )?length|too long").hasMatch()) {
        const QHash<QString, QString> names{{"name", Changes::tr("Name")}, {"notes", Changes::tr("Notes")},
                                            {"username", Changes::tr("Username")}, {"password", Changes::tr("Password")},
                                            {"uri", Changes::tr("Website")}};
        const QString field = says("field (?:[a-z0-9\\[\\]]+\\.)*([a-z]+)").captured(1).toLower();
        return names.contains(field)
                   ? Changes::tr("%1: this is too long for the server, so nothing was saved.").arg(names.value(field))
                   : Changes::tr("Something in it is too long for the server, so nothing was saved.");
    }
    if (says("(status code |\"statusCode\"\\s*:\\s*)429").hasMatch())
        return Changes::tr("The server wants you to wait a moment. Nothing was changed.");
    return Changes::tr("The server refused this, so nothing was changed.");
}

} // namespace

struct VaultChanges::Operation {
    QString key;
    Report report;
    bool sent = false;    // something that changes the vault was
    Outcome outcome = {}; // what is known of it so far
    QPointer<Draft> draft = {};
    QJsonObject json = {}; // the draft as it was sent
};

VaultChanges::VaultChanges(VaultApi *api, Vault *vault) : m_api(api), m_vault(vault) {}

VaultChanges::~VaultChanges() = default;

void VaultChanges::setEditingEnabled(bool on) {
    m_enabled = on;
}

bool VaultChanges::busy(const QString &id) const {
    return id.isEmpty() ? !m_running.isEmpty() : m_running.contains(id);
}

// Operations

// Null, and reported, if something is being done to the same already.
VaultChanges::Op VaultChanges::begin(const QString &key, const Report &report) {
    if (m_running.contains(key)) {
        report({Refused, tr("The last change is still being saved. Wait a moment."), {}});
        return {};
    }
    const Op op = std::make_shared<Operation>(Operation{key, report});
    m_running.insert(key, op);
    emit busyChanged();
    return op;
}

// Nothing may follow this: the report may delete this object.
void VaultChanges::end(const Op &op, Outcome outcome) {
    const Report report = std::exchange(op->report, {});
    m_running.remove(op->key);
    emit busyChanged();
    if (report)
        report(outcome);
}

template <typename F> auto VaultChanges::during(const Op &op, F callback) {
    return [self = QPointer<VaultChanges>(this), weak = std::weak_ptr<Operation>(op), callback](const auto &...arguments) {
        const Op op = weak.lock();
        if (self && op && self->m_running.value(op->key) == op)
            callback(op, arguments...);
    };
}

void VaultChanges::clear() {
    const auto running = std::exchange(m_running, {});
    if (running.isEmpty())
        return;
    const QPointer<VaultChanges> self(this);
    for (const Op &op : running) {
        Outcome outcome = std::exchange(op->outcome, {});
        outcome.result = op->sent ? Unknown : Refused;
        outcome.message = op->sent ? tr("The vault was locked before an answer came, so this may or may not have been done.")
                                   : tr("The vault was locked first, so nothing was changed.");
        if (const Report report = std::exchange(op->report, {}))
            report(outcome);
    }
    if (self)
        emit busyChanged();
}

void VaultChanges::send(const Op &op, const QByteArray &method, const QByteArray &path,
                        const std::optional<QJsonObject> &body, std::function<void(const Op &, const ApiReply &)> then) {
    op->sent = true;
    m_api->call(method, path, body, during(op, std::move(then)));
}

void VaultChanges::fetch(const Op &op, const QString &id, std::function<void(const Op &, Fetched)> then) {
    m_vault->pull(during(op, [this, id, then](const Op &op, bool ok) {
        if (!ok) {
            then(op, Failed);
            return;
        }
        m_api->call("GET", pathTo("/object/item/", id), std::nullopt,
                    during(op, [this, id, then](const Op &op, const ApiReply &reply) {
                        const QJsonObject json = reply.data.toObject();
                        if (notFound(reply)) {
                            m_vault->removeItem(id);
                            then(op, Gone);
                        } else if (reply.kind == ApiReply::Ok && json.value("id") == id) {
                            m_vault->putItem(json);
                            then(op, Found);
                        } else {
                            then(op, Failed);
                        }
                    }));
    }));
}

void VaultChanges::findOut(const Op &op, const QString &id, std::function<bool(const Item &)> isDone, bool goneIsDone) {
    fetch(op, id, [this, id, isDone, goneIsDone](const Op &op, Fetched fetched) {
        const Item *const item = m_vault->item(id);
        if (fetched == Failed || (fetched == Found && !item))
            end(op, {Unknown, tr("No answer came, so this may or may not have been done. Sync to see."), id});
        else if (fetched == Gone ? goneIsDone : isDone(*item))
            end(op, {Saved, {}, id});
        else if (fetched == Gone)
            refuse(op, tr("This item is no longer in the vault."));
        else
            refuse(op, tr("This was not done. Try again."));
    });
}

// What is allowed

QString VaultChanges::refusal() const {
    if (!m_enabled)
        return tr("Editing is off.");
    if (m_vault->offline())
        return tr("You are offline, so nothing can be changed. Sync to try again.");
    if (!m_vault->loaded())
        return tr("The vault has not been read yet.");
    return {};
}

QString VaultChanges::refusal(Action action, const QString &id) const {
    if (const QString why = refusal(); !why.isEmpty())
        return why;
    const Item *const item = m_vault->item(id);
    return item ? whyNot(action, *item) : tr("This item is no longer in the vault.");
}

QString VaultChanges::whyNot(Action action, const Item &item) const {
    if (item.shared())
        return tr("This item belongs to an organisation, so it can't be changed here.");
    if (action == Restore || action == DeleteForever)
        return item.trashed() ? QString() : tr("This item is not in the trash.");
    if (item.trashed())
        return tr("This item is in the trash. Restore it first.");
    if (item.archived())
        return tr("This item is archived, so it can't be changed here.");
    if (action == Edit && item.type() == Item::SshKey)
        return tr("SSH keys can't be edited here.");
    if (!(action == Edit ? item.canEdit() : item.canOrganise()))
        return tr("Coffer doesn't know this kind of item, so it can't be changed here.");
    // Without it the server would take any save, over whatever is there.
    if (item.json().value("revisionDate").toString().isEmpty())
        return tr("This item came without its date, so it can't be saved safely.");
    return {};
}

QString VaultChanges::folderProblem(const QString &folderId) const {
    return folderId.isEmpty() || m_vault->m_folderNames.contains(folderId)
               ? QString() : tr("That folder is no longer there. Choose another folder.");
}

// Editing

void VaultChanges::startEdit(const QString &id, std::function<void(std::unique_ptr<Draft>, QString)> done) {
    // Being offline is no reason yet: that is found out now.
    const Item *const now = m_vault->item(id);
    QString why;
    if (!m_enabled || !m_vault->loaded())
        why = refusal();
    if (why.isEmpty())
        why = now ? whyNot(Edit, *now) : tr("This item is no longer in the vault.");
    if (!why.isEmpty()) {
        done(nullptr, m_enabled ? why : tr("Editing is off."));
        return;
    }
    Vault *const vault = m_vault;
    const Op op = begin(id, [vault, id, done](const Outcome &outcome) {
        const bool ok = outcome.result == Saved;
        done(std::unique_ptr<Draft>(ok ? Draft::edit(*vault->item(id)) : nullptr), outcome.message);
    });
    if (!op)
        return;
    m_vault->sync(during(op, [this, id](const Op &op, bool ok) {
        const QString why = ok ? refusal(Edit, id)
                            : m_vault->offline() ? tr("You are offline, so this can't be edited now.")
                                                 : tr("The vault could not be read. Sync to try again.");
        end(op, {why.isEmpty() ? Saved : Refused, why, id});
    }));
}

void VaultChanges::save(Draft *draft, Report report) {
    const auto no = [&](const QString &why) { report({Refused, why, {}}); };
    if (const QString why = refusal(); !why.isEmpty())
        return no(why);
    if (!draft)
        return no(tr("There is nothing to save."));
    const QJsonObject json = draft->toJson();
    const Item mine(json);
    const Item *const now = draft->isNew() ? nullptr : m_vault->item(mine.id());
    const QString key = draft->isNew() ? QString("new:%1").arg(quintptr(draft)) : mine.id();
    if (!draft->isNew()) {
        if (!now)
            return no(tr("This item is no longer in the vault, so your changes can't be saved to it."));
        for (const Item *item : {now, &mine})
            if (const QString why = whyNot(Edit, *item); !why.isEmpty())
                return no(why);
    } else if (!mine.canEdit()) {
        return no(tr("Coffer can't make this kind of item."));
    }
    if (const QStringList problems = draft->problems(); !problems.isEmpty())
        return no(problems.join('\n'));
    // One that is only passed on as it came is left alone.
    if (!now || now->folderId() != mine.folderId())
        if (const QString why = folderProblem(mine.folderId()); !why.isEmpty())
            return no(why);

    const Op op = begin(key, report);
    if (!op)
        return;
    op->draft = draft;
    op->json = json;
    op->outcome.id = mine.id();
    if (!now) {
        op->outcome.known = m_vault->allItems().keys();
        send(op, "POST", "/object/item", json, [this](const Op &op, const ApiReply &reply) { saved(op, reply); });
    } else if (now->json().value("revisionDate") != json.value("revisionDate")) {
        // A server takes what is up to a second out of date, so ask it nothing.
        compare(op, false);
    } else if (!draft->dirty()) {
        end(op, {Saved, {}, mine.id()});
    } else {
        send(op, "PUT", pathTo("/object/item/", mine.id()), json,
             [this](const Op &op, const ApiReply &reply) { saved(op, reply); });
    }
}

void VaultChanges::saved(const Op &op, const ApiReply &reply) {
    const bool isNew = op->outcome.id.isEmpty();
    if (reply.kind == ApiReply::Ok) {
        const QJsonObject json = reply.data.toObject();
        const QString id = json.value("id").toString();
        bool right = !id.isEmpty() && json.value("type") == op->json.value("type")
                     && !json.value("revisionDate").toString().isEmpty()
                     && (isNew ? !op->outcome.known.contains(id) && json.value("name") == op->json.value("name")
                               : id == op->outcome.id);
        if (right && op->draft) {
            const auto comparison = op->draft->compare(json);
            // What was typed since stays, as changes to what was saved.
            QStringList since;
            if (comparison && op->draft->toJson() != op->json)
                for (const Draft::Difference &difference : comparison->differences())
                    since << difference.path;
            // Or the draft could be sent as a new item once more.
            right = comparison && op->draft->rebase(*comparison, since);
        }
        if (right) {
            m_vault->putItem(json);
            end(op, {Saved, {}, id});
            return;
        }
    }
    if (reply.kind == ApiReply::Locked || (reply.kind == ApiReply::Refused && !notFound(reply)))
        refuse(op, inPlainWords(reply));
    else if (isNew)
        lookForNew(op);
    else
        compare(op, reply.kind != ApiReply::Conflict);
}

// Reads the server's version and sets the draft against it. `unknown` if the
// draft may be what is there now.
void VaultChanges::compare(const Op &op, bool unknown) {
    fetch(op, op->outcome.id, [this, unknown](const Op &op, Fetched fetched) {
        const QString id = op->outcome.id;
        const Item *const item = m_vault->item(id);
        if (fetched == Gone) {
            end(op, {Refused, tr("This item is no longer in the vault, so your changes can't be saved to it."), id});
            return;
        }
        if (fetched == Failed || !item) {
            end(op, {unknown ? Unknown : Conflict,
                     unknown ? tr("No answer came, so your changes may or may not have been saved. They are kept here.")
                             : tr("This item was changed elsewhere, and that version could not be read. Your changes are kept here, unsaved."),
                     id});
            return;
        }
        const QJsonObject theirs = item->json();
        if (unknown && theirs.value("revisionDate") == op->json.value("revisionDate")) {
            end(op, {Refused, tr("Your changes did not reach the server. They are kept here: save again."), id});
            return;
        }
        Outcome outcome{Conflict, tr("This item was changed elsewhere since you opened it."), id};
        if (Draft *const draft = op->draft) {
            outcome.comparison = draft->compare(theirs);
            if (!outcome.comparison) {
                outcome.message = tr("This item was changed elsewhere in a way that can't be compared with your changes, so nothing was saved.");
            } else if (outcome.comparison->differences().isEmpty()) {
                // Nobody disagrees. If nothing is left to save, it was saved.
                if (draft->rebase(*outcome.comparison, {}) && !draft->dirty()) {
                    end(op, {Saved, {}, id});
                    return;
                }
                outcome.comparison = draft->compare(theirs);
            }
        }
        end(op, outcome);
    });
}

void VaultChanges::lookForNew(const Op &op) {
    m_vault->sync(during(op, [this](const Op &op, bool ok) {
        Outcome outcome = op->outcome;
        outcome.result = Unknown;
        outcome.looked = ok;
        outcome.message = tr("No answer came, so the new item may or may not have been saved. It is kept here.");
        const Item mine(op->json);
        if (ok)
            for (const Vault::Entry &entry : std::as_const(m_vault->m_entries))
                if (entry.item.type() == mine.type() && entry.item.name() == mine.name()
                    && !outcome.known.contains(entry.item.id()))
                    outcome.candidates << entry.item.id();
        end(op, outcome);
    }));
}

void VaultChanges::recheck(Draft *draft, const QStringList &known, Report report) {
    if (!draft || !m_vault->loaded()) {
        report({Unknown, tr("The vault has not been read yet."), {}, {}, known});
        return;
    }
    const QJsonObject json = draft->toJson();
    const QString id = Item(json).id();
    const Op op = begin(draft->isNew() ? QString("new:%1").arg(quintptr(draft)) : id, report);
    if (!op)
        return;
    op->sent = true; // before this
    op->draft = draft;
    op->json = json;
    op->outcome.id = id;
    op->outcome.known = known;
    if (draft->isNew())
        lookForNew(op);
    else
        compare(op, true);
}

// Folder and favourite

void VaultChanges::moveToFolder(const QString &id, const QString &folderId, Report report) {
    organise(id, "folderId", folderId, report);
}

void VaultChanges::setFavourite(const QString &id, bool on, Report report) {
    organise(id, "favorite", on, report);
}

// A save of the whole item, as `bw` has no other way.
void VaultChanges::organise(const QString &id, const QString &path, const QVariant &value, const Report &report) {
    if (const QString why = refusal(Organise, id); !why.isEmpty()) {
        report({Refused, why, id});
        return;
    }
    const Op op = begin(id, report);
    if (!op)
        return;
    if (!m_vault->m_stale.contains(id)) {
        sendOrganised(op, id, path, value);
        return;
    }
    fetch(op, id, [this, id, path, value](const Op &op, Fetched fetched) {
        if (fetched == Failed)
            refuse(op, tr("The item could not be read again, so nothing was changed."));
        else
            sendOrganised(op, id, path, value);
    });
}

void VaultChanges::sendOrganised(const Op &op, const QString &id, const QString &path, const QVariant &value) {
    QString why = refusal(Organise, id);
    if (why.isEmpty() && path == "folderId")
        why = folderProblem(value.toString());
    if (!why.isEmpty()) {
        refuse(op, why);
        return;
    }
    const std::unique_ptr<Draft> draft(Draft::edit(*m_vault->item(id)));
    if (!draft->set(path, value)) {
        refuse(op, tr("This item holds something unexpected, so it can't be changed here."));
        return;
    }
    if (!draft->dirty()) {
        end(op, {Saved, {}, id});
        return;
    }
    send(op, "PUT", pathTo("/object/item/", id), draft->toJson(),
         [this, id, path, value](const Op &op, const ApiReply &reply) {
             const QJsonObject json = reply.data.toObject();
             if (reply.kind == ApiReply::Ok && json.value("id") == id && !json.value("revisionDate").toString().isEmpty()) {
                 m_vault->putItem(json);
                 end(op, {Saved, {}, id});
             } else if (reply.kind == ApiReply::Conflict) {
                 fetch(op, id, [this, id](const Op &op, Fetched fetched) {
                     end(op, {Conflict,
                              fetched == Failed ? tr("This item was changed elsewhere, so nothing was done. Sync, then try again.")
                              : fetched == Gone ? tr("This item is no longer in the vault.")
                                                : tr("This item was changed elsewhere, so nothing was done. It is up to date now: try again."),
                              id});
                 });
             } else if (reply.kind == ApiReply::Locked || (reply.kind == ApiReply::Refused && !notFound(reply))) {
                 refuse(op, inPlainWords(reply));
             } else {
                 findOut(op, id, [path, value](const Item &item) {
                     return path == "favorite" ? item.favourite() == value.toBool() : item.folderId() == value.toString();
                 });
             }
         });
}

// The trash

void VaultChanges::trash(const QString &id, Report report) {
    if (const QString why = refusal(Organise, id); !why.isEmpty()) {
        report({Refused, why, id});
        return;
    }
    const Op op = begin(id, report);
    if (!op)
        return;
    send(op, "DELETE", pathTo("/object/item/", id), std::nullopt, [this, id](const Op &op, const ApiReply &reply) {
        const Item *const item = m_vault->item(id);
        if (reply.kind == ApiReply::Ok && item) {
            QJsonObject json = item->json();
            json.insert("deletedDate", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
            m_vault->putItem(json);
            m_vault->m_stale << id;
            end(op, {Saved, {}, id});
        } else if (reply.kind == ApiReply::Locked || (reply.kind == ApiReply::Refused && !notFound(reply))) {
            refuse(op, inPlainWords(reply));
        } else {
            findOut(op, id, &Item::trashed);
        }
    });
}

void VaultChanges::restore(const QString &id, Report report) {
    if (const QString why = refusal(Restore, id); !why.isEmpty()) {
        report({Refused, why, id});
        return;
    }
    const Op op = begin(id, report);
    if (!op)
        return;
    send(op, "POST", pathTo("/restore/item/", id), std::nullopt, [this, id](const Op &op, const ApiReply &reply) {
        const Item *const item = m_vault->item(id);
        if (reply.kind == ApiReply::Ok && item) {
            QJsonObject json = item->json();
            json.insert("deletedDate", QJsonValue());
            m_vault->putItem(json);
            m_vault->m_stale << id;
            end(op, {Saved, {}, id});
        } else if (reply.kind == ApiReply::Locked || (reply.kind == ApiReply::Refused && !notFound(reply))) {
            refuse(op, inPlainWords(reply));
        } else {
            findOut(op, id, [](const Item &item) { return !item.trashed(); });
        }
    });
}

// Looks first: it may have been restored elsewhere, and `bw` would delete it
// all the same.
void VaultChanges::deleteForever(const QString &id, Report report) {
    if (const QString why = refusal(DeleteForever, id); !why.isEmpty()) {
        report({Refused, why, id});
        return;
    }
    const Op op = begin(id, report);
    if (!op)
        return;
    fetch(op, id, [this, id](const Op &op, Fetched fetched) {
        if (fetched == Gone) {
            end(op, {Saved, {}, id});
            return;
        }
        const QString why = fetched == Failed ? tr("The item could not be read again, so nothing was changed.")
                                              : refusal(DeleteForever, id);
        if (!why.isEmpty()) {
            refuse(op, why);
            return;
        }
        send(op, "DELETE", pathTo("/object/item/", id) + "?permanent=true", std::nullopt,
             [this, id](const Op &op, const ApiReply &reply) {
                 if (reply.kind == ApiReply::Ok) {
                     m_vault->removeItem(id);
                     end(op, {Saved, {}, id});
                 } else if (reply.kind == ApiReply::Locked || (reply.kind == ApiReply::Refused && !notFound(reply))) {
                     refuse(op, inPlainWords(reply));
                 } else {
                     findOut(op, id, [](const Item &) { return false; }, true);
                 }
             });
    });
}

// Folders

void VaultChanges::createFolder(const QString &name, Report report) {
    const QString clean = cleanName(name);
    QString why = refusal();
    if (why.isEmpty() && clean.isEmpty())
        why = tr("A folder needs a name, also before and after each slash.");
    const auto &names = m_vault->m_folderNames;
    if (why.isEmpty() && std::any_of(names.begin(), names.end(), [&](const QString &other) { return plain(other) == plain(clean); }))
        why = tr("There is already a folder called %1.").arg(clean);
    if (!why.isEmpty()) {
        report({Refused, why, {}});
        return;
    }
    const Op op = begin(folderKey, report);
    if (!op)
        return;
    op->outcome.known = names.keys();
    send(op, "POST", "/object/folder", QJsonObject{{"name", clean}}, [this, clean](const Op &op, const ApiReply &reply) {
        const QString id = reply.data.toObject().value("id").toString();
        if (reply.kind == ApiReply::Ok && !id.isEmpty() && reply.data["name"] == clean && !op->outcome.known.contains(id)) {
            m_vault->putFolder(id, clean);
            end(op, {Saved, {}, id});
            return;
        }
        if (reply.kind == ApiReply::Locked || reply.kind == ApiReply::Refused) {
            refuse(op, inPlainWords(reply));
            return;
        }
        m_vault->sync(during(op, [this, clean](const Op &op, bool ok) {
            const auto &names = m_vault->m_folderNames;
            for (auto it = names.begin(); ok && it != names.end(); ++it) {
                if (it.value() == clean && !op->outcome.known.contains(it.key())) {
                    end(op, {Saved, {}, QString(it.key())});
                    return;
                }
            }
            end(op, {ok ? Refused : Unknown, ok ? tr("This was not done. Try again.")
                                                : tr("No answer came, so this may or may not have been done. Sync to see."), {}});
        }));
    });
}

void VaultChanges::deleteFolder(const QString &id, Report report) {
    QString why = refusal();
    if (why.isEmpty() && !m_vault->m_folderNames.contains(id))
        why = tr("That folder is no longer there.");
    if (!why.isEmpty()) {
        report({Refused, why, id});
        return;
    }
    const Op op = begin(folderKey, report);
    if (!op)
        return;
    send(op, "DELETE", pathTo("/object/folder/", id), std::nullopt, [this, id](const Op &op, const ApiReply &reply) {
        if (reply.kind == ApiReply::Ok) {
            m_vault->removeFolder(id);
            end(op, {Saved, {}, id});
            return;
        }
        if (reply.kind == ApiReply::Locked || (reply.kind == ApiReply::Refused && !notFound(reply))) {
            refuse(op, inPlainWords(reply));
            return;
        }
        m_vault->sync(during(op, [this, id](const Op &op, bool ok) {
            const bool there = m_vault->m_folderNames.contains(id);
            end(op, {!ok ? Unknown : there ? Refused : Saved,
                     !ok     ? tr("No answer came, so this may or may not have been done. Sync to see.")
                     : there ? tr("This was not done. Try again.")
                             : QString(),
                     id});
        }));
    });
}

// Syncs first: no server checks whether a folder was changed since, and there
// may be new subfolders.
void VaultChanges::renameFolder(const QString &id, const QString &name, Report report) {
    const QString before = m_vault->m_folderNames.value(id), clean = cleanName(name);
    QString why = refusal();
    if (why.isEmpty() && !m_vault->m_folderNames.contains(id))
        why = tr("That folder is no longer there.");
    if (why.isEmpty() && clean.isEmpty())
        why = tr("A folder needs a name, also before and after each slash.");
    if (why.isEmpty() && clean.startsWith(before + '/'))
        why = tr("A folder can't be put into itself.");
    if (!why.isEmpty()) {
        report({Refused, why, id});
        return;
    }
    const Op op = begin(folderKey, report);
    if (!op)
        return;
    op->outcome.id = id;
    if (clean == before) {
        end(op, {Saved, {}, id});
        return;
    }
    m_vault->sync(during(op, [this, id, before, clean](const Op &op, bool ok) {
        const auto &names = m_vault->m_folderNames;
        if (!ok || names.value(id) != before) {
            refuse(op, !ok                   ? tr("The folders could not be read again, so nothing was renamed.")
                       : names.contains(id) ? tr("This folder was renamed elsewhere. Look at it again first.")
                                            : tr("That folder is no longer there."));
            return;
        }
        QList<Rename> moves;
        bool twin = false;
        for (auto it = names.begin(); it != names.end(); ++it) {
            twin = twin || (it.key() != id && it.value() == before);
            if (it.value().startsWith(before + '/'))
                moves << Rename{it.key(), it.value(), clean + it.value().mid(before.size())};
        }
        if (twin)
            moves.clear();
        std::sort(moves.begin(), moves.end(), [](const Rename &a, const Rename &b) {
            return std::pair(a.from, a.id) < std::pair(b.from, b.id);
        });
        moves.prepend({id, before, clean});
        op->outcome.left = moves;
        nextRename(op);
    }));
}

void VaultChanges::finishRename(const QList<Rename> &left, Report report) {
    if (const QString why = refusal(); !why.isEmpty()) {
        report({Refused, why, {}, {}, {}, false, {}, {}, left});
        return;
    }
    const Op op = begin(folderKey, report);
    if (!op)
        return;
    op->outcome.left = left;
    m_vault->sync(during(op, [this](const Op &op, bool ok) {
        if (!ok) {
            stopRename(op, Refused, tr("The folders could not be read again."));
            return;
        }
        // What was deleted or renamed elsewhere since is left as it is.
        QList<Rename> still;
        for (const Rename &one : std::as_const(op->outcome.left)) {
            const QString now = m_vault->m_folderNames.value(one.id);
            if (now == one.to)
                op->outcome.renamed << one;
            else if (now == one.from)
                still << one;
        }
        op->outcome.left = still;
        nextRename(op);
    }));
}

void VaultChanges::nextRename(const Op &op) {
    if (op->outcome.left.isEmpty()) {
        op->outcome.result = Saved;
        end(op, op->outcome);
        return;
    }
    // Before each: nothing may end up with a name that another folder has.
    const auto &names = m_vault->m_folderNames;
    for (const Rename &one : std::as_const(op->outcome.left)) {
        for (auto it = names.begin(); it != names.end(); ++it) {
            const auto isIt = [&](const Rename &other) { return other.id == it.key(); };
            const auto &left = op->outcome.left, &done = op->outcome.renamed;
            if (plain(it.value()) == plain(one.to) && std::none_of(left.begin(), left.end(), isIt)
                && std::none_of(done.begin(), done.end(), isIt)) {
                stopRename(op, Refused, tr("There is already a folder called %1.").arg(one.to));
                return;
            }
        }
    }
    const Rename one = op->outcome.left.first();
    const auto done = [this](const Op &op) {
        if (m_running.value(op->key) != op)
            return; // locked by whoever was told of the new name
        op->outcome.renamed << op->outcome.left.takeFirst();
        nextRename(op);
    };
    send(op, "PUT", pathTo("/object/folder/", one.id), QJsonObject{{"name", one.to}},
         [this, one, done](const Op &op, const ApiReply &reply) {
             if (reply.kind == ApiReply::Ok && reply.data["id"] == one.id && reply.data["name"] == one.to) {
                 m_vault->putFolder(one.id, one.to);
                 done(op);
                 return;
             }
             if (reply.kind == ApiReply::Locked || (reply.kind == ApiReply::Refused && !notFound(reply))) {
                 stopRename(op, Refused, inPlainWords(reply));
                 return;
             }
             m_vault->sync(during(op, [this, one, done](const Op &op, bool ok) {
                 if (ok && m_vault->m_folderNames.value(one.id) == one.to)
                     done(op);
                 else
                     stopRename(op, ok ? Refused : Unknown,
                                ok ? tr("%1 was not renamed.").arg(one.from)
                                   : tr("No answer came, so %1 may or may not have been renamed.").arg(one.from));
             }));
         });
}

void VaultChanges::stopRename(const Op &op, Result result, const QString &why) {
    const auto &renamed = op->outcome.renamed, &left = op->outcome.left;
    QStringList lines{why};
    if (!renamed.isEmpty()) {
        QStringList done, open;
        for (const Rename &one : renamed)
            done << one.from + " → " + one.to;
        for (const Rename &one : left)
            open << one.from;
        lines << tr("Renamed: %1.").arg(done.join(", ")) << tr("Not renamed: %1.").arg(open.join(", "));
    }
    op->outcome.result = result;
    op->outcome.message = lines.join('\n');
    end(op, op->outcome);
}
