#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <functional>
#include <optional>

struct ApiReply {
    enum Kind {
        Ok,
        Refused,  // certainly not carried out
        Conflict, // not carried out: the item changed elsewhere since it was read
        Locked,   // not carried out: the vault is locked
        Unknown,  // sent, but no usable reply: it may have been carried out
    };
    Kind kind = Unknown;
    QJsonValue data; // the reply's "data", for Ok
    // What went wrong, otherwise. For Refused, Conflict and Locked it can be
    // `bw`'s raw text, which may hold a server's whole response: never show or
    // log it.
    QString message;
    // For Unknown, `bw`'s raw text if there was any that may tell why it was
    // turned down. The same goes for it.
    QString reason = {};
    bool sent = true; // false for a Refused that never went out
};

// Requests to the vault. `path` comes already encoded.
class VaultApi : public QObject {
    Q_OBJECT

public:
    using Done = std::function<void(const ApiReply &)>;
    using QObject::QObject;

    // `done` runs exactly once, possibly before call() returns, and at the
    // latest when this object goes. It may make another call or delete this.
    virtual void call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
                      Done done) = 0;

signals:
    // The connection failed by itself, and nothing works until there is a new
    // one. Not told when it was closed on purpose.
    void lost();
};
