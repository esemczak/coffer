#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>

#include "draft.h"

class Vault;
class VaultApi;
struct ApiReply;

// Everything that changes the vault, reached through Vault::changes(). What
// may not be changed is refused here, whatever the window offers. Nothing here
// is ever logged, and nothing is ever sent twice by itself.
//
// Every edit of a login through `bw`, moving it and making it a favourite
// included, sets its "Auto-fill on page load" back to the default: `bw serve`
// has no narrower way, and shows nothing of that choice. Trash, restore and
// folder changes leave it alone.
//
// An item with master password re-prompt is not known here to have been asked
// for: the caller asks before it edits or deletes one.
class VaultChanges : public QObject {
    Q_OBJECT

public:
    enum Result {
        Saved,    // done, and the vault shows it
        Conflict, // not done: the item was changed elsewhere since
        Refused,  // not done
        Unknown,  // it may have been done, and looking didn't tell
    };
    struct Rename {
        QString id, from, to; // whole names, such as "Work/Servers"
    };
    // What recheck() needs to find a new item again. No secrets.
    struct Attempt {
        QStringList known; // the ids there were before
        QString name;      // as it was sent
        int type = 0;
    };
    struct Outcome {
        Result result = Unknown;
        QString message; // why it isn't Saved, in plain words fit to show
        QString id;      // of the item or folder, a new one too

        // For a Conflict of save(). Without one the two can't be compared, and
        // nothing may be saved.
        std::optional<Draft::Comparison> comparison = {};

        // For an Unknown of a new item. If `looked`, the vault was read again
        // since, and `candidates` are the items of that type that were not
        // there before and have the name that was sent, or the draft's now.
        Attempt attempt = {};
        bool looked = false;
        QStringList candidates = {};

        // For renaming a folder: what was done, and what was not. If Unknown,
        // the first of `left` is the one in doubt.
        QList<Rename> renamed = {}, left = {};
    };
    // Runs once, possibly before the function returns, but not after this is
    // gone. It may delete the vault. Locking ends whatever is under way, as
    // Unknown if anything had been sent, before Vault::clear() returns.
    using Report = std::function<void(const Outcome &)>;

    // Both must outlive this.
    VaultChanges(VaultApi *api, Vault *vault);
    ~VaultChanges() override;

    // Off until told otherwise.
    void setEditingEnabled(bool on);
    bool editingEnabled() const { return m_enabled; }

    // Whether something is being done to this item, or to any; "folders" is
    // for the folders. Then nothing else can be done to it.
    bool busy(const QString &id = {}) const;

    // Why this can't be done to the item now, or empty if it can.
    enum Action { Edit, Organise, Restore, DeleteForever }; // Organise: move, favourite and trash
    QString refusal(Action action, const QString &id) const;
    // The same for a new item or folder.
    QString refusal() const;

    // Syncs, and hands over a draft of the item as it is then. Null with a
    // reason if it can't be edited.
    void startEdit(const QString &id, std::function<void(std::unique_ptr<Draft>, QString message)> done);

    // Saves a draft from startEdit() or Draft::create(). Until the report the
    // draft can't be changed: its changing functions return false. It may be
    // deleted. The same goes for recheck().
    //
    // Saved: the draft is now the saved item. It is still dirty() if the server
    // did not take all of it.
    // Conflict: ask about the differences, rebase() the draft, and save again,
    // which may conflict again. With no differences there is nothing to ask,
    // unless theirs has the re-prompt on and the draft hasn't: then ask for the
    // master password before showing or taking anything of it.
    // Refused, Unknown: the draft is as it was.
    // Unknown for a new item: ask whether one of the candidates is it. If so,
    // compare() and rebase() the draft with that; if not, save it again.
    void save(Draft *draft, Report report);
    // After an Unknown: finds out, sending nothing that changes the vault. For
    // use after unlocking again, or once online. `attempt` is the outcome's, for
    // an item that was there already it can be empty.
    void recheck(Draft *draft, const Attempt &attempt, Report report);

    // `folderId` is empty for no folder. A Conflict here is a "try again".
    void moveToFolder(const QString &id, const QString &folderId, Report report);
    void setFavourite(const QString &id, bool on, Report report);
    void trash(const QString &id, Report report);
    void restore(const QString &id, Report report); // from the trash, so also to undo trash()
    void deleteForever(const QString &id, Report report); // only from the trash

    void createFolder(const QString &name, Report report);
    // Takes the subfolders along, one save each, and stops at the first that
    // fails. `name` is the whole new name. If another folder has the very same
    // name as this one, the subfolders stay with that.
    void renameFolder(const QString &id, const QString &name, Report report);
    // Goes on with what an earlier outcome had `left`.
    void finishRename(const QList<Rename> &left, Report report);
    // Its items stay, in no folder. Its subfolders stay too.
    void deleteFolder(const QString &id, Report report);

    // Ends whatever is under way, as locking does; Vault::clear() does it too.
    void clear();

signals:
    void busyChanged();

private:
    friend class Vault;
    struct Operation;
    using Op = std::shared_ptr<Operation>;
    enum Fetched { Found, Gone, Failed };

    // The draft can't be changed from hold() to release(), at the report.
    static void hold(const Op &op, Draft *draft);
    static void release(const Op &op);
    static bool rebaseHeld(const Op &op, const Draft::Comparison &comparison);

    // Null, and reported, if something is being done to the same already, or if
    // it was locked by whoever was told of this. `prepare` runs before anyone is.
    Op begin(const QString &key, const Report &report, const std::function<void(const Op &)> &prepare = {});
    void end(const Op &op, Outcome outcome);
    void refuse(const Op &op, const QString &message) { end(op, {Refused, message, {}}); }
    // The callback, dropped once the operation is over. It gets the operation
    // and must not hold it: that would keep secrets past a lock.
    template <typename F> auto during(const Op &op, F callback);

    void send(const Op &op, const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
              std::function<void(const Op &, const ApiReply &)> then);
    // Syncs, waits until `bw` has settled, then reads this one item again.
    void fetch(const Op &op, const QString &id, std::function<void(const Op &, Fetched)> then);
    // Finds out how a change to one item went: it was made if `isDone` says so
    // or, with `goneIsDone`, if the item is no more.
    void findOut(const Op &op, const QString &id, std::function<bool(const Item &)> isDone, bool goneIsDone = false);

    void saved(const Op &op, const ApiReply &reply);
    void compare(const Op &op, bool unknown);
    void lookForNew(const Op &op);
    void organise(const QString &id, const QString &path, const QVariant &value, const Report &report);
    void sendOrganised(const Op &op, const QString &id, const QString &path, const QVariant &value);
    void nextRename(const Op &op);
    void stopRename(const Op &op, Result result, const QString &why);

    QString folderProblem(const QString &folderId) const;
    QString whyNot(Action action, const Item &item) const;

    VaultApi *const m_api;
    Vault *const m_vault;
    bool m_enabled = false;
    QHash<QString, Op> m_running; // by what they change
};
