#include "folderpicker.h"

#include <QPointer>
#include <algorithm>
#include <utility>

#include "vault.h"

namespace {

const QString none = "none", create = "create";

} // namespace

FolderPicker::FolderPicker(Folders folders, Create create, QObject *parent)
    : QObject(parent), m_folders(std::move(folders)), m_create(std::move(create)), m_rows({"name"}) {}

void FolderPicker::ask(Question question) {
    close();
    m_question = std::move(question);
    list();
    m_row = startRow();
    emit changed();
}

void FolderPicker::close() {
    ++m_asked;
    m_question = {};
    m_text.clear();
    m_problem.clear();
    m_busy = false;
    m_row = -1;
    m_rows.update({});
    emit changed();
}

void FolderPicker::refresh() {
    if (!isOpen())
        return;
    const QString why = m_question.over ? m_question.over() : QString();
    if (!why.isEmpty()) {
        close();
        emit ended(why);
        return;
    }
    const QString here = m_rows.keys().value(m_row);
    list();
    m_row = m_rows.rowOf(here);
    // Another in its place could be taken for it.
    if (m_row < 0 && !here.isEmpty())
        m_problem = tr("That folder is no longer in this list. Choose one.");
    emit changed();
}

void FolderPicker::setText(const QString &text) {
    if (!isOpen() || m_busy || text == m_text)
        return;
    m_text = text;
    m_problem.clear();
    list();
    m_row = startRow();
    emit changed();
}

// Where Enter does what was meant. With nothing typed that is where the item is
// now. Else the folder of just this name, or of this name in another case, or
// the first one found. Without any it is neither "No folder", unless that was
// typed in full, nor "Create" beside it: either would be a surprise.
int FolderPicker::startRow() const {
    const QString name = m_text.trimmed().normalized(QString::NormalizationForm_C);
    if (name.isEmpty())
        return m_rows.rowOf(m_question.current.isEmpty() ? none : m_question.current);
    const QStringList keys = m_rows.keys();
    const auto called = [&](int row, Qt::CaseSensitivity sensitivity) {
        return m_rows.index(row).data(m_rows.roleNames().key("name")).toString().compare(name, sensitivity) == 0;
    };
    for (const auto sensitivity : {Qt::CaseSensitive, Qt::CaseInsensitive})
        for (int i = 0; i < keys.size(); ++i)
            if (keys[i] != none && keys[i] != create && called(i, sensitivity))
                return i;
    const int out = int(keys.indexOf(none));
    if (out != 0) // a folder comes first, or there is only "Create"
        return 0;
    return called(out, Qt::CaseInsensitive) || keys.size() == 1 ? out : -1;
}

void FolderPicker::list() {
    const auto plain = [](const QString &name) { return name.trimmed().normalized(QString::NormalizationForm_C); };
    const QString wanted = plain(m_text);
    QList<RowModel::Row> rows;
    for (const auto &[id, name] : m_folders(m_text))
        rows.append({id, {name}});
    // Once something is typed, a folder is meant sooner than none.
    if (Vault::matches(tr("No folder"), m_text))
        rows.insert(wanted.isEmpty() ? 0 : rows.size(), {none, {tr("No folder")}});
    const auto all = m_folders({});
    if (!wanted.isEmpty() && std::none_of(all.begin(), all.end(), [&](const auto &one) { return plain(one.second) == wanted; }))
        rows.append({create, {tr("Create “%1”").arg(wanted)}});
    m_rows.update(rows);
}

bool FolderPicker::press(int key, int modifiers, bool repeated) {
    const auto held = Qt::KeyboardModifiers(modifiers) & ~Qt::KeyboardModifiers(Qt::KeypadModifier);
    if (key == Qt::Key_Escape) {
        close();
        return true;
    }
    if (m_busy)
        return true;
    const bool control = held == Qt::ControlModifier;
    if (key == Qt::Key_Down || key == Qt::Key_Tab || (control && key == Qt::Key_N))
        moveTo(m_row + 1);
    else if (key == Qt::Key_Up || key == Qt::Key_Backtab || (control && key == Qt::Key_P))
        moveTo(m_row - 1);
    else if (key == Qt::Key_PageDown || (control && key == Qt::Key_D))
        moveTo(m_row + 6);
    else if (key == Qt::Key_PageUp || (control && key == Qt::Key_U))
        moveTo(m_row - 6);
    else if (key != Qt::Key_Return && key != Qt::Key_Enter)
        return false;
    else if (!repeated)
        choose();
    return true;
}

void FolderPicker::click(int row) {
    if (!isOpen() || m_busy)
        return;
    moveTo(row);
    choose();
}

void FolderPicker::moveTo(int row) {
    m_row = qBound(-1, qMax(0, row), m_rows.rowCount() - 1);
    m_problem.clear();
    emit changed();
}

void FolderPicker::choose() {
    const QString key = m_rows.keys().value(m_row);
    if (key.isEmpty()) {
        m_problem = tr("Choose one with the arrow keys first.");
        emit changed();
        return;
    }
    if (key != create) {
        const auto chosen = m_question.chosen;
        close();
        chosen(key == none ? QString() : key);
        return;
    }
    m_busy = true;
    m_problem.clear();
    emit changed();
    m_create(m_text.trimmed(), [self = QPointer<FolderPicker>(this), asked = m_asked](const QString &id, const QString &problem) {
        if (!self)
            return;
        if (self->m_asked != asked) {
            if (id.isEmpty())
                emit self->failed(problem);
            return;
        }
        self->m_busy = false;
        if (id.isEmpty()) {
            self->m_problem = problem;
            emit self->changed();
            return;
        }
        const auto chosen = self->m_question.chosen;
        self->close();
        chosen(id);
    });
}
