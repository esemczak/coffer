#include "choicebox.h"

#include <utility>

void ChoiceBox::ask(Question question) {
    dismiss();
    m_question = std::move(question);
    emit changed();
}

void ChoiceBox::press(int key, int modifiers, const QString &text, bool repeated) {
    if (!isOpen())
        return;
    const auto held = Qt::KeyboardModifiers(modifiers) & ~(Qt::KeypadModifier | Qt::ShiftModifier);
    const bool down = key == Qt::Key_PageDown || (key == Qt::Key_D && held == Qt::ControlModifier);
    if (down || key == Qt::Key_PageUp || (key == Qt::Key_U && held == Qt::ControlModifier)) {
        emit scrolled(down ? 1 : -1);
        return;
    }
    if (held)
        return;
    if (key == Qt::Key_Down || key == Qt::Key_Tab || text == "j")
        moveTo(row() + 1);
    else if (key == Qt::Key_Up || key == Qt::Key_Backtab || text == "k")
        moveTo(row() - 1);
    else if (key == Qt::Key_Home || text == "g")
        moveTo(0);
    else if (key == Qt::Key_End || text == "G")
        moveTo(int(options().size()) - 1);
    else if (repeated)
        return; // of the key that led here, perhaps
    else if (key == Qt::Key_Return || key == Qt::Key_Enter)
        choose(row());
    else if (key == Qt::Key_Escape)
        dismiss();
}

void ChoiceBox::moveTo(int row) {
    m_question.row = qBound(0, row, int(options().size()) - 1);
    emit changed();
}

void ChoiceBox::choose(int row) {
    if (row < 0 || row >= options().size())
        return;
    const auto chosen = std::exchange(m_question, {}).chosen;
    emit changed();
    if (chosen) // last: it may ask the next one
        chosen(row);
}

void ChoiceBox::dismiss() {
    const auto dismissed = std::exchange(m_question, {}).dismissed;
    emit changed();
    if (dismissed)
        dismissed();
}
