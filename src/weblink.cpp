#include "weblink.h"

#include <QRegularExpression>
#include <algorithm>

QUrl webAddress(const QString &saved) {
    QString text = saved.trimmed();
    // Browsers and QUrl read a backslash differently, so the host checked here
    // might not be the one opened.
    if (text.contains('\\') || std::any_of(text.begin(), text.end(), [](QChar c) {
            return c.category() == QChar::Other_Control;
        }))
        return {};

    static const QRegularExpression scheme("^[a-z][a-z0-9+.-]*:", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression hostAndPort("^[^/?#:@]+:[0-9]{1,5}([/?#]|$)");
    if (text.startsWith("//"))
        text.prepend("https:");
    else if (!scheme.match(text).hasMatch() || hostAndPort.match(text).hasMatch())
        text.prepend("https://");

    const QUrl url(text, QUrl::TolerantMode);
    const bool allowed = url.scheme() == "http" || url.scheme() == "https";
    return url.isValid() && allowed && !url.host().isEmpty() ? url : QUrl();
}
