#include "editflow.h"

#include <QDateTime>
#include <QJsonArray>
#include <QLocale>
#include <utility>

#include "choicebox.h"
#include "conflict.h"
#include "editor.h"
#include "itemactions.h"
#include "vault.h"

EditFlow::EditFlow(Vault *vault, ChoiceBox *questions, Conflict *conflict, QObject *parent)
    : QObject(parent), m_vault(vault), m_questions(questions), m_conflict(conflict) {}

void EditFlow::forget() {
    ++m_reads;
    ++m_saves;
    m_reading.reset();
    m_doubt.reset();
    m_draft = nullptr;
    m_done = {};
    m_asking = false;
    m_conflict->forget();
}

QJsonValue EditFlow::doubt(const Draft *draft) const {
    if (!m_doubt || !draft || m_doubt->draft != draft)
        return {};
    const Attempt &attempt = m_doubt->attempt;
    return QJsonObject{{"known", QJsonArray::fromStringList(attempt.known)}, {"name", attempt.name}, {"type", attempt.type}};
}

void EditFlow::setDoubt(Draft *draft, const QJsonValue &doubt) {
    m_doubt.reset();
    if (!draft || !doubt.isObject())
        return;
    Attempt attempt{{}, doubt["name"].toString(), doubt["type"].toInt()};
    for (const QJsonValue &id : doubt["known"].toArray())
        attempt.known << id.toString();
    m_doubt = Doubt{draft, attempt};
}

// Into the form

void EditFlow::open(const QString &id, const QString &field) {
    if (m_reading && m_reading->id == id) {
        *m_reading = {id, field};
        emit said(tr("Reading the item…"), false);
        return;
    }
    m_reading = {id, field};
    emit said(tr("Reading the item…"), false);
    m_vault->changes()->startEdit(id, [self = QPointer<EditFlow>(this), read = ++m_reads](std::unique_ptr<Draft> draft,
                                                                                         const QString &message) {
        if (!self || self->m_reads != read)
            return;
        const Reading was = *std::exchange(self->m_reading, std::nullopt);
        emit self->changed();
        if (!self || !was.wanted)
            return;
        if (draft)
            emit self->ready(std::move(draft), was.field);
        else
            emit self->said(message, true);
    });
}

void EditFlow::giveUp() {
    if (m_reading)
        m_reading->wanted = false;
    emit changed();
}

// Back into the vault

void EditFlow::save(Draft *draft, Done done) {
    m_draft = draft;
    m_done = std::move(done);
    m_wasNew = draft->isNew();
    m_merges = 0;
    if (m_doubt && m_doubt->draft == draft) {
        // It may be there already: looks, and sends nothing.
        lookAgain();
        return;
    }
    m_doubt.reset();
    send();
}

void EditFlow::lookAgain() {
    if (m_vault->loaded()) {
        m_vault->changes()->recheck(m_draft, m_doubt->attempt, report(true));
        return;
    }
    // Back after a lock, and the vault could not be read since.
    m_vault->sync([self = QPointer<EditFlow>(this), save = ++m_saves](bool ok) {
        if (!self || self->m_saves != save || !self->m_draft || !self->m_doubt)
            return;
        if (ok && self->m_vault->loaded())
            self->lookAgain();
        else
            self->finish(false, tr("The vault could not be read, so your changes may or may not have been saved before. "
                                   "They are kept here. Saving again looks again."));
    });
}

void EditFlow::send() {
    if (!m_draft)
        return;
    if (!m_vault->offline() && m_vault->loaded()) {
        m_vault->changes()->save(m_draft, report(false));
        return;
    }
    // The connection may be back, or the vault can be read by now.
    m_vault->sync([self = QPointer<EditFlow>(this), save = ++m_saves](bool ok) {
        if (!self || self->m_saves != save || !self->m_draft)
            return;
        // Not VaultChanges' words, which say to sync: that can't be done from a form.
        if (ok && self->m_vault->loaded())
            self->send();
        else if (self->m_doubt) // which goes on until something is saved
            self->finish(false, tr("You are offline, so it was not saved again. The save before may still have arrived. "
                                   "Your changes are kept here."));
        else
            self->finish(false, (self->m_vault->offline() ? tr("You are offline, so nothing was saved.")
                                                          : tr("The vault could not be read, so nothing was saved."))
                                    + ' ' + tr("Saving again tries the connection. Your changes are kept here, unsaved."));
    });
}

VaultChanges::Report EditFlow::report(bool again) {
    return [self = QPointer<EditFlow>(this), save = ++m_saves, again](const VaultChanges::Outcome &outcome) {
        if (self && self->m_saves == save && self->m_draft)
            self->settle(outcome, again);
    };
}

// `again` if this only looked for what an earlier save did.
void EditFlow::settle(const VaultChanges::Outcome &outcome, bool again) {
    switch (outcome.result) {
    case VaultChanges::Saved: {
        const QPointer<EditFlow> self(this);
        m_doubt.reset();
        if (outcome.message.isEmpty() || m_wasNew)
            emit saved(outcome.id, m_wasNew);
        if (self)
            finish(true, outcome.message);
        break;
    }
    case VaultChanges::Conflict:
        merge(outcome.comparison, outcome.message);
        break;
    case VaultChanges::Refused:
        // A new item stays in doubt: this says nothing about the save before.
        if (!m_draft->isNew())
            m_doubt.reset();
        // The one before did not arrive, and saving was asked for just now.
        if (const Item *const now = again && !m_draft->isNew() ? m_vault->item(Item(m_draft->toJson()).id()) : nullptr;
            now && now->json().value("revisionDate") == m_draft->toJson().value("revisionDate"))
            send();
        else
            finish(false, outcome.message);
        break;
    case VaultChanges::Unknown:
        if (!m_draft->isNew()) {
            m_doubt = Doubt{m_draft, {}};
            finish(false, outcome.message);
            break;
        }
        m_doubt = Doubt{m_draft, outcome.attempt};
        if (outcome.looked && (again || !outcome.candidates.isEmpty()))
            askWhich(outcome.candidates);
        else
            finish(false, outcome.message + ' ' + tr("Saving again first looks whether it is there."));
        break;
    }
}

void EditFlow::merge(const std::optional<Draft::Comparison> &comparison, const QString &message, bool allowed) {
    const QString kept = tr("Your changes are kept here, unsaved.");
    if (!comparison) {
        finish(false, message);
        return;
    }
    // Shared, archived or in the trash since: no answer could be saved.
    if (const QString why = Editor::whyNot(Item(comparison->theirs())); !why.isEmpty()) {
        finish(false, tr("This item was changed elsewhere since you opened it.") + ' ' + why + ' ' + kept);
        return;
    }
    // Asked for before the form, but this version wants it only now.
    if (Item(comparison->theirs()).reprompt() && !Item(m_draft->toJson()).reprompt() && !allowed) {
        m_asking = true;
        m_passwordQuestion(Item(comparison->theirs()).id(),
                           [self = QPointer<EditFlow>(this), save = m_saves, comparison, message, kept](bool right) {
            if (!self || self->m_saves != save || !self->m_draft)
                return;
            self->m_asking = false;
            if (right)
                self->merge(comparison, message, true);
            else
                self->finish(false, tr("This item was changed elsewhere, and asks for your master password now. "
                                       "Without it nothing was shown or saved.") + ' ' + kept);
        });
        emit changed();
        return;
    }
    if (comparison->differences().isEmpty()) {
        if (++m_merges > 3)
            finish(false, tr("This item keeps changing elsewhere, so nothing was saved. Try again in a moment."));
        else
            rebase(*comparison, {});
        return;
    }
    QList<Draft::Difference> differences = comparison->differences();
    for (Draft::Difference &one : differences) {
        if (one.path != "folderId")
            continue;
        for (QString *side : {&one.mine, &one.theirs})
            *side = side->isEmpty() ? tr("No folder") : m_vault->hasFolder(*side) ? m_vault->folderName(*side)
                                                                                  : tr("A folder that is not here");
    }
    m_asking = true;
    m_conflict->ask(differences,
                    [this, comparison](const QStringList &keepMine) {
                        m_asking = false;
                        m_merges = 0;
                        rebase(*comparison, keepMine);
                    },
                    [this, kept] { finish(false, tr("Nothing was saved.") + ' ' + kept); });
    emit changed();
}

void EditFlow::rebase(const Draft::Comparison &comparison, const QStringList &keepMine) {
    if (!m_draft)
        return;
    if (!m_draft->rebase(comparison, keepMine)) {
        finish(false, tr("Nothing was saved, as the form was changed meanwhile. Save again."));
        return;
    }
    m_doubt.reset(); // it is an edit of that item now
    if (const QString why = Editor::whyNot(Item(m_draft->toJson())); !why.isEmpty())
        finish(false, why + ' ' + tr("Your changes are kept here, unsaved."));
    else if (m_draft->dirty())
        send();
    else // what is there is what this would send: an earlier save, or theirs was taken
        settle({VaultChanges::Saved, comparison.differences().isEmpty() ? QString() : tr("Nothing of yours was left to save."),
                Item(m_draft->toJson()).id()}, false);
}

// A new item whose save had no answer.
void EditFlow::askWhich(const QStringList &candidates) {
    QStringList options;
    for (const QString &id : candidates) {
        const Item *const item = m_vault->item(id);
        QStringList about{item->name(), item->subtitle(), m_vault->folderName(item->folderId())};
        const QDateTime made = QDateTime::fromString(item->json().value("creationDate").toString(), Qt::ISODateWithMs);
        if (made.isValid())
            about << QLocale().toString(made.toLocalTime(), QLocale::ShortFormat);
        about.removeAll(QString());
        options << tr("It is this one: %1").arg(ItemActions::oneLine(about.join(", ")));
    }
    const int none = int(options.size());
    options << (candidates.isEmpty() ? tr("Save it again, though that may make a second item")
                                     : tr("It is none of these: save it again, though that may make a second item"))
            << tr("Go back to the form");
    m_asking = true;
    m_questions->ask({tr("Was it saved?"),
                      candidates.isEmpty()
                          ? tr("No answer came when this new item was saved. It is not in the vault now, but may still turn up.")
                          : tr("No answer came when this new item was saved, and something with its name has turned up since."),
                      options, none + 1,
                      [this, candidates, none](int answer) {
                          m_asking = false;
                          if (answer < none) {
                              isThisOne(candidates[answer]);
                          } else if (answer == none) {
                              send(); // this once; the doubt stays until something is saved
                          } else {
                              finish(false, tr("It is not known whether this item was saved. It is kept here."));
                          }
                      },
                      [this] { finish(false, tr("It is not known whether this item was saved. It is kept here.")); }});
    emit changed();
}

void EditFlow::isThisOne(const QString &id) {
    const Item *const item = m_vault->item(id);
    if (!m_draft)
        return;
    if (!item)
        finish(false, tr("The item is no longer here."));
    else
        merge(m_draft->compare(item->json()),
              tr("That item can't be compared with this one, so nothing was saved.") + ' '
                  + tr("Your changes are kept here, unsaved."));
}

void EditFlow::finish(bool saved, QString message) {
    if (!saved && m_vault->loginEnded()) {
        if (const QString note = m_vault->loginNote(); !message.contains(note))
            message += ' ' + note;
        message += ' ' + tr("That loses the unsaved changes in this form, so copy what you need of them first.");
    }
    ++m_saves;
    m_asking = false;
    m_draft = nullptr;
    if (const Done done = std::exchange(m_done, {}))
        done(saved, message);
}
