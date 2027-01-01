#include "terminallog.h"

#include <QRandomGenerator>

#include <utility>

namespace {

// A name as it goes into a line: short, and nothing in it breaks the line or
// turns its direction.
QString tidy(const QString &name) {
    constexpr int enough = 120;
    QString text = name.left(enough + 1).simplified();
    if (text.size() > enough) {
        text.truncate(text[enough - 1].isHighSurrogate() ? enough - 1 : enough);
        text += u'…';
    }
    for (QChar &c : text) {
        const bool joins = c == QChar(0x200c) || c == QChar(0x200d); // letters, or parts of an emoji
        if (c.category() == QChar::Other_Control || (c.category() == QChar::Other_Format && !joins))
            c = QChar::ReplacementCharacter;
    }
    return text.toUpper();
}

} // namespace

TerminalLog::TerminalLog(const Vault *vault, QObject *parent)
    : QAbstractListModel(parent), m_vault(vault), m_reaching(this) {
    m_reaching.setSingleShot(true);
    m_reaching.setInterval(260);
    connect(&m_reaching, &QTimer::timeout, this, &TerminalLog::tellReached);
}

// What happened

void TerminalLog::unlocked() {
    say(tr("ACCESS GRANTED"), Bright);
}

void TerminalLog::denied() {
    say(tr("ACCESS DENIED. the mainframe is not amused"), Bad);
}

void TerminalLog::vaultRead() {
    say(tr("%n records decrypted", nullptr, m_vault->count({})));
    joke();
}

void TerminalLog::syncStarted() {
    say(tr("syncing with HQ. pizza break"), Bright);
}

void TerminalLog::syncEnded(bool worked) {
    if (worked)
        say(tr("sync complete. 0 slices left"), Bright);
    else
        say(tr("uplink lost. going off the grid"), Bad);
}

void TerminalLog::effectsTurned(bool on) {
    say(on ? tr("theatrics: ENGAGED") : tr("theatrics: off"));
}

void TerminalLog::reached(const QString &itemId) {
    if (itemId == m_reached)
        return;
    m_reached = itemId;
    m_due = true;
    m_reaching.start();
}

void TerminalLog::tellReached() {
    if (std::exchange(m_placeDue, false) && m_place != m_vault->filter())
        tellPlace();
    if (!m_due)
        return;
    m_due = false;
    m_reaching.stop();
    const QString name = itemName(m_reached);
    if (!name.isEmpty())
        say(tr("target acquired: %1").arg(name), Bright);
}

void TerminalLog::dropItem() {
    if (std::exchange(m_due, false))
        m_reached.clear();
}

void TerminalLog::placeOpened() {
    dropItem();
    tellPlace();
}

void TerminalLog::tellPlace() {
    const Filter filter = m_vault->filter();
    m_place = filter;
    m_placeDue = false;
    QString place = tidy(m_vault->name({filter.place, filter.folderId, 0}));
    if (filter.type)
        place += " · " + tidy(m_vault->name({Filter::All, {}, filter.type}));
    say(tr("scanning sector: %1").arg(place));
}

void TerminalLog::placeReached() {
    dropItem();
    m_placeDue = true;
    m_reaching.start();
}

void TerminalLog::searched(int hits) {
    say(tr("grep -i ******** ............... %n HITS", nullptr, hits), Bright);
}

void TerminalLog::secretsTurned(bool shown) {
    tellReached();
    if (shown)
        say(tr("cracking cipher ................ CRACKED"), Bright);
    else
        say(tr("covering tracks ................ OK"));
}

void TerminalLog::siteOpened(const QString &itemId) {
    tellReached();
    const QString name = itemName(itemId);
    if (!name.isEmpty())
        say(tr("jacking in: %1").arg(name), Bright);
}

void TerminalLog::fieldCopied(const QString &itemId, const QString &fieldKey, bool whole, int seconds) {
    tellReached();
    QString label = fieldKey == "name" && m_vault->item(itemId) ? tr("Name") : QString();
    for (const Item::Field &field : m_vault->fields(itemId))
        if (field.key == fieldKey) // the name of a custom field is free text, and may be telling
            label = field.key.startsWith("fields.") ? tr("Custom field") : field.label;
    if (label.isEmpty())
        return;
    say((whole ? tr("%1 exfiltrated to clipboard") : tr("part of %1 exfiltrated to clipboard")).arg(tidy(label)), Bright);
    if (seconds > 0)
        say(tr("self-destruct armed: %1 s").arg(seconds), Bad);
}

void TerminalLog::rowCopied(const QString &rowKey) {
    tellReached();
    QString name = itemName(rowKey);
    const RowModel *const places = m_vault->sidebar();
    const int row = places->rowOf(rowKey);
    if (name.isEmpty() && row >= 0)
        name = tidy(places->index(row).data(places->roleNames().key("name")).toString());
    if (!name.isEmpty())
        say(tr("copied the name of %1").arg(name), Bright);
}

void TerminalLog::clipboardCleared() {
    say(tr("payload destroyed. we were never here"), Bright);
}

void TerminalLog::tellOf(const QString &line, const QString &name) {
    tellReached();
    if (!name.isEmpty())
        say(line.arg(name), Bright);
}

void TerminalLog::itemSaved(const QString &itemId) {
    tellOf(tr("patched: %1"), itemName(itemId));
}

void TerminalLog::itemTrashed(const QString &itemId) {
    tellOf(tr("out of the airlock: %1"), itemName(itemId));
}

void TerminalLog::itemRestored(const QString &itemId) {
    tellOf(tr("back from the dead: %1"), itemName(itemId));
}

void TerminalLog::itemMoved(const QString &itemId) {
    const Item *const item = m_vault->item(itemId);
    if (!item)
        return;
    const QString folder = item->folderId();
    const QString place = tidy(folder.isEmpty() ? m_vault->name({Filter::NoFolder}) : m_vault->folderName(folder));
    tellReached();
    say(tr("%1 beamed to sector %2").arg(itemName(itemId), place), Bright);
}

void TerminalLog::folderMade(const QString &folderId) {
    tellOf(tr("new sector charted: %1"), tidy(m_vault->folderName(folderId)));
}

void TerminalLog::folderRenamed(const QString &folderId) {
    tellOf(tr("sector now goes by: %1"), tidy(m_vault->folderName(folderId)));
}

void TerminalLog::offered(const QString &typed, const QList<std::pair<QString, QString>> &options) {
    if (options.isEmpty())
        return;
    tellReached();
    constexpr int gap = 3;
    QStringList cells;
    qsizetype longest = 0;
    for (const auto &[keys, what] : options) {
        cells << keys + "  " + what;
        longest = qMax(longest, cells.last().size());
    }
    // As many side by side as fit, and more if they would not all be in sight.
    const int count = int(cells.size());
    const int room = qMax(1, m_columns) + gap;
    const int lines = qMax(1, m_rows);
    const int across = qBound(1, qMax(room / int(longest + gap), (count + lines - 1) / lines), count);
    const int down = (count + across - 1) / across;
    const qsizetype width = qMin(longest, qsizetype(qMax(6, room / across - gap)));
    if (down < lines) // otherwise the bottom bar says it
        say(typed + u'…');
    for (int row = 0; row < down; ++row) {
        QString line;
        for (int at = row; at < count; at += down) {
            QString cell = cells[at];
            if (cell.size() > width)
                cell = cell.left(width - 1) + u'…';
            line += cell.leftJustified(width + gap);
        }
        say(line.trimmed(), Output);
    }
}

void TerminalLog::joke() {
    const QStringList jokes{
        tr("warming up the tubes ........... OK"),
        tr("feeding the hamster ............ FED"),
        tr("polishing the firewall ......... SHINY"),
        tr("blaming the intern ............. DONE"),
        tr("turning it off and on again .... WORKS"),
        tr("compiling excuses .............. 99%"),
        tr("asking the rubber duck ......... QUACK"),
        tr("hiding from the sysadmin ....... OK"),
    };
    say(jokes[QRandomGenerator::global()->bounded(jokes.size())]);
}

QString TerminalLog::itemName(const QString &id) const {
    const Item *const item = m_vault->item(id);
    if (!item)
        return {};
    const QString name = tidy(item->name());
    return name.isEmpty() ? tidy(tr("No name")) : name;
}

// The lines

void TerminalLog::say(const QString &text, Kind kind) {
    if (m_lines.size() == most) {
        beginRemoveRows({}, 0, 0);
        m_lines.removeFirst();
        endRemoveRows();
    }
    const int row = int(m_lines.size());
    beginInsertRows({}, row, row);
    m_lines << Line{text, kind, ++m_number};
    endInsertRows();
    emit happened(kind);
}

void TerminalLog::clear() {
    m_reaching.stop();
    m_due = m_placeDue = false;
    m_reached.clear();
    m_place.reset();
    beginResetModel();
    m_lines.clear();
    endResetModel();
}

int TerminalLog::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_lines.size());
}

QVariant TerminalLog::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid))
        return {};
    const Line &line = m_lines[index.row()];
    switch (role - Qt::UserRole) {
    case 0:
        return line.text;
    case 1:
        return line.kind;
    case 2:
        return line.number;
    default:
        return {};
    }
}

QHash<int, QByteArray> TerminalLog::roleNames() const {
    return {{Qt::UserRole, "line"}, {Qt::UserRole + 1, "kind"}, {Qt::UserRole + 2, "number"}};
}
