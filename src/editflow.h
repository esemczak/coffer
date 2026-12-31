#pragma once

#include <QObject>
#include <QPointer>
#include <functional>
#include <memory>
#include <optional>

#include "vaultchanges.h"

class ChoiceBox;
class Conflict;
class Vault;

// How an item gets into the form and back into the vault: reads it again
// first, and after a save asks what only a person can decide. What was typed is
// never dropped here, and nothing is sent a second time unless somebody said so.
class EditFlow : public QObject {
    Q_OBJECT

public:
    using Done = std::function<void(bool saved, const QString &message)>;

    // All three must outlive this.
    EditFlow(Vault *vault, ChoiceBox *questions, Conflict *conflict, QObject *parent = nullptr);

    // Asks for the master password for this item's id, and tells whether it was
    // right. Must be set before anything is saved.
    using PasswordQuestion = std::function<void(const QString &, std::function<void(bool)>)>;
    void setPasswordQuestion(PasswordQuestion question) { m_passwordQuestion = std::move(question); }

    // Reads the item, and then ready() or said() follows, unless it is given
    // up first. Again for the same item while it is read, that goes on.
    void open(const QString &id, const QString &field);
    void giveUp();
    bool reading() const { return m_reading && m_reading->wanted; }

    // The form's saver. Conflicts are asked about before `done` is called.
    void save(Draft *draft, Done done);
    // One of the questions is there, so nothing is being saved just now.
    bool asking() const { return m_asking; }

    // Whether it is unknown if this draft was saved: null if not, or what the
    // next save needs to find out. And that again, for the draft restored from
    // the one it was asked of.
    QJsonValue doubt(const Draft *draft) const;
    void setDoubt(Draft *draft, const QJsonValue &doubt);

    // For locking: every answer still to come does nothing.
    void forget();

signals:
    void changed();
    void ready(std::shared_ptr<Draft> draft, const QString &field);
    void said(const QString &message, bool refused);
    void saved(const QString &id, bool isNew);

private:
    // What is known of a new item whose save had no answer: recheck()'s.
    using Attempt = VaultChanges::Attempt;
    struct Doubt {
        QPointer<Draft> draft;
        Attempt attempt;
    };
    struct Reading {
        QString id, field;
        bool wanted = true;
    };

    void lookAgain();
    void send();
    VaultChanges::Report report(bool again);
    void settle(const VaultChanges::Outcome &outcome, bool again);
    void merge(const std::optional<Draft::Comparison> &comparison, const QString &message, bool allowed = false);
    void rebase(const Draft::Comparison &comparison, const QStringList &keepMine);
    void askWhich(const QStringList &candidates);
    void isThisOne(const QString &id);
    void finish(bool saved, const QString &message);

    Vault *const m_vault;
    ChoiceBox *const m_questions;
    Conflict *const m_conflict;
    PasswordQuestion m_passwordQuestion;

    int m_reads = 0, m_saves = 0; // raised by each, so a late answer finds none
    std::optional<Reading> m_reading;
    std::optional<Doubt> m_doubt;

    QPointer<Draft> m_draft; // being saved
    Done m_done;
    bool m_wasNew = false, m_asking = false;
    int m_merges = 0; // made without asking, since somebody last said to save
};
