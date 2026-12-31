#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QQueue>
#include <optional>

// Just enough HTTP/1.1 to talk to `bw serve` over one inherited socket, which
// QNetworkAccessManager can't be given. Bodies hold vault data: never log them.
namespace HttpFrame {

// The path comes already encoded. A method or path with a line break would
// smuggle in headers or a second request, so it gives an empty array.
QByteArray request(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body);

struct Reply {
    int status = 0;
    QByteArray body;
};

// Takes the socket's bytes however they are split and hands out whole replies.
class Parser {
public:
    void feed(const QByteArray &bytes);
    // The oldest complete reply not yet taken.
    std::optional<Reply> take();
    // The stream made no sense, so where the next reply starts is unknown: only
    // a new connection helps.
    bool broken() const { return m_state == State::Broken; }
    // Between replies: nothing half read, nothing waiting to be taken.
    bool idle() const {
        return m_state == State::Status && m_buffer.isEmpty() && !m_interim && m_replies.isEmpty();
    }

private:
    enum class State { Status, Header, Body, ChunkSize, ChunkData, ChunkEnd, Trailer, Broken };

    // Each takes the next piece of m_buffer, or returns false to wait for more.
    bool step();
    bool takeLine(QByteArray *line);
    bool takeData();

    void readStatus(const QByteArray &line);
    void readHeader(const QByteArray &line);
    void endHeaders();
    void finish();

    State m_state = State::Status;
    QByteArray m_buffer;
    Reply m_reply;
    qint64 m_length = -1;  // Content-Length, or -1 without one
    qint64 m_remaining = 0; // bytes left of the body or the chunk
    bool m_chunked = false;
    bool m_interim = false; // a 1xx came, and the real reply has not
    QQueue<Reply> m_replies;
};

} // namespace HttpFrame
