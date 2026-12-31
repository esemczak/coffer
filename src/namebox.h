#pragma once

#include <QObject>
#include <functional>

// Asks for the name of a folder, on one line. It stays until that has worked,
// so what was typed is not lost if it doesn't.
class NameBox : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(QString heading READ heading NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed) // may be empty
    Q_PROPERTY(QString start READ start NOTIFY changed) // the text at first
    Q_PROPERTY(int selected READ selected NOTIFY changed) // from here on it is selected then
    Q_PROPERTY(bool busy READ busy NOTIFY changed) // only Esc does something
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
    struct Question {
        QString heading, note, start;
        int selected = 0;
        std::function<void(const QString &)> given; // then fail() or close() must follow
    };
    using QObject::QObject;

    void ask(Question question);
    void fail(const QString &problem);
    // Raised by each question and its end.
    int number() const { return m_number; }

    Q_INVOKABLE void accept(const QString &text);
    // What was begun goes on without it.
    Q_INVOKABLE void close();

    bool isOpen() const { return bool(m_question.given); }
    QString heading() const { return m_question.heading; }
    QString note() const { return m_question.note; }
    QString start() const { return m_question.start; }
    int selected() const { return m_question.selected; }
    bool busy() const { return m_busy; }
    QString problem() const { return m_problem; }

signals:
    void changed();
    void asked(); // a new one: take the text

private:
    Question m_question;
    int m_number = 0;
    bool m_busy = false;
    QString m_problem;
};
