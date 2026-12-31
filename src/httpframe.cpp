#include "httpframe.h"

#include <QJsonDocument>
#include <QRegularExpression>

namespace {

// Digits of the given base only: toLongLong alone also takes signs and spaces.
// -1 for anything else, and for a number too large to hold.
qint64 number(const QByteArray &text, int base) {
    for (const char c : text)
        if (!(c >= '0' && c <= '9') && !(base == 16 && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))))
            return -1;
    bool ok = false;
    const qint64 value = text.toLongLong(&ok, base);
    return ok ? value : -1;
}

bool hasLineBreak(const QByteArray &text) {
    return text.contains('\r') || text.contains('\n');
}

} // namespace

namespace HttpFrame {

QByteArray request(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body) {
    if (hasLineBreak(method) || hasLineBreak(path))
        return {};

    // `bw serve` turns away any other Host.
    QByteArray head = method + ' ' + path + " HTTP/1.1\r\n"
                      "Host: localhost:8087\r\n"
                      "Connection: keep-alive\r\n";
    QByteArray json;
    if (body) {
        json = QJsonDocument(*body).toJson(QJsonDocument::Compact);
        head += "Content-Type: application/json\r\n";
    }
    if (body || method == "POST" || method == "PUT")
        head += "Content-Length: " + QByteArray::number(json.size()) + "\r\n";
    return head + "\r\n" + json;
}

void Parser::feed(const QByteArray &bytes) {
    if (broken())
        return;
    m_buffer += bytes;
    while (!broken() && step()) {
    }
    if (broken())
        m_buffer.clear();
}

std::optional<Reply> Parser::take() {
    if (m_replies.isEmpty())
        return std::nullopt;
    return m_replies.dequeue();
}

bool Parser::step() {
    if (m_state == State::Body || m_state == State::ChunkData)
        return takeData();

    QByteArray line;
    if (!takeLine(&line))
        return false;
    switch (m_state) {
    case State::Status:
        readStatus(line);
        break;
    case State::Header:
        if (line.isEmpty())
            endHeaders();
        else
            readHeader(line);
        break;
    case State::ChunkSize:
        // Anything after a semicolon is a chunk extension, which may be ignored.
        m_remaining = number(line.split(';').first().trimmed(), 16);
        if (m_remaining < 0)
            m_state = State::Broken;
        else
            m_state = m_remaining > 0 ? State::ChunkData : State::Trailer;
        break;
    case State::ChunkEnd:
        m_state = line.isEmpty() ? State::ChunkSize : State::Broken;
        break;
    case State::Trailer:
        if (line.isEmpty())
            finish();
        break;
    case State::Body:
    case State::ChunkData:
    case State::Broken:
        break;
    }
    return true;
}

bool Parser::takeLine(QByteArray *line) {
    const qsizetype end = m_buffer.indexOf("\r\n");
    if (end < 0)
        return false;
    *line = m_buffer.left(end);
    m_buffer.remove(0, end + 2);
    return true;
}

bool Parser::takeData() {
    const qsizetype size = static_cast<qsizetype>(qMin<qint64>(m_remaining, m_buffer.size()));
    if (size == 0)
        return false;
    m_reply.body += m_buffer.left(size);
    m_buffer.remove(0, size);
    m_remaining -= size;
    if (m_remaining == 0) {
        if (m_state == State::ChunkData)
            m_state = State::ChunkEnd;
        else
            finish();
    }
    return true;
}

void Parser::readStatus(const QByteArray &line) {
    static const QRegularExpression status("^HTTP/1\\.[01] ([1-5][0-9][0-9])( .*)?$");
    const auto match = status.match(QString::fromLatin1(line));
    if (!match.hasMatch()) {
        m_state = State::Broken;
        return;
    }
    m_reply.status = match.captured(1).toInt();
    m_length = -1;
    m_chunked = false;
    m_state = State::Header;
}

void Parser::readHeader(const QByteArray &line) {
    const qsizetype colon = line.indexOf(':');
    if (colon <= 0) {
        m_state = State::Broken;
        return;
    }
    const QByteArray name = line.left(colon).toLower();
    if (name.contains(' ') || name.contains('\t')) {
        m_state = State::Broken;
        return;
    }
    const QByteArray value = line.mid(colon + 1).trimmed();
    if (name == "content-length") {
        const qint64 length = number(value, 10);
        if (length < 0 || (m_length >= 0 && length != m_length))
            m_state = State::Broken;
        m_length = length;
    } else if (name == "transfer-encoding") {
        if (m_chunked || value.toLower() != "chunked")
            m_state = State::Broken;
        m_chunked = true;
    }
}

void Parser::endHeaders() {
    if (m_chunked && m_length >= 0) {
        // Two answers to where the body ends.
        m_state = State::Broken;
    } else if (m_reply.status < 200) {
        // An interim reply is followed by the real one, which answers the request.
        m_interim = true;
        m_state = State::Status;
    } else if (m_reply.status == 204 || m_reply.status == 304) {
        finish();
    } else if (m_chunked) {
        m_state = State::ChunkSize;
    } else if (m_length > 0) {
        m_remaining = m_length;
        m_state = State::Body;
    } else if (m_length == 0) {
        finish();
    } else {
        // Without a length only closing the connection would end the body, and
        // this one stays open.
        m_state = State::Broken;
    }
}

void Parser::finish() {
    m_replies.enqueue(m_reply);
    m_reply = {};
    m_interim = false;
    m_state = State::Status;
}

} // namespace HttpFrame
