#pragma once

#include <QObject>

#include "listkeys.h"

class ChoiceBox;
class Settings;

// The panel with the settings: which row has the cursor, and what its keys do.
// The values are Settings' own.
class SettingsBox : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(int row READ row NOTIFY changed) // a Row

public:
    enum Row { Editing, Idle, Effects, Terminal };
    Q_ENUM(Row)

    // Both must outlive this.
    SettingsBox(Settings *settings, ChoiceBox *questions, QObject *parent = nullptr);

    void show();
    Q_INVOKABLE void close();

    Q_INVOKABLE void press(int key, int modifiers, const QString &text, bool repeated);
    Q_INVOKABLE void click(int row);
    Q_INVOKABLE void changeIdle(int by); // so many steps

    bool isOpen() const { return m_open; }
    int row() const { return m_row; }

signals:
    void changed();
    void effectsTurned(bool on);

private:
    void moveTo(int row);
    void turn(int row);

    Settings *const m_settings;
    ChoiceBox *const m_questions;
    ListKeys m_keys;
    bool m_open = false;
    int m_row = Editing;
};
