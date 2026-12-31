#pragma once

#include <QObject>
#include <QStringList>
#include <functional>

// One question with a few answers, over the panes. It takes every key while it
// is there; Esc answers nothing.
class ChoiceBox : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(QString heading READ heading NOTIFY changed)
    Q_PROPERTY(QString text READ text NOTIFY changed) // may be empty
    Q_PROPERTY(QStringList options READ options NOTIFY changed)
    Q_PROPERTY(int row READ row NOTIFY changed) // the option with the cursor

public:
    struct Question {
        QString heading, text;
        QStringList options;
        int row = 0; // where the cursor starts
        std::function<void(int)> chosen;
        std::function<void()> dismissed = {}; // nothing was chosen
    };
    using QObject::QObject;

    // In place of any question there is.
    void ask(Question question);

    Q_INVOKABLE void press(int key, int modifiers, const QString &text, bool repeated);
    Q_INVOKABLE void choose(int row);
    Q_INVOKABLE void dismiss();

    bool isOpen() const { return !m_question.options.isEmpty(); }
    QString heading() const { return m_question.heading; }
    QString text() const { return m_question.text; }
    QStringList options() const { return m_question.options; }
    int row() const { return m_question.row; }

signals:
    void changed();
    void scrolled(int halfPages); // a long text

private:
    void moveTo(int row);

    Question m_question;
};
