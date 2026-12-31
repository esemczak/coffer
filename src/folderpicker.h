#pragma once

#include <QObject>
#include <functional>

#include "models.h"

// The list of folders to choose one from, which filters as you type and can
// make the one that is missing. The keyboard stays in its text.
class FolderPicker : public QObject {
    Q_OBJECT
    // Roles: key ("none", "create" or a folder's id), name.
    Q_PROPERTY(RowModel *rows READ rows CONSTANT)
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(QString heading READ heading NOTIFY changed)
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY changed)
    Q_PROPERTY(int row READ row NOTIFY changed) // -1 if one has to be chosen first
    Q_PROPERTY(bool busy READ busy NOTIFY changed) // making the folder; only Esc does something
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
    // Every folder's id and whole name, in order, or those with every word of a text.
    using Folders = std::function<QList<std::pair<QString, QString>>(const QString &search)>;
    // Makes a folder, and says its id or why there is none.
    using Create = std::function<void(const QString &name, std::function<void(const QString &id, const QString &problem)>)>;
    struct Question {
        QString heading;
        QString current; // the folder it is in now, or empty for none
        std::function<void(const QString &folderId)> chosen; // empty for no folder
        // Why there is nothing to choose for any more, or empty.
        std::function<QString()> over = {};
    };

    FolderPicker(Folders folders, Create create, QObject *parent = nullptr);

    void ask(Question question);
    // The vault changed.
    void refresh();
    // Without an answer, also from a folder that is being made.
    Q_INVOKABLE void close();

    // Whether the key was one for the list, not for the text.
    Q_INVOKABLE bool press(int key, int modifiers, bool repeated);
    Q_INVOKABLE void click(int row);
    void setText(const QString &text);

    RowModel *rows() { return &m_rows; }
    bool isOpen() const { return bool(m_question.chosen); }
    QString heading() const { return m_question.heading; }
    QString text() const { return m_text; }
    int row() const { return m_row; }
    bool busy() const { return m_busy; }
    QString problem() const { return m_problem; }

signals:
    void changed();
    void ended(const QString &why); // by itself
    void failed(const QString &why); // to make a folder, after it was closed

private:
    void list();
    int startRow() const;
    void moveTo(int row);
    void choose();

    const Folders m_folders;
    const Create m_create;
    RowModel m_rows;
    Question m_question;
    QString m_text, m_problem;
    int m_row = -1;
    int m_asked = 0; // raised when it opens or closes, so a late answer finds none
    bool m_busy = false;
};
