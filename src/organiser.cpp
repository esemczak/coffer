#include "organiser.h"

#include <QPointer>
#include <memory>
#include <utility>

#include "choicebox.h"
#include "folderpicker.h"
#include "itemactions.h"
#include "namebox.h"
#include "terminallog.h"
#include "vault.h"

using Outcome = VaultChanges::Outcome;

Organiser::Organiser(Vault *vault, TerminalLog *terminal, ChoiceBox *questions, FolderPicker *picker, NameBox *names,
                     QObject *parent)
    : QObject(parent), m_vault(vault), m_terminal(terminal), m_questions(questions), m_picker(picker), m_names(names) {}

void Organiser::forget() {
    ++m_epoch;
    m_running = m_trashing = 0;
    m_trashed.clear();
}

void Organiser::begin() {
    emit said(tr("Saving…"), false);
}

Organiser::Report Organiser::track(Report then) {
    ++m_running;
    emit changed();
    const auto returned = std::make_shared<bool>(false);
    QMetaObject::invokeMethod(this, [returned] { *returned = true; }, Qt::QueuedConnection);
    return [self = QPointer<Organiser>(this), epoch = m_epoch, returned, then](const Outcome &outcome) {
        if (!self || self->m_epoch != epoch)
            return;
        --self->m_running;
        self->m_asynchronous = *returned;
        then(outcome);
        if (self)
            emit self->changed();
    };
}

void Organiser::fail(const QString &message) {
    emit said(message, true);
    if (m_asynchronous)
        emit failed(message);
}

bool Organiser::refuse(const QString &why) {
    if (!why.isEmpty())
        emit said(why, true);
    return !why.isEmpty();
}

bool Organiser::gone(const QString &folderId) {
    return !m_vault->hasFolder(folderId) && refuse(tr("That folder is no longer there."));
}

QString Organiser::quoted(const QString &itemId) const {
    const Item *const item = m_vault->item(itemId);
    const QString name = item ? ItemActions::oneLine(item->name()) : QString();
    return tr("“%1”").arg(name.isEmpty() ? tr("No name") : name);
}

// Items

void Organiser::toggleFavourite(const QString &id) {
    if (refuse(m_vault->changes()->refusal(VaultChanges::Organise, id)))
        return;
    const bool on = !m_vault->item(id)->favourite();
    begin();
    m_vault->changes()->setFavourite(id, on, track([this, on](const Outcome &outcome) {
        if (outcome.result != VaultChanges::Saved)
            return fail(outcome.message);
        emit worked();
        emit said(on ? tr("Made a favourite.") : tr("No longer a favourite."), false);
    }));
}

void Organiser::move(const QString &id) {
    VaultChanges *const changes = m_vault->changes();
    if (refuse(changes->refusal(VaultChanges::Organise, id)))
        return;
    m_picker->ask({tr("Move %1 to").arg(quoted(id)), m_vault->item(id)->folderId(),
                   [this, id, changes](const QString &folderId) {
                       begin();
                       changes->moveToFolder(id, folderId, track([this, id](const Outcome &outcome) {
                           if (outcome.result != VaultChanges::Saved)
                               return fail(outcome.message);
                           m_terminal->itemMoved(id);
                           emit worked();
                           const Item *const item = m_vault->item(id);
                           const QString folder = item ? m_vault->folderName(item->folderId()) : QString();
                           emit said(folder.isEmpty() ? tr("Moved out of its folder.")
                                                      : tr("Moved to %1.").arg(ItemActions::oneLine(folder)), false);
                       }));
                   },
                   [id, changes] { return changes->refusal(VaultChanges::Organise, id); }});
}

void Organiser::trash(const QString &id) {
    const Item *const item = m_vault->item(id);
    if (item && item->trashed() && m_vault->changes()->refusal().isEmpty()) {
        refuse(tr("This item is in the trash already. D deletes it for ever."));
        return;
    }
    if (refuse(m_vault->changes()->refusal(VaultChanges::Organise, id)))
        return;
    begin();
    ++m_trashing;
    m_vault->changes()->trash(id, track([this, id](const Outcome &outcome) {
        --m_trashing;
        if (outcome.result != VaultChanges::Saved)
            return fail(outcome.message);
        m_trashed = id;
        m_terminal->itemTrashed(id);
        emit worked();
        emit said(tr("Moved to the trash. u brings it back."), false);
    }));
}

void Organiser::undoTrash() {
    if (m_trashing > 0) // or an earlier one would come back
        refuse(tr("The last change is still being saved. Wait a moment."));
    else if (m_trashed.isEmpty())
        refuse(tr("There is nothing to undo. u brings back what dd moved to the trash."));
    else
        bringBack(m_trashed, true);
}

void Organiser::restore(const QString &id) {
    bringBack(id, false);
}

void Organiser::bringBack(const QString &id, bool undo) {
    if (refuse(m_vault->changes()->refusal(VaultChanges::Restore, id))) {
        const Item *const item = m_vault->item(id);
        if (id == m_trashed && m_vault->loaded() && (!item || !item->trashed()))
            m_trashed.clear(); // there is nothing left to undo
        return;
    }
    begin();
    m_vault->changes()->restore(id, track([this, id, undo](const Outcome &outcome) {
        if (outcome.result != VaultChanges::Saved)
            return fail(outcome.message);
        if (id == m_trashed)
            m_trashed.clear();
        m_terminal->itemRestored(id);
        emit worked();
        emit said(tr("Restored."), false);
        if (undo)
            emit itemBack(id);
    }));
}

void Organiser::deleteForever(const QString &id, std::function<bool()> allowed) {
    if (refuse(m_vault->changes()->refusal(VaultChanges::DeleteForever, id)))
        return;
    m_questions->ask({tr("Delete for ever?"), tr("%1 will be gone from your vault, and nothing brings it back.").arg(quoted(id)),
                      {tr("Keep it"), tr("Delete for ever")}, 0, [this, id, allowed](int answer) {
                          if (answer != 1)
                              return;
                          if (!allowed()) {
                              refuse(tr("The item was changed. Try again."));
                              return;
                          }
                          begin();
                          m_vault->changes()->deleteForever(id, track([this, id](const Outcome &outcome) {
                              if (outcome.result != VaultChanges::Saved)
                                  return fail(outcome.message);
                              if (id == m_trashed)
                                  m_trashed.clear();
                              emit worked();
                              emit said(tr("Deleted for ever."), false);
                          }));
                      }});
}

// Folders

void Organiser::createFolder(const QString &name, std::function<void(const QString &, const QString &)> done) {
    m_vault->changes()->createFolder(name, track([this, done](const Outcome &outcome) {
        const bool made = outcome.result == VaultChanges::Saved;
        if (made) {
            m_terminal->folderMade(outcome.id);
            emit worked();
        }
        done(made ? outcome.id : QString(), outcome.message);
    }));
}

void Organiser::newFolder(const QString &inside) {
    if (refuse(m_vault->changes()->refusal()))
        return;
    const QString start = inside.isEmpty() ? QString() : inside + '/';
    m_names->ask({tr("New folder"), tr("A slash puts it inside another folder, as in Work/Servers."), start, int(start.size()),
                  [this](const QString &name) {
                      createFolder(name, [this, asked = m_names->number()](const QString &id, const QString &problem) {
                          const bool there = m_names->number() == asked; // or somebody went on without it
                          if (id.isEmpty()) {
                              there ? m_names->fail(problem) : fail(problem);
                              return;
                          }
                          emit said(tr("Folder made."), false);
                          if (there) {
                              m_names->close();
                              emit folderMade(id);
                          }
                      });
                  }});
}

void Organiser::renameFolder(const QString &id) {
    if (refuse(m_vault->changes()->refusal()) || gone(id))
        return;
    const QString before = m_vault->folderName(id);
    const bool parent = !m_vault->foldersInside(id).isEmpty();
    m_names->ask({tr("Rename folder"), parent ? tr("Its subfolders are renamed with it.") : QString(), before,
                  int(before.lastIndexOf('/')) + 1, [this, id, before](const QString &name) {
                      if (m_vault->hasFolder(id) && m_vault->folderName(id) != before) {
                          m_names->fail(tr("This folder was renamed elsewhere. It is called %1 now.").arg(m_vault->folderName(id)));
                          return;
                      }
                      m_vault->changes()->renameFolder(id, name, track([this, id, asked = m_names->number()](const Outcome &outcome) {
                          const bool there = m_names->number() == asked;
                          if (outcome.result != VaultChanges::Saved && outcome.renamed.isEmpty()) {
                              there ? m_names->fail(outcome.message) : fail(outcome.message);
                              return;
                          }
                          if (there)
                              m_names->close();
                          renamed(id, outcome, false);
                      }));
                  }});
}

// Done, or stopped on the way: then it can go on.
void Organiser::renamed(const QString &id, const Outcome &outcome, bool goingOn) {
    for (const VaultChanges::Rename &one : outcome.renamed)
        if (one.id == id)
            m_terminal->folderRenamed(id);
    if (!outcome.renamed.isEmpty())
        emit folderRenamed(id);
    if (outcome.result == VaultChanges::Saved) {
        emit worked();
        emit said(tr("Folder renamed."), false);
        return;
    }
    QString text = outcome.message;
    if (goingOn && outcome.renamed.isEmpty()) {
        QStringList left;
        for (const VaultChanges::Rename &one : outcome.left)
            left << one.from;
        text += '\n' + tr("Not renamed: %1.").arg(left.join(", "));
    }
    emit said(tr("Not all of it was renamed."), true);
    m_questions->ask({tr("The renaming stopped"), text, {tr("Leave it so"), tr("Go on renaming")}, 0,
                      [this, id, left = outcome.left](int answer) {
                          if (answer != 1)
                              return;
                          begin();
                          m_vault->changes()->finishRename(left, track([this, id](const Outcome &outcome) {
                              renamed(id, outcome, true);
                          }));
                      }});
}

void Organiser::deleteFolder(const QString &id) {
    if (refuse(m_vault->changes()->refusal()) || gone(id))
        return;
    const QString name = m_vault->folderName(id);
    QStringList text{tr("The folder “%1” will be deleted. The items in it stay, and are in no folder then.").arg(name)};
    const QStringList inside = m_vault->foldersInside(id);
    if (!inside.isEmpty())
        text << tr("Its subfolders stay too: %1.").arg(inside.join(", "));
    m_questions->ask({tr("Delete folder?"), text.join("\n\n"), {tr("Keep it"), tr("Delete the folder")}, 0,
                      [this, id, name](int answer) {
                          if (answer != 1 || gone(id))
                              return;
                          if (m_vault->folderName(id) != name) {
                              refuse(tr("This folder was renamed elsewhere. It is called %1 now.").arg(m_vault->folderName(id)));
                              return;
                          }
                          begin();
                          m_vault->changes()->deleteFolder(id, track([this, id](const Outcome &outcome) {
                              if (outcome.result != VaultChanges::Saved)
                                  return fail(outcome.message);
                              emit worked();
                              emit said(tr("Folder deleted. Its items are in no folder now."), false);
                              emit folderGone(id);
                          }));
                      }});
}
