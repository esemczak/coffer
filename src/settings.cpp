#include "settings.h"

#include <QStandardPaths>

#include <algorithm>

Settings::Settings(const QString &file, QObject *parent)
    : QObject(parent),
      m_file(file.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini"
                            : file,
             QSettings::IniFormat) {}

int Settings::idleMinutes() const {
    // A hand-edited file must not turn locking off.
    bool ok = false;
    const int minutes = m_file.value("idleMinutes", 15).toInt(&ok);
    return ok ? std::clamp(minutes, 1, 1440) : 15;
}

void Settings::set(const QString &key, const QVariant &value) {
    if (m_file.value(key) == value)
        return;
    m_file.setValue(key, value);
    emit changed();
}
