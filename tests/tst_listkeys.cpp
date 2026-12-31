#include <QtTest>

#include "listkeys.h"

namespace {

constexpr auto sidebar = ListKeys::Sidebar;
constexpr auto items = ListKeys::Items;
constexpr auto details = ListKeys::Details;

// Presses keys written as in nvim's own documentation, "5<C-d>", and gives the
// last one's result. Shift goes down as its own key first, as it does for real.
ListKeys::Result press(ListKeys &list, ListKeys::Pane pane, const QString &keys, bool inTrash = false) {
    ListKeys::Result result{ListKeys::None, 1};
    for (int i = 0; i < keys.size(); ++i) {
        const int close = keys[i] == '<' ? keys.indexOf('>', i) : -1;
        if (close < 0) {
            const bool shift = keys[i].isUpper() || keys[i] == '?';
            if (shift)
                list.press(pane, inTrash, Qt::Key_Shift, Qt::ShiftModifier, {});
            result = list.press(pane, inTrash, keys[i].toUpper().unicode(),
                                shift ? Qt::ShiftModifier : Qt::NoModifier, QString(keys[i]));
            continue;
        }
        const QString name = keys.mid(i + 1, close - i - 1);
        i = close;
        if (name.startsWith("C-")) {
            const int key = name[2].toUpper().unicode();
            list.press(pane, inTrash, Qt::Key_Control, Qt::ControlModifier, {});
            result = list.press(pane, inTrash, key, Qt::ControlModifier, QString(QChar(key - '@')));
        } else if (name == "CR") {
            result = list.press(pane, inTrash, Qt::Key_Return, {}, "\r");
        } else if (name == "Enter") {
            result = list.press(pane, inTrash, Qt::Key_Enter, Qt::KeypadModifier, "\r");
        } else if (name == "Esc") {
            result = list.press(pane, inTrash, Qt::Key_Escape, {}, "\x1b");
        } else {
            static const QHash<QString, int> moving{
                {"Left", Qt::Key_Left}, {"Down", Qt::Key_Down}, {"Up", Qt::Key_Up}, {"Right", Qt::Key_Right},
                {"Home", Qt::Key_Home}, {"End", Qt::Key_End}, {"PageUp", Qt::Key_PageUp},
                {"PageDown", Qt::Key_PageDown},
            };
            if (!moving.contains(name))
                qFatal("Unknown key in a test");
            result = list.press(pane, inTrash, moving[name], {}, {});
        }
    }
    return result;
}

} // namespace

class ListKeysTests : public QObject {
    Q_OBJECT

private slots:
    // Every row of the spec's "Lists and panes" and its details-pane keys.
    void table_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<int>("inSidebar");
        QTest::addColumn<int>("inItems");
        QTest::addColumn<int>("inDetails");

        const auto row = [](const char *keys, int inSidebar, int inItems, int inDetails) {
            QTest::newRow(keys) << keys << inSidebar << inItems << inDetails;
        };
        const auto everywhere = [&row](const char *keys, int action) { row(keys, action, action, action); };
        const int none = ListKeys::None;

        everywhere("h", ListKeys::PaneLeft);
        everywhere("l", ListKeys::PaneRight);
        everywhere("j", ListKeys::Down);
        everywhere("k", ListKeys::Up);
        everywhere("gg", ListKeys::Top);
        everywhere("G", ListKeys::Bottom);
        everywhere("<C-d>", ListKeys::HalfDown);
        everywhere("<C-u>", ListKeys::HalfUp);
        everywhere("/", ListKeys::Search);
        everywhere("g/", ListKeys::SearchAll);
        everywhere("n", ListKeys::NextHit);
        everywhere("N", ListKeys::PrevHit);
        row("<CR>", ListKeys::Open, ListKeys::Open, ListKeys::EnterText);
        row("<Enter>", ListKeys::Open, ListKeys::Open, ListKeys::EnterText);
        row("v", none, none, ListKeys::SelectText);
        row("V", none, none, ListKeys::SelectLines);
        everywhere("yy", ListKeys::Copy);
        everywhere("yp", ListKeys::CopyPassword);
        everywhere("yu", ListKeys::CopyUser);
        everywhere("yt", ListKeys::CopyCode);
        everywhere("yn", ListKeys::CopyNotes);
        everywhere("gr", ListKeys::Reveal);
        everywhere("gh", ListKeys::Drawer);
        row("gx", none, ListKeys::OpenUrl, ListKeys::OpenUrl);
        row("gX", none, ListKeys::OpenUrlAndCopy, ListKeys::OpenUrlAndCopy);
        everywhere("o", ListKeys::New);
        row("O", ListKeys::NewInside, none, none);
        everywhere("i", ListKeys::Edit);
        row("cw", ListKeys::Rename, none, none);
        everywhere("m", ListKeys::Move);
        everywhere("s", ListKeys::Favourite);
        everywhere("dd", ListKeys::Delete);
        everywhere("u", ListKeys::Undo);
        everywhere("gs", ListKeys::Sync);
        everywhere("<C-l>", ListKeys::Lock);
        everywhere("t", ListKeys::ToggleTerminal);
        everywhere("T", ListKeys::ToggleEffects);
        everywhere("?", ListKeys::Help);
        everywhere("<Esc>", ListKeys::Cancel);

        // The start of a command waits for the rest.
        everywhere("g", ListKeys::Pending);
        everywhere("y", ListKeys::Pending);
        everywhere("d", ListKeys::Pending);
        everywhere("5", ListKeys::Pending);
        row("c", ListKeys::Pending, none, none);

        for (const char *keys : {"r", "D", "x", "w", "p", ":", "<", " ", "0", "<C-r>", "<C-j>", "<C-y>"})
            everywhere(keys, none);
    }
    void table() {
        QFETCH(QString, keys);
        QFETCH(int, inSidebar);
        QFETCH(int, inItems);
        QFETCH(int, inDetails);
        for (const bool inTrash : {false, true}) {
            if (inTrash && (keys == "r" || keys == "D"))
                continue;
            ListKeys list;
            QCOMPARE(int(press(list, sidebar, keys, inTrash).action), inSidebar);
            list.reset();
            QCOMPARE(int(press(list, items, keys, inTrash).action), inItems);
            list.reset();
            QCOMPARE(int(press(list, details, keys, inTrash).action), inDetails);
        }
    }

    void trashHasItsOwnKeys() {
        ListKeys list;
        for (const auto pane : {sidebar, items, details}) {
            QCOMPARE(press(list, pane, "r", true).action, ListKeys::Restore);
            QCOMPARE(press(list, pane, "D", true).action, ListKeys::DeleteForever);
            QCOMPARE(press(list, pane, "r").action, ListKeys::None);
            QCOMPARE(press(list, pane, "D").action, ListKeys::None);
        }
    }

    void counts_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<int>("action");
        QTest::addColumn<int>("count");
        QTest::newRow("none typed") << "j" << int(ListKeys::Down) << 1;
        QTest::newRow("5j") << "5j" << int(ListKeys::Down) << 5;
        QTest::newRow("10k") << "10k" << int(ListKeys::Up) << 10;
        QTest::newRow("12G") << "12G" << int(ListKeys::Bottom) << 12;
        QTest::newRow("1G") << "1G" << int(ListKeys::Bottom) << 1;
        QTest::newRow("G") << "G" << int(ListKeys::Bottom) << 0;
        QTest::newRow("gg") << "gg" << int(ListKeys::Top) << 1;
        QTest::newRow("7gg") << "7gg" << int(ListKeys::Top) << 7;
        QTest::newRow("3 half pages") << "3<C-d>" << int(ListKeys::HalfDown) << 3;
        QTest::newRow("2dd") << "2dd" << int(ListKeys::Delete) << 2;
        QTest::newRow("4n") << "4n" << int(ListKeys::NextHit) << 4;
        QTest::newRow("0 first") << "05j" << int(ListKeys::Down) << 5;
        QTest::newRow("at the cap") << "99999j" << int(ListKeys::Down) << 99999;
        QTest::newRow("over the cap") << "123456789012345678901234567890j" << int(ListKeys::Down) << 99999;
    }
    void counts() {
        QFETCH(QString, keys);
        QFETCH(int, action);
        QFETCH(int, count);
        ListKeys list;
        const auto result = press(list, items, keys);
        QCOMPARE(int(result.action), action);
        QCOMPARE(result.count, count);
        QCOMPARE(press(list, items, "j").count, 1); // used once
    }

    void movementKeys_data() {
        QTest::addColumn<QString>("key");
        QTest::addColumn<int>("action");
        QTest::addColumn<int>("countIfNone");
        QTest::newRow("Left") << "<Left>" << int(ListKeys::PaneLeft) << 1;
        QTest::newRow("Down") << "<Down>" << int(ListKeys::Down) << 1;
        QTest::newRow("Up") << "<Up>" << int(ListKeys::Up) << 1;
        QTest::newRow("Right") << "<Right>" << int(ListKeys::PaneRight) << 1;
        QTest::newRow("Home") << "<Home>" << int(ListKeys::Top) << 1;
        QTest::newRow("End") << "<End>" << int(ListKeys::Bottom) << 0;
        QTest::newRow("Page Up") << "<PageUp>" << int(ListKeys::HalfUp) << 1;
        QTest::newRow("Page Down") << "<PageDown>" << int(ListKeys::HalfDown) << 1;
    }
    void movementKeys() {
        QFETCH(QString, key);
        QFETCH(int, action);
        QFETCH(int, countIfNone);
        for (const auto pane : {sidebar, items, details}) {
            ListKeys list;
            auto result = press(list, pane, key);
            QCOMPARE(int(result.action), action);
            QCOMPARE(result.count, countIfNone);
            result = press(list, pane, "12" + key);
            QCOMPARE(int(result.action), action);
            QCOMPARE(result.count, 12);
            for (const QString pending : {"d", "g", "y", "c", "5d"}) {
                if (pending == "c" && pane != sidebar) // starts nothing there
                    continue;
                QCOMPARE(press(list, pane, pending).action, ListKeys::Pending);
                QCOMPARE(press(list, pane, key).action, ListKeys::None);
                result = press(list, pane, "j");
                QCOMPARE(result.action, ListKeys::Down);
                QCOMPARE(result.count, 1);
            }
        }
    }
    void movementKeysWithModifiers() {
        ListKeys list;
        for (const int key : {Qt::Key_Left, Qt::Key_Down, Qt::Key_Up, Qt::Key_Right, Qt::Key_Home, Qt::Key_End,
                              Qt::Key_PageUp, Qt::Key_PageDown}) {
            QVERIFY(list.press(items, false, key, Qt::KeypadModifier, {}).action != ListKeys::None);
            for (const auto modifier : {Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier, Qt::MetaModifier})
                QCOMPARE(list.press(items, false, key, modifier, {}).action, ListKeys::None);
        }
    }

    // What doesn't finish a command clears it, and does nothing itself.
    void brokenOff_data() {
        QTest::addColumn<QString>("keys");
        for (const char *keys : {"dj", "yx", "gd", "y5", "cj", "d<CR>", "d<C-d>", "5x", "5<C-r>", "5gz", "y<Esc>",
                                 "5<Esc>", "5g<Esc>"})
            QTest::newRow(keys) << keys;
    }
    void brokenOff() {
        QFETCH(QString, keys);
        for (const auto pane : {sidebar, items, details}) {
            if (keys == "cj" && pane != sidebar) // c starts nothing there
                continue;
            for (const bool inTrash : {false, true}) {
                ListKeys list;
                QCOMPARE(press(list, pane, keys, inTrash).action, ListKeys::None);
                const auto next = press(list, pane, "j", inTrash);
                QCOMPARE(next.action, ListKeys::Down);
                QCOMPARE(next.count, 1);
                QCOMPARE(press(list, pane, "<Esc>", inTrash).action, ListKeys::Cancel);
            }
        }
    }

    void resetForgetsKeysAndCount() {
        ListKeys list;
        press(list, items, "5d");
        list.reset();
        QCOMPARE(press(list, items, "d").action, ListKeys::Pending);
        QCOMPARE(press(list, items, "d").count, 1);
    }

    void locksInTheMiddleOfACommand() {
        ListKeys list;
        QCOMPARE(press(list, items, "5d<C-l>").action, ListKeys::Lock);
        QCOMPARE(press(list, items, "d").action, ListKeys::Pending);
    }

    // They may be on the way to a character or a Ctrl command.
    void someModifiersKeepWhatIsPending() {
        ListKeys list;
        for (const int key : {Qt::Key_Shift, Qt::Key_Control, Qt::Key_AltGr, Qt::Key_Mode_switch, Qt::Key_CapsLock}) {
            QCOMPARE(list.press(items, false, key, {}, {}).action, ListKeys::None);
            press(list, items, "3d");
            QCOMPARE(list.press(items, false, key, {}, {}).action, ListKeys::Pending);
            const auto result = press(list, items, "d");
            QCOMPARE(result.action, ListKeys::Delete);
            QCOMPARE(result.count, 3);
        }
    }

    // A Super shortcut leads to another window; a d from before must not count
    // on return.
    void otherModifiersClearIt() {
        ListKeys list;
        for (const int key : {Qt::Key_Super_L, Qt::Key_Super_R, Qt::Key_Meta, Qt::Key_Alt, Qt::Key_Menu,
                              Qt::Key_Hyper_L, Qt::Key_NumLock, Qt::Key_ScrollLock}) {
            press(list, items, "3d");
            QCOMPARE(list.press(items, false, key, {}, {}).action, ListKeys::None);
            QCOMPARE(press(list, items, "d").action, ListKeys::Pending);
            QCOMPARE(press(list, items, "d").count, 1);
        }
    }

    // AltGr can arrive as its own modifier, as Alt, as Ctrl+Alt or not at all.
    void altGrCharacters() {
        ListKeys list;
        for (const Qt::KeyboardModifiers modifiers :
             {Qt::KeyboardModifiers(), Qt::KeyboardModifiers(Qt::GroupSwitchModifier),
              Qt::KeyboardModifiers(Qt::AltModifier), Qt::ControlModifier | Qt::AltModifier}) {
            QCOMPARE(list.press(items, false, Qt::Key_A, modifiers, "ą").action, ListKeys::None);
            press(list, items, "d");
            QCOMPARE(list.press(items, false, Qt::Key_D, modifiers, "đ").action, ListKeys::None);
            QCOMPARE(press(list, items, "j").action, ListKeys::Down);
        }
    }

    // A layout may put / on Shift+7, or behind AltGr; what it types counts.
    void otherLayouts() {
        ListKeys list;
        QCOMPARE(list.press(items, false, Qt::Key_7, Qt::ShiftModifier, "/").action, ListKeys::Search);
        QCOMPARE(list.press(items, false, Qt::Key_Slash, Qt::GroupSwitchModifier, "/").action, ListKeys::Search);
        QCOMPARE(list.press(items, false, Qt::Key_Q, Qt::ControlModifier | Qt::AltModifier, "/").action,
                 ListKeys::Search);
        QCOMPARE(list.press(items, false, Qt::Key_J, {}, "о").action, ListKeys::None); // Cyrillic
        QCOMPARE(list.press(items, false, Qt::Key_5, Qt::KeypadModifier, "5").action, ListKeys::Pending);
        QCOMPARE(press(list, items, "j").count, 5);
    }

    void shortcutsAreNotCharacters() {
        ListKeys list;
        QCOMPARE(list.press(items, false, Qt::Key_S, Qt::AltModifier, "s").action, ListKeys::None);
        QCOMPARE(list.press(items, false, Qt::Key_S, Qt::MetaModifier, "s").action, ListKeys::None);
        QCOMPARE(list.press(items, false, Qt::Key_S, Qt::ControlModifier, "\x13").action, ListKeys::None);
        QCOMPARE(list.press(items, false, Qt::Key_L, Qt::ControlModifier | Qt::AltModifier, "\x0c").action,
                 ListKeys::None);
        QCOMPARE(list.press(items, false, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier, "\x0c").action,
                 ListKeys::None);
        QCOMPARE(list.press(items, false, Qt::Key_Return, Qt::ControlModifier, "\r").action, ListKeys::None);
        QCOMPARE(list.press(items, false, Qt::Key_Tab, {}, "\t").action, ListKeys::None);
        // By key: the text of a Ctrl combination differs between platforms.
        QCOMPARE(list.press(items, false, Qt::Key_L, Qt::ControlModifier, {}).action, ListKeys::Lock);
    }
};

QTEST_GUILESS_MAIN(ListKeysTests)
#include "tst_listkeys.moc"
