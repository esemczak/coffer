#pragma once

#include <QString>
#include <QUrl>

// The address to open for a website as saved in the vault, or an empty one if
// it must not be opened: only http and https with a host are. "github.com"
// has no scheme and becomes https. Every address the app opens comes from here.
QUrl webAddress(const QString &saved);
