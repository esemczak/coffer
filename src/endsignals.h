#pragma once

#include <QObject>
#include <QSocketNotifier>

// SIGTERM, SIGHUP and SIGINT, as asked() instead of an end on the spot. A
// second one, whichever, ends the program at once. One that was ignored when
// the program started, as nohup does, stays so.
//
// One object at most, as signals belong to the whole process.
class EndSignals : public QObject {
    Q_OBJECT

public:
    explicit EndSignals(QObject *parent = nullptr);

signals:
    void asked();

private:
    QSocketNotifier m_notifier{QSocketNotifier::Read};
};
