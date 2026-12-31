#include "item.h"

#include <QJsonArray>

namespace {

struct OwnField {
    const char *name; // in the type's own part of the JSON
    QString label;
    bool secret = false;
    int linkedId = 0; // what a linked custom field calls it; 0 if none can link to it
};

// The part of the JSON a type keeps its own fields in.
QString partOf(int type) {
    switch (type) {
    case Item::Login: return "login";
    case Item::Card: return "card";
    case Item::Identity: return "identity";
    case Item::SshKey: return "sshKey";
    default: return {};
    }
}

// In the order of Bitwarden's own apps. A login's websites come after these.
QList<OwnField> ownFields(int type) {
    switch (type) {
    case Item::Login:
        return {{"username", Item::tr("Username"), false, 100},
                {"password", Item::tr("Password"), true, 101},
                {"totp", Item::tr("One-time code")}};
    case Item::Card:
        return {{"cardholderName", Item::tr("Cardholder name"), false, 300},
                {"number", Item::tr("Card number"), true, 305},
                {"brand", Item::tr("Brand"), false, 304},
                {"expMonth", Item::tr("Expiry month"), false, 301},
                {"expYear", Item::tr("Expiry year"), false, 302},
                {"code", Item::tr("Security code"), true, 303}};
    case Item::Identity:
        return {{"title", Item::tr("Title"), false, 400},
                {"firstName", Item::tr("First name"), false, 416},
                {"middleName", Item::tr("Middle name"), false, 401},
                {"lastName", Item::tr("Last name"), false, 417},
                {"username", Item::tr("Username"), false, 413},
                {"company", Item::tr("Company"), false, 409},
                {"ssn", Item::tr("Social security number"), true, 412},
                {"passportNumber", Item::tr("Passport number"), true, 414},
                {"licenseNumber", Item::tr("Licence number"), true, 415},
                {"email", Item::tr("Email"), false, 410},
                {"phone", Item::tr("Phone"), false, 411},
                {"address1", Item::tr("Address 1"), false, 402},
                {"address2", Item::tr("Address 2"), false, 403},
                {"address3", Item::tr("Address 3"), false, 404},
                {"city", Item::tr("City or town"), false, 405},
                {"state", Item::tr("State or province"), false, 406},
                {"postalCode", Item::tr("Postal code"), false, 407},
                {"country", Item::tr("Country"), false, 408}};
    case Item::SshKey:
        return {{"privateKey", Item::tr("Private key"), true},
                {"publicKey", Item::tr("Public key")},
                {"keyFingerprint", Item::tr("Fingerprint")}};
    default:
        return {};
    }
}

constexpr int fullName = 418; // of an identity: a linkedId that is no field

QString linkedLabel(int type, int linkedId) {
    for (const OwnField &field : ownFields(type))
        if (linkedId != 0 && field.linkedId == linkedId)
            return field.label;
    return type == Item::Identity && linkedId == fullName ? Item::tr("Full name") : Item::tr("Another field");
}

QString lastFourDigits(const QString &number) {
    QString digits;
    for (const QChar c : number)
        if (c.isDigit())
            digits += c;
    return digits.size() < 4 ? QString() : digits.right(4);
}

QString joined(const QStringList &parts, const QString &separator) {
    QStringList filled = parts;
    filled.removeAll(QString());
    return filled.join(separator);
}

} // namespace

// value(), as [] would add what is missing to the JSON.
Item::Item(QJsonObject json)
    : m_json(std::move(json)),
      m_id(m_json.value("id").toString()),
      m_name(m_json.value("name").toString()),
      m_folderId(m_json.value("folderId").toString()),
      m_type(m_json.value("type").toInt()),
      m_favourite(m_json.value("favorite").toBool()),
      m_reprompt(m_json.value("reprompt").toInt() != 0),
      m_archived(!m_json.value("archivedDate").toString().isEmpty()),
      m_trashed(!m_json.value("deletedDate").toString().isEmpty()),
      m_shared(!m_json.value("organizationId").toString().isEmpty()) {}

QList<Item::Field> Item::ownFields(int type) {
    QList<Field> all;
    for (const OwnField &field : ::ownFields(type))
        all << Field{partOf(type) + '.' + field.name, field.label, {}, field.secret};
    return all;
}

QList<std::pair<int, QString>> Item::linkTargets(int type) {
    QList<std::pair<int, QString>> all;
    for (const OwnField &field : ::ownFields(type))
        if (field.linkedId)
            all.emplace_back(field.linkedId, field.label);
    if (type == Identity)
        all.emplace_back(fullName, linkedLabel(type, fullName));
    return all;
}

QString Item::subtitle() const {
    const QJsonObject own = m_json[partOf(m_type)].toObject();
    switch (m_type) {
    case Login:
        return own["username"].toString();
    case SecureNote:
        return tr("Secure note");
    case Card: {
        // Part of a secret, which the master password is asked for first.
        const QString digits = m_reprompt ? QString() : lastFourDigits(own["number"].toString());
        return joined({own["brand"].toString(), digits.isEmpty() ? QString() : '*' + digits}, ", ");
    }
    case Identity:
        return joined({own["title"].toString(), own["firstName"].toString(), own["middleName"].toString(),
                       own["lastName"].toString()}, " ");
    case SshKey:
        return own["keyFingerprint"].toString();
    default:
        return {};
    }
}

bool Item::canEdit() const {
    return canOrganise() && m_type != SshKey;
}

// An unknown type is left alone: `bw` may not send all of it back.
bool Item::canOrganise() const {
    return m_type >= Login && m_type <= SshKey && !m_shared && !m_trashed && !m_archived;
}

QList<Item::Field> Item::fields(const QString &folderName) const {
    QList<Field> all;
    const auto add = [&](const Field &field) {
        if (!field.value.isEmpty())
            all << field;
    };

    const QString part = partOf(m_type);
    const QJsonObject own = m_json[part].toObject();
    for (const OwnField &field : ::ownFields(m_type)) {
        const QString name = field.name, key = part + '.' + name, value = own[name].toString();
        if (m_type != Login || name != "totp")
            add({key, field.label, value, field.secret});
        else if (!value.isEmpty())
            all << Field{key, field.label, {}};
    }
    if (m_type == Login) {
        const QJsonArray uris = own["uris"].toArray();
        constexpr int regularExpression = 4;
        for (qsizetype i = 0; i < uris.size(); ++i) {
            const QJsonObject uri = uris[i].toObject();
            add({QString("login.uris.%1").arg(i), tr("Website"), uri["uri"].toString(), false,
                 uri["match"].toInt(-1) != regularExpression});
        }
    }

    enum { Text = 0, Hidden = 1, Linked = 3 };
    const QJsonArray custom = m_json["fields"].toArray();
    for (qsizetype i = 0; i < custom.size(); ++i) {
        const QJsonObject field = custom[i].toObject();
        const int type = field["type"].toInt();
        const QString name = field["name"].toString();
        add({QString("fields.%1").arg(i), name.isEmpty() ? tr("Custom field") : name,
             type == Linked ? linkedLabel(m_type, field["linkedId"].toInt()) : field["value"].toString(),
             type == Hidden || (m_reprompt && type != Linked), false, type == Text});
    }

    add({"folder", tr("Folder"), folderName});
    add({"notes", tr("Notes"), m_json["notes"].toString(), m_reprompt, false, true});
    return all;
}

QString Item::searchText() const {
    const QJsonObject own = m_json[partOf(m_type)].toObject();
    QStringList parts{m_name, own["username"].toString()};
    if (!m_reprompt) // or they could be guessed piece by piece
        parts << m_json["notes"].toString();
    for (const QJsonValue &uri : own["uris"].toArray())
        parts << uri.toObject().value("uri").toString();
    return parts.join('\n');
}
