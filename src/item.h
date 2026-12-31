#pragma once

#include <QCoreApplication>
#include <QJsonObject>
#include <QList>
#include <QString>

// One vault item, as `bw` sent it. A missing field and a null one are the same.
class Item {
    Q_DECLARE_TR_FUNCTIONS(Item)

public:
    enum Type { Login = 1, SecureNote, Card, Identity, SshKey };

    struct Field {
        QString key;   // stable, and where it sits in the JSON, such as "login.uris.0"
        QString label;
        QString value;
        bool secret = false;
        bool url = false; // a login's website, unless it is a regular expression to match one
        bool free = false; // written freely, so it may hold a secret: shown, but copied like one
    };

    explicit Item(QJsonObject json);

    // The fields a type has of its own, in order and without values, such as
    // "card.number". A login's websites are not among them.
    static QList<Field> ownFields(int type);

    // What a linked custom field can stand for: linkedId and name. None for a
    // type that has no such fields.
    static QList<std::pair<int, QString>> linkTargets(int type);

    QString id() const { return m_id; }
    QString name() const { return m_name; }
    QString folderId() const { return m_folderId; }
    QString subtitle() const; // nothing that the re-prompt guards
    int type() const { return m_type; } // may be one that Type lacks

    bool favourite() const { return m_favourite; }
    bool reprompt() const { return m_reprompt; }
    bool archived() const { return m_archived; }
    bool trashed() const { return m_trashed; }
    bool shared() const { return m_shared; }

    static bool canMake(int type) { return type == 0 || (type >= Login && type <= Identity); } // 0 for any
    bool canEdit() const;     // its contents
    bool canOrganise() const; // folder, favourite and trash

    // What there is to show, in order; what is empty is left out. The item
    // knows only its folder's id, so the folder is there only if named here.
    // "login.totp" has no value: the code comes from the API. On an item that
    // asks for the master password again, the notes and custom fields are
    // secret too.
    QList<Field> fields(const QString &folderName = {}) const;

    // What a search looks in: name, username, websites and notes. Never what is
    // secret, as the notes are on an item that asks for the password again.
    QString searchText() const;

    const QJsonObject &json() const { return m_json; }

private:
    QJsonObject m_json;
    QString m_id, m_name, m_folderId;
    int m_type = 0;
    bool m_favourite = false, m_reprompt = false, m_archived = false, m_trashed = false, m_shared = false;
};
