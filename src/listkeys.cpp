#include "listkeys.h"

#include <utility>

namespace {

constexpr int maxCount = 99999;

// Keys that type nothing, written as the control characters they stand for.
constexpr char16_t enter[] = u"\r";
constexpr char16_t ctrlD[] = u"\x04";
constexpr char16_t ctrlL[] = u"\x0c";
constexpr char16_t ctrlU[] = u"\x15";

enum Where { InSidebar = 1, InItems = 2, InDetails = 4, Everywhere = 7 };

struct Command {
    QStringView keys;
    ListKeys::Action action;
    int where = Everywhere;
    bool trashOnly = false;
};

constexpr Command commands[] = {
    {u"h", ListKeys::PaneLeft},
    {u"l", ListKeys::PaneRight},
    {u"j", ListKeys::Down},
    {u"k", ListKeys::Up},
    {u"gg", ListKeys::Top},
    {u"G", ListKeys::Bottom},
    {ctrlD, ListKeys::HalfDown},
    {ctrlU, ListKeys::HalfUp},
    {u"/", ListKeys::Search},
    {u"g/", ListKeys::SearchAll},
    {u"n", ListKeys::NextHit},
    {u"N", ListKeys::PrevHit},
    {enter, ListKeys::Open, InSidebar | InItems},
    {enter, ListKeys::EnterText, InDetails},
    {u"v", ListKeys::SelectText, InDetails},
    {u"V", ListKeys::SelectLines, InDetails},
    {u"yy", ListKeys::Copy},
    {u"yp", ListKeys::CopyPassword},
    {u"yu", ListKeys::CopyUser},
    {u"yt", ListKeys::CopyCode},
    {u"yn", ListKeys::CopyNotes},
    {u"gr", ListKeys::Reveal},
    {u"gh", ListKeys::Drawer},
    {u"gx", ListKeys::OpenUrl, InItems | InDetails},
    {u"gX", ListKeys::OpenUrlAndCopy, InItems | InDetails},
    {u"o", ListKeys::New},
    {u"O", ListKeys::NewInside, InSidebar},
    {u"i", ListKeys::Edit},
    {u"cw", ListKeys::Rename, InSidebar},
    {u"m", ListKeys::Move},
    {u"s", ListKeys::Favourite},
    {u"dd", ListKeys::Delete},
    {u"u", ListKeys::Undo},
    {u"r", ListKeys::Restore, Everywhere, true},
    {u"D", ListKeys::DeleteForever, Everywhere, true},
    {u"gs", ListKeys::Sync},
    {u"g,", ListKeys::Settings},
    {ctrlL, ListKeys::Lock},
    {u"t", ListKeys::ToggleTerminal},
    {u"T", ListKeys::ToggleEffects},
    {u"?", ListKeys::Help},
};

bool worksHere(const Command &command, ListKeys::Pane pane, bool inTrash) {
    const int here = pane == ListKeys::Sidebar ? InSidebar : pane == ListKeys::Items ? InItems : InDetails;
    return (command.where & here) && (inTrash || !command.trashOnly);
}

// The action of these keys, Pending if they only start a command, or None.
ListKeys::Action find(ListKeys::Pane pane, bool inTrash, QStringView keys) {
    for (const Command &command : commands) {
        if (worksHere(command, pane, inTrash) && command.keys.startsWith(keys))
            return command.keys.size() == keys.size() ? command.action : ListKeys::Pending;
    }
    return ListKeys::None;
}

// Keys on the way to a character or a Ctrl command. Super and Alt aren't: they
// lead to another window, and a pending d must not wait there for the return.
bool leadsToCommand(int key) {
    return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_AltGr || key == Qt::Key_Mode_switch
        || key == Qt::Key_CapsLock;
}

// The command an arrow key or its neighbours stand for, or nothing.
QString movement(int key) {
    switch (key) {
    case Qt::Key_Left: return "h";
    case Qt::Key_Down: return "j";
    case Qt::Key_Up: return "k";
    case Qt::Key_Right: return "l";
    case Qt::Key_Home: return "gg";
    case Qt::Key_End: return "G";
    case Qt::Key_PageUp: return QString::fromUtf16(ctrlU);
    case Qt::Key_PageDown: return QString::fromUtf16(ctrlD);
    default: return {};
    }
}

// The key as it is written in the table, or nothing if it can't be there.
QString written(int key, Qt::KeyboardModifiers modifiers, const QString &text) {
    if (modifiers == Qt::ControlModifier) {
        switch (key) {
        case Qt::Key_D: return QString::fromUtf16(ctrlD);
        case Qt::Key_L: return QString::fromUtf16(ctrlL);
        case Qt::Key_U: return QString::fromUtf16(ctrlU);
        default: return {};
        }
    }
    const auto held = modifiers & ~Qt::ShiftModifier;
    if (key == Qt::Key_Return || key == Qt::Key_Enter)
        return held ? QString() : QString::fromUtf16(enter);
    // AltGr can arrive as Ctrl+Alt and then still types a character. Alt alone
    // is a shortcut.
    if (held && held != (Qt::ControlModifier | Qt::AltModifier))
        return {};
    return text.size() == 1 && text[0].isPrint() ? text : QString();
}

} // namespace

ListKeys::Result ListKeys::press(Pane pane, bool inTrash, int key, Qt::KeyboardModifiers modifiers,
                                 const QString &text) {
    const bool waiting = !m_keys.isEmpty() || m_count > 0;
    if (leadsToCommand(key))
        return {waiting ? Pending : None, 1};
    modifiers &= ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
    if (key == Qt::Key_Escape && !modifiers) {
        reset();
        return {waiting ? None : Cancel, 1};
    }

    const QString moving = modifiers ? QString() : movement(key);
    const QString typed = moving.isEmpty() ? written(key, modifiers, text) : moving;
    // A movement key is a whole command, never the second key of one.
    if (typed.isEmpty() || (!moving.isEmpty() && !m_keys.isEmpty())) {
        reset();
        return {None, 1};
    }
    const QChar character = typed[0];
    if (m_keys.isEmpty() && ((character >= '1' && character <= '9') || (character == '0' && m_count > 0))) {
        m_count = qMin(maxCount, m_count * 10 + character.digitValue());
        return {Pending, 1};
    }

    if (typed == QStringView(ctrlL)) // locking never waits for a command
        reset();
    m_keys += typed;
    const Action action = find(pane, inTrash, m_keys);
    if (action == Pending)
        return {Pending, 1};
    const int count = std::exchange(m_count, 0);
    reset();
    return {action, action == None || (count == 0 && action != Bottom) ? 1 : count};
}

QList<ListKeys::Option> ListKeys::options(Pane pane, bool inTrash) const {
    QList<Option> all;
    for (const Command &command : commands) {
        if (!m_keys.isEmpty() && worksHere(command, pane, inTrash) && command.keys.startsWith(m_keys))
            all << Option{command.keys.toString(), command.action};
    }
    return all;
}

void ListKeys::reset() {
    m_keys.clear();
    m_count = 0;
}
