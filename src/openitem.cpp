#include "openitem.h"

#include <QDateTime>
#include <QPointer>
#include <QUrl>
#include <QUrlQuery>

#include "vaultapi.h"
#include "vimfield.h"

OpenItem::OpenItem(VaultApi *api, const Vault *vault, QObject *parent)
    : QObject(parent), m_api(api), m_vault(vault), m_clock(&QDateTime::currentMSecsSinceEpoch),
      m_rows({"label", "value", "kind", "shown", "site"}), m_ticker(this) {
    m_ticker.setSingleShot(true);
    m_ticker.setTimerType(Qt::PreciseTimer);
    connect(&m_ticker, &QTimer::timeout, this, &OpenItem::tick);
}

void OpenItem::open(const QString &id) {
    if (id != m_id) {
        m_id = id;
        ++m_opened;
        m_permitted = false;
        m_revealed = false;
        m_peeked.clear();
        m_code.clear();
        m_codeAsked = m_codeFailed = false;
    } else if (needsPassword()) { // since the last sync
        m_revealed = false;
        m_peeked.clear();
    }
    update();
}

void OpenItem::clear() {
    ++m_cleared;
    open({});
}

QList<Item::Field> OpenItem::fields() const {
    const Item *const open = item();
    if (!open)
        return {};
    return QList<Item::Field>{{"name", tr("Name"), open->name()}} + m_vault->fields(m_id);
}

std::optional<Item::Field> OpenItem::field(const QString &key) const {
    for (const Item::Field &field : fields())
        if (field.key == key)
            return field;
    return std::nullopt;
}

bool OpenItem::isCode(const Item::Field &field) {
    return field.key == "login.totp";
}

bool OpenItem::isSecret(const Item::Field &field) {
    return field.secret || isCode(field);
}

bool OpenItem::hasLines(const Item::Field &field) {
    return field.key == "notes" || field.value.contains('\n');
}

bool OpenItem::needsPassword() const {
    return item() && item()->reprompt() && !m_permitted;
}

bool OpenItem::isShown(const Item::Field &field) const {
    return !isSecret(field) || (!needsPassword() && (m_revealed || field.key == m_peeked));
}

void OpenItem::reveal(bool shown) {
    m_revealed = shown;
    m_codeFailed = false; // so it is asked for again
    update();
}

void OpenItem::peek(const QString &key) {
    if (m_peeked == key)
        return;
    m_peeked = key;
    update();
}

void OpenItem::setInSight(bool inSight) {
    if (m_inSight == inSight)
        return;
    m_inSight = inSight;
    if (inSight)
        m_codeFailed = false; // so it is asked for again
    update();
}

void OpenItem::lookAgain() {
    if (!m_codeFailed || !m_inSight)
        return;
    m_codeFailed = false;
    update();
}

QString OpenItem::type() const {
    switch (item() ? item()->type() : 0) {
    case 0:
        return {};
    case Item::Login:
        return tr("Login");
    case Item::SecureNote:
        return tr("Secure note");
    case Item::Card:
        return tr("Card");
    case Item::Identity:
        return tr("Identity");
    case Item::SshKey:
        return tr("SSH key");
    default:
        return tr("Item");
    }
}

QString OpenItem::note() const {
    QStringList all;
    if (const Item *const open = item()) {
        if (open->trashed())
            all << tr("in the trash");
        if (open->archived())
            all << tr("archived");
        if (open->shared())
            all << tr("organisation");
        if (open->favourite())
            all << tr("favourite");
    }
    return all.join(" · ");
}

void OpenItem::update() {
    updateCode();
    QList<RowModel::Row> rows;
    for (const Item::Field &field : fields()) {
        const bool shown = isShown(field);
        QString value = VimField::shown(field.value, hasLines(field)), kind = "text";
        if (field.key == "name")
            kind = "title";
        else if (isCode(field))
            kind = "code";
        else if (isSecret(field))
            kind = "secret";
        if (!shown)
            value = QString(12, u'•');
        else if (isCode(field))
            value = m_codeFailed ? tr("bw gave no code.") : m_code.isEmpty() ? QString("…") : m_code;
        rows.append({field.key, {VimField::shown(field.label, false), value, kind, shown, field.url}});
    }
    m_rows.update(rows);
    emit changed();
}

// One-time codes

int OpenItem::period() const {
    // Only this is read of the seed. bw takes a plain one and Steam's to
    // change every 30 seconds.
    const QString seed = item() ? item()->json()["login"]["totp"].toString() : QString();
    const int own = seed.startsWith("otpauth://", Qt::CaseInsensitive)
                        ? QUrlQuery(QUrl(seed)).queryItemValue("period").toInt() : 0;
    return own >= 1 && own <= 3600 ? own : 30;
}

qint64 OpenItem::round() const {
    return m_clock() / (period() * 1000);
}

void OpenItem::requestCode(std::function<void(const QString &)> done) {
    requestCode(3, std::move(done));
}

void OpenItem::requestCode(int tries, std::function<void(const QString &)> done) {
    m_api->call("GET", "/object/totp/" + QUrl::toPercentEncoding(m_id), std::nullopt,
                [self = QPointer<OpenItem>(this), done, tries, cleared = m_cleared, opened = m_opened,
                 asked = round()](const ApiReply &reply) {
                    if (!self || self->m_cleared != cleared)
                        return;
                    // It may be the last period's code by now.
                    if (reply.kind == ApiReply::Ok && self->m_opened == opened && self->round() != asked && tries > 1)
                        self->requestCode(tries - 1, done);
                    else
                        done(reply.kind == ApiReply::Ok ? reply.data["data"].toString() : QString());
                });
}

// Has a code while one shows and somebody may see it, and none otherwise.
void OpenItem::updateCode() {
    const auto field = this->field("login.totp");
    if (!field || !isShown(*field) || !m_inSight) {
        m_code.clear();
        m_ticker.stop();
        setCodeLeft(0);
        return;
    }
    if (!m_code.isEmpty() || m_codeAsked || m_codeFailed)
        return;
    m_codeAsked = true;
    requestCode([this, opened = m_opened](const QString &code) {
        if (m_opened != opened)
            return;
        takeCode(code);
        update(); // forgets it, if nobody sees it by now
    });
}

void OpenItem::takeCode(const QString &code) {
    m_codeAsked = false;
    m_codeFailed = code.isEmpty();
    m_code = code;
    m_codeRound = round();
    if (!code.isEmpty())
        tick();
}

// Runs each time the number of seconds changes, and at the period's end.
void OpenItem::tick() {
    const qint64 left = (m_codeRound + 1) * period() * 1000 - m_clock();
    if (left <= 0 || m_codeRound != round()) {
        m_code.clear();
        setCodeLeft(0);
        update();
        return;
    }
    const int seconds = int((left - 1) / 1000 + 1);
    m_ticker.start(int(left - (seconds - 1) * 1000));
    setCodeLeft(seconds);
}

void OpenItem::setCodeLeft(int seconds) {
    if (m_codeLeft == seconds)
        return;
    m_codeLeft = seconds;
    emit codeLeftChanged();
}
