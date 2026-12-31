#pragma once

#include <QObject>
#include <QSettings>

// What the app remembers between runs, in ~/.config/coffer. Never a secret.
class Settings : public QObject {
    Q_OBJECT
    Q_PROPERTY(int idleMinutes READ idleMinutes WRITE setIdleMinutes NOTIFY changed)
    Q_PROPERTY(QString server READ server WRITE setServer NOTIFY changed)
    Q_PROPERTY(QString email READ email WRITE setEmail NOTIFY changed)
    Q_PROPERTY(bool editingEnabled READ editingEnabled WRITE setEditingEnabled NOTIFY changed)
    Q_PROPERTY(bool effects READ effects WRITE setEffects NOTIFY changed)
    Q_PROPERTY(bool terminal READ terminal WRITE setTerminal NOTIFY changed)

public:
    explicit Settings(const QString &file = {}, QObject *parent = nullptr);

    int idleMinutes() const; // from 1 to 1440
    QString server() const { return m_file.value("server").toString(); } // empty before the first login
    QString email() const { return m_file.value("email").toString(); }
    bool editingEnabled() const { return m_file.value("editingEnabled", false).toBool(); }
    bool effects() const { return m_file.value("effects", true).toBool(); }
    bool terminal() const { return m_file.value("terminal", true).toBool(); }

    void setIdleMinutes(int minutes) { set("idleMinutes", minutes); }
    void setServer(const QString &server) { set("server", server); }
    void setEmail(const QString &email) { set("email", email); }
    void setEditingEnabled(bool on) { set("editingEnabled", on); }
    void setEffects(bool on) { set("effects", on); }
    void setTerminal(bool on) { set("terminal", on); }

signals:
    void changed();

private:
    void set(const QString &key, const QVariant &value);

    QSettings m_file;
};
