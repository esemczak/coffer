#pragma once

#include <QObject>
#include <functional>

#include "vaultchanges.h"

class ChoiceBox;
class FolderPicker;
class NameBox;
class TerminalLog;
class Vault;

// What the keys do to items and folders as a whole: folder, favourite and
// trash, and making, renaming and deleting folders. Each goes by the id it was
// begun with, whatever a sync does meanwhile. Asking for the master password
// where an item wants it is up to the caller.
class Organiser : public QObject {
    Q_OBJECT

public:
    // All must outlive this.
    Organiser(Vault *vault, TerminalLog *terminal, ChoiceBox *questions, FolderPicker *picker, NameBox *names,
              QObject *parent = nullptr);

    void toggleFavourite(const QString &id);
    void move(const QString &id); // asks where to
    void trash(const QString &id);
    void undoTrash(); // of the last one
    void restore(const QString &id);
    // Asks first. `allowed` says whether it still may once that is answered.
    void deleteForever(const QString &id, std::function<bool()> allowed);

    void newFolder(const QString &inside); // the whole name of the folder around it, or empty
    void renameFolder(const QString &id);
    void deleteFolder(const QString &id); // asks first
    // For the picker.
    void createFolder(const QString &name, std::function<void(const QString &id, const QString &problem)> done);

    bool running() const { return m_running > 0; }
    // For locking: every answer still to come does nothing.
    void forget();

signals:
    void changed();
    void said(const QString &message, bool refused);
    // One that ran for a while did not work: this should stay in sight.
    void failed(const QString &message);
    void worked();
    void itemBack(const QString &id); // from the trash, by undo
    void folderMade(const QString &id); // by the question for its name
    void folderRenamed(const QString &id);
    void folderGone(const QString &id);

private:
    using Report = VaultChanges::Report;

    // Counts it as running until its answer, and drops one that comes after a lock.
    Report track(Report then);
    void begin(); // "Saving…"
    void fail(const QString &message);
    bool refuse(const QString &why); // true if there is a reason
    bool gone(const QString &folderId);
    QString quoted(const QString &itemId) const;
    void bringBack(const QString &id, bool undo);
    void renamed(const QString &id, const VaultChanges::Outcome &outcome, bool goingOn);

    Vault *const m_vault;
    TerminalLog *const m_terminal;
    ChoiceBox *const m_questions;
    FolderPicker *const m_picker;
    NameBox *const m_names;
    int m_epoch = 0; // raised by forget()
    int m_running = 0, m_trashing = 0;
    bool m_asynchronous = false; // the answer being handled did not come at once
    QString m_trashed; // the last one
};
