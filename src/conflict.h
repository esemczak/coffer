#pragma once

#include <QObject>
#include <functional>

#include "draft.h"
#include "listkeys.h"
#include "models.h"

// The question after a save that came too late: for each difference mine or
// theirs, or one of the two for all. Nothing is chosen until somebody does,
// and every secret is dots until shown.
class Conflict : public QObject {
    Q_OBJECT
    // Roles: key, label, mine, theirs, side (a Side), secret, hidden,
    // wholeList, lostKeepingMine and lostKeepingTheirs (empty, or a line for
    // each row that the choice loses).
    Q_PROPERTY(RowModel *rows READ rows CONSTANT)
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    // Where the cursor is: a difference or, after these, an Answer.
    Q_PROPERTY(int row READ row NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed) // of the differences
    Q_PROPERTY(bool secrets READ secrets NOTIFY changed) // there are any
    Q_PROPERTY(bool shown READ shown NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)

public:
    enum Side { Neither, Mine, Theirs };
    Q_ENUM(Side)
    enum Answer { SaveChoices, KeepMine, TakeTheirs };
    Q_ENUM(Answer)

    explicit Conflict(QObject *parent = nullptr);

    // `chosen` gets the paths to keep mine of.
    void ask(const QList<Draft::Difference> &differences, std::function<void(const QStringList &)> chosen,
             std::function<void()> dismissed);
    // Without an answer to anybody, for locking.
    void forget();

    Q_INVOKABLE void press(int key, int modifiers, const QString &text, bool repeated);
    Q_INVOKABLE void choose(int row, int side);
    Q_INVOKABLE void answer(int answer);
    Q_INVOKABLE void toggleShown();
    Q_INVOKABLE void dismiss();

    RowModel *rows() { return &m_rows; }
    bool isOpen() const { return !m_differences.isEmpty(); }
    int row() const { return m_row; }
    int count() const { return int(m_differences.size()); }
    bool secrets() const;
    bool shown() const { return m_shown; }
    QString message() const { return m_message; }

signals:
    void changed();
    void scrolled(int halfPages);

private:
    void moveTo(int row);
    void update();

    RowModel m_rows;
    QList<Draft::Difference> m_differences;
    QList<Side> m_sides;
    std::function<void(const QStringList &)> m_chosen;
    std::function<void()> m_dismissed;
    ListKeys m_keys;
    int m_row = 0;
    bool m_shown = false;
    QString m_message;
};
