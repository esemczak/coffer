#pragma once

#include <QString>

// Turns the keys pressed in the three panes into actions: counts, commands of
// several keys, and which pane has which. It only names the action; what that
// applies to (a folder, an item, a field) is up to the caller.
//
// Call reset() when the keyboard moves to another pane or window in the middle
// of a command, or a `d` typed before would count after.
class ListKeys {
public:
    enum Pane { Sidebar, Items, Details };
    enum Action {
        None, Pending, Down, Up, Top, Bottom, HalfDown, HalfUp, PaneLeft, PaneRight, Open, Search, SearchAll, NextHit,
        PrevHit, Copy, CopyPassword, CopyUser, CopyCode, CopyNotes, Reveal, Drawer, New, Edit, Rename, Move, Favourite,
        Delete, Undo, Restore, DeleteForever, OpenUrl, OpenUrlAndCopy, EnterText, SelectText, SelectLines, NewInside,
        Sync, Lock, Settings, ToggleTerminal, ToggleEffects, Help, Cancel
    };
    struct Result {
        Action action;
        int count; // 1 if none was typed, but 0 for Bottom: G isn't 1G
    };

    // inTrash: the list shows the trash, where r and D have a meaning.
    Result press(Pane pane, bool inTrash, int key, Qt::KeyboardModifiers modifiers, const QString &text);
    void reset();

private:
    QString m_keys; // of an unfinished command
    int m_count = 0; // 0 if none was typed
};
