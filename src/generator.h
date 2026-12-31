#pragma once

#include <QObject>
#include <functional>

#include "listkeys.h"
#include "vaultapi.h"

// The panel that has `bw` make a password. What it made is a secret: dots until
// shown, and nothing uses it until somebody says so.
class Generator : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(int row READ row NOTIFY changed) // the Row with the cursor
    Q_PROPERTY(int length READ length NOTIFY changed)
    Q_PROPERTY(bool uppercase READ uppercase NOTIFY changed)
    Q_PROPERTY(bool lowercase READ lowercase NOTIFY changed)
    Q_PROPERTY(bool digits READ digits NOTIFY changed)
    Q_PROPERTY(bool symbols READ symbols NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)      // there is one to use
    Q_PROPERTY(bool shown READ shown NOTIFY changed)
    Q_PROPERTY(QString password READ drawn NOTIFY changed) // as it may be seen now
    Q_PROPERTY(QString message READ message NOTIFY changed)

public:
    enum Row { Length, Uppercase, Lowercase, Digits, Symbols, Another, Use };
    Q_ENUM(Row)
    static constexpr int shortest = 5, longest = 128;

    // `api` must outlive this.
    explicit Generator(VaultApi *api, QObject *parent = nullptr);

    // Makes the first one at once. `use` gets the one that is chosen.
    void start(std::function<void(const QString &)> use);
    Q_INVOKABLE void close(); // forgets what was made
    void forget();            // the choices too

    Q_INVOKABLE void press(int key, int modifiers, const QString &text, bool repeated);
    Q_INVOKABLE void click(int row);
    Q_INVOKABLE void changeLength(int by);
    Q_INVOKABLE void toggleShown();

    bool isOpen() const { return bool(m_use); }
    int row() const { return m_row; }
    int length() const { return m_length; }
    bool uppercase() const { return m_sets[0]; }
    bool lowercase() const { return m_sets[1]; }
    bool digits() const { return m_sets[2]; }
    bool symbols() const { return m_sets[3]; }
    bool ready() const { return !m_password.isEmpty(); }
    bool shown() const { return m_shown; }
    QString drawn() const;
    QString message() const { return m_message; }

signals:
    void changed();

private:
    void moveTo(int row);
    void activate();
    void toggleSet(int set);
    void make();

    VaultApi *const m_api;
    std::function<void(const QString &)> m_use;
    int m_row = Length;
    int m_length = 20;
    bool m_sets[4] = {true, true, true, true};
    int m_asked = 0; // raised by each request and by close(), so only the last answers
    bool m_shown = false;
    ListKeys m_keys;
    QString m_password, m_message;
};
