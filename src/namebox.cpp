#include "namebox.h"

#include <utility>

void NameBox::ask(Question question) {
    close();
    m_question = std::move(question);
    emit changed();
    emit asked();
}

void NameBox::close() {
    ++m_number;
    m_question = {};
    m_busy = false;
    m_problem.clear();
    emit changed();
}

void NameBox::fail(const QString &problem) {
    m_busy = false;
    m_problem = problem;
    emit changed();
}

void NameBox::accept(const QString &text) {
    if (!isOpen() || m_busy)
        return;
    m_busy = true;
    m_problem.clear();
    emit changed();
    const auto given = m_question.given; // it may close this
    given(text);
}
