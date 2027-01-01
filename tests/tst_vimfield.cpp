#include <QClipboard>
#include <QInputMethodEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QtTest>

#include <memory>

#include "vimfield.h"

// Everything a TextEdit treats in a special way, one character each.
static const QString odd = QString("a") + QChar(0) + "b" + QChar(QChar::ParagraphSeparator) + "c\rd" + QChar(0xfffc)
                           + "e" + QChar(0xfdd0) + "f" + QChar(0xfdd1) + "g" + QChar(QChar::LineSeparator) + "h\te";

class VimFieldTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QQuickWindow> m_window;
    VimField *m_field = nullptr;
    QStringList m_yanked;
    QList<int> m_left;
    int m_passwords = 0;

    void open(const QString &text, bool multiline = true) { m_field->open(text, multiline, true); }
    void type(const QString &keys) {
        for (const QChar c : keys)
            QTest::keyClick(m_window.get(), c.toLatin1());
    }
    void press(int key, Qt::KeyboardModifiers held = {}) { QTest::keyClick(m_window.get(), Qt::Key(key), held); }
    void repeat(int key, const QString &text) {
        QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, text, true);
        QCoreApplication::sendEvent(m_window.get(), &event);
    }

private slots:
    void init() {
        m_yanked.clear();
        m_left.clear();
        m_passwords = 0;
        m_window = std::make_unique<QQuickWindow>();
        m_field = new VimField(m_window->contentItem());
        connect(m_field, &VimField::yanked, this, [this](const QString &text) { m_yanked << text; });
        connect(m_field, &VimField::leaving, this, [this](int towards) { m_left << towards; });
        connect(m_field, &VimField::passwordWanted, this, [this] { ++m_passwords; });
        m_window->show();
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_field->forceActiveFocus();
    }

    void cleanup() { m_window.reset(); }

    void windowsLineBreaksCountOnce() {
        const QString stored = "ab\r\ncd\r\nef";
        open(stored);
        QCOMPARE(m_field->shownText(), QString("ab\ncd\nef"));
        type("j");
        QCOMPARE(m_field->cursorStart(), 3);
        QCOMPARE(m_field->cursorEnd(), 4);
        type("jl");
        QCOMPARE(m_field->cursorStart(), 7);
        type("k");
        m_field->pointAt(6, false);
        QCOMPARE(m_field->cursorStart(), 6);
        type("Vk");
        QCOMPARE(m_field->selectionStart(), 3);
        QCOMPARE(m_field->selectionEnd(), 8);
        type("y");
        QCOMPARE(m_yanked, QStringList{"cd\r\nef"});
        QCOMPARE(m_field->text(), stored);
    }

    // Or the cursor would be drawn beside its character.
    void shownTextFitsATextEdit_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("multiline");
        QTest::newRow("line breaks") << "a\r\nb\nc\rd\r\n" << true;
        QTest::newRow("line breaks in one line") << "a\r\nb\nc\rd\r\n" << false;
        QTest::newRow("odd characters") << odd << true;
        QTest::newRow("odd characters in one line") << odd << false;
    }

    void shownTextFitsATextEdit() {
        QFETCH(QString, text);
        QFETCH(bool, multiline);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nTextEdit { textFormat: TextEdit.PlainText }", {});
        std::unique_ptr<QObject> edit(component.create());
        QVERIFY(edit);
        const QString shown = VimField::shown(text, multiline);
        edit->setProperty("text", shown);
        QCOMPARE(edit->property("length").toInt(), shown.size());
        QCOMPARE(edit->property("text").toString(), shown);
        open(text, multiline);
        QCOMPARE(m_field->shownText(), shown);
        QCOMPARE(m_field->text(), text);
        QVERIFY(multiline || !shown.contains('\n'));
        // The last character is where the cursor goes last.
        type("GV");
        QCOMPARE(m_field->selectionEnd(), shown.size());
    }

    void passwordFromInsideAText_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<int>("passwords");
        QTest::addColumn<QStringList>("yanked");
        QTest::newRow("yp") << "yp" << 1 << QStringList();
        QTest::newRow("3yp") << "3yp" << 1 << QStringList();
        QTest::newRow("ypyw") << "ypyw" << 1 << QStringList{"one "};
        QTest::newRow("yiw") << "yiw" << 0 << QStringList{"one"};
        QTest::newRow("y$") << "y$" << 0 << QStringList{"one pay two"};
        QTest::newRow("yy") << "yy" << 0 << QStringList{"one pay two"};
        QTest::newRow("yfp") << "yfp" << 0 << QStringList{"one p"};
        QTest::newRow("ytp") << "ytp" << 0 << QStringList{"one "};
        QTest::newRow("fyp") << "fyp" << 0 << QStringList();
        QTest::newRow("y2p") << "y2p" << 0 << QStringList();
        QTest::newRow("vyp") << "vyp" << 0 << QStringList{"o"};
        QTest::newRow("p") << "p" << 0 << QStringList();
    }

    void passwordFromInsideAText() {
        QFETCH(QString, keys);
        QFETCH(QStringList, yanked);
        open("one pay two", false);
        type(keys);
        QTEST(m_passwords, "passwords");
        QCOMPARE(m_yanked, yanked);
        QCOMPARE(m_field->text(), QString("one pay two"));
    }

    void leavesOnlyWhenIdle() {
        open("one two");
        type("v");
        QCOMPARE(m_field->mode(), QString("visual"));
        press(Qt::Key_Escape);
        type("2");
        press(Qt::Key_Escape);
        type("y");
        press(Qt::Key_Escape);
        QCOMPARE(m_left, QList<int>());
        QCOMPARE(m_field->mode(), QString("normal"));
        press(Qt::Key_Escape);
        QCOMPARE(m_left, QList<int>{0});
        type(":");
        QCOMPARE(m_field->mode(), QString("command"));
        type("q");
        QCOMPARE(m_field->message(), QString(":q"));
        press(Qt::Key_Return);
        QCOMPARE(m_left, (QList<int>{0, 0}));
        press(Qt::Key_Tab);
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(m_left, (QList<int>{0, 0, 1, -1}));
        for (const bool multiline : {true, false}) {
            m_left.clear();
            open("one two", multiline);
            type("jk");
            QCOMPARE(m_left, (QList<int>{1, -1}));
        }
        m_left.clear();
        open("one\ntwo");
        type("jk"); // to the other line and back
        QCOMPARE(m_left, QList<int>());
    }

    // Dead keys and compose sequences arrive this way too.
    void inputMethodTextIsKeys() {
        const QString text = "say \"hello you\" now";
        open(text);
        const auto commit = [&](const QString &typed) {
            QInputMethodEvent event;
            event.setCommitString(typed);
            QCoreApplication::sendEvent(m_field, &event);
        };
        commit("yi\"");
        QCOMPARE(m_yanked, QStringList{"hello you"});
        commit("x");
        commit("i");
        commit("ż");
        QCOMPARE(m_field->text(), text);
        QCOMPARE(m_field->mode(), QString("normal"));
        const auto hints = Qt::InputMethodHints(m_field->inputMethodQuery(Qt::ImHints).toInt());
        QVERIFY(hints & Qt::ImhSensitiveData);
        QVERIFY(hints & Qt::ImhNoPredictiveText);
        QCOMPARE(m_field->inputMethodQuery(Qt::ImSurroundingText).toString(), QString());
    }

    void heldKeysOnlyMove() {
        open("one two three\nfour");
        type("y");
        repeat(Qt::Key_Y, "y");
        QCOMPARE(m_yanked, QStringList());
        press(Qt::Key_Escape);
        type("w");
        repeat(Qt::Key_W, "w");
        QCOMPARE(m_field->cursorStart(), 8);
        repeat(Qt::Key_Left, {});
        QCOMPARE(m_field->cursorStart(), 7);
        repeat(Qt::Key_V, "v");
        QCOMPARE(m_field->mode(), QString("normal"));
        repeat(Qt::Key_Escape, {});
        QCOMPARE(m_left, QList<int>());
    }

    void halfPages() {
        QStringList lines;
        for (int i = 0; i < 40; ++i)
            lines << QString::number(i % 10);
        open(lines.join('\n'));
        press(Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(m_field->cursorStart(), 20);
        press(Qt::Key_PageDown);
        QCOMPARE(m_field->cursorStart(), 40);
        press(Qt::Key_U, Qt::ControlModifier);
        QCOMPARE(m_field->cursorStart(), 20);
        open("1", false);
        press(Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(m_left, QList<int>());
    }

    void mouseSelects() {
        open("one two three");
        m_field->pointAt(4, false);
        QCOMPARE(m_field->cursorStart(), 4);
        m_field->pointAt(6, true);
        QCOMPARE(m_field->mode(), QString("visual"));
        QCOMPARE(m_field->selectionStart(), 4);
        QCOMPARE(m_field->selectionEnd(), 7);
        type("y");
        QCOMPARE(m_yanked, QStringList{"two"});
        m_field->pointAt(6, true);
        m_field->pointAt(0, false);
        QCOMPARE(m_field->mode(), QString("normal"));
        QCOMPARE(m_field->selectionStart(), m_field->selectionEnd());
        m_field->pointAt(1000, false);
        QCOMPARE(m_field->cursorStart(), 12);
    }

    void flashesWhatWasCopied_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<int>("start");
        QTest::addColumn<int>("end");
        QTest::newRow("a word") << "jwyiw" << 7 << 11;
        QTest::newRow("backwards") << "jwyb" << 3 << 7;
        QTest::newRow("a line, from its middle") << "jwyy" << 3 << 11;
        QTest::newRow("a selection") << "jwvby" << 3 << 8;
    }

    void flashesWhatWasCopied() {
        QFETCH(QString, keys);
        open("ab\r\ntwo word\r\nx");
        QSignalSpy flashed(m_field, &VimField::flashed);
        type(keys);
        QCOMPARE(m_yanked.size(), 1);
        QCOMPARE(flashed.size(), 1);
        QTEST(flashed[0][0].toInt(), "start");
        QTEST(flashed[0][1].toInt(), "end");
    }

    void changingTextTellsWhatIsAskedFor() {
        QSignalSpy asked(m_field, &VimField::asked);
        m_field->open("one", false, false);
        press(Qt::Key_S, Qt::ControlModifier);
        for (const char *command : {":w", ":q", ":q!", ":wq"}) {
            type(command);
            press(Qt::Key_Return);
        }
        QList<int> events;
        for (const auto &one : asked)
            events << one[0].toInt();
        QCOMPARE(events, (QList<int>{VimText::Save, VimText::Save, VimText::Close, VimText::Discard, VimText::SaveAndClose}));
        QCOMPARE(m_left, QList<int>());
        press(Qt::Key_Escape); // never leaves
        QCOMPARE(m_left, QList<int>());
        type("jk");
        QCOMPARE(m_left, (QList<int>{1, -1}));
    }

    void systemClipboardInAFieldThatChanges() {
        QSignalSpy copying(m_field, &VimField::copying);
        const auto both = Qt::ControlModifier | Qt::ShiftModifier;
        QGuiApplication::clipboard()->setText("two\nthree ");
        m_field->open("one four", false, false);
        type("w");
        press(Qt::Key_V, both);
        QVERIFY2(m_field->text().startsWith("one two"), qPrintable(m_field->text()));
        QVERIFY(m_field->text().endsWith("three four"));
        m_field->open("one four", false, false);
        press(Qt::Key_C, both);
        type("wviw");
        press(Qt::Key_C, both);
        QCOMPARE(copying.size(), 2);
        QCOMPARE(copying[0][0].toString(), QString("one four"));
        QCOMPARE(copying[1][0].toString(), QString("four"));
        m_field->open("one", false, true); // not to be changed
        press(Qt::Key_V, both);
        QCOMPARE(m_field->text(), QString("one"));
    }

    // The key that led into the text may still be down.
    void heldKeyTypesNothingInAFreshText() {
        m_field->open("one", false, false);
        m_field->press("i");
        repeat(Qt::Key_I, "i");
        QCOMPARE(m_field->text(), QString("one"));
        type("x");
        repeat(Qt::Key_X, "x");
        QCOMPARE(m_field->text(), QString("xxone"));
    }

    void compositionShowsUntilItIsCommitted() {
        const auto compose = [&](const QString &preedit, const QString &commit) {
            QInputMethodEvent event(preedit, {});
            event.setCommitString(commit);
            QCoreApplication::sendEvent(m_field, &event);
        };
        m_field->open("one two", false, false);
        compose("ni", {}); // in normal mode it is no text
        QCOMPARE(m_field->shownText(), QString("one two"));
        type("wi");
        compose("ni", {});
        QCOMPARE(m_field->shownText(), QString("one nitwo"));
        QCOMPARE(m_field->cursorStart(), 6);
        QCOMPARE(m_field->text(), QString("one two"));
        QVERIFY(m_field->composing());
        compose("x", "N");
        QCOMPARE(m_field->text(), QString("one Ntwo"));
        QCOMPARE(m_field->shownText(), QString("one Nxtwo"));
        compose("", "");
        QCOMPARE(m_field->shownText(), QString("one Ntwo"));
        QVERIFY(!m_field->composing());
        compose("ab", {});
        m_field->commitInput();
        QCOMPARE(m_field->text(), QString("one Nabtwo"));
        QVERIFY(!m_field->composing());
        compose("cd", {});
        m_field->pointAt(0, false); // a click ends it too
        QCOMPARE(m_field->text(), QString("one Nabcdtwo"));
        QCOMPARE(m_field->cursorStart(), 0);
        compose("secret", {});
        m_field->close();
        QCOMPARE(m_field->shownText(), QString());
        m_field->open("new", false, false);
        QCOMPARE(m_field->shownText(), QString("new"));
    }

    void closingForgets() {
        open("invented secret");
        type("v");
        m_field->close();
        QCOMPARE(m_field->text(), QString());
        QCOMPARE(m_field->shownText(), QString());
        QCOMPARE(m_field->selectionEnd(), 0);
        type("yy"); // and no crash
        QCOMPARE(m_yanked, QStringList());
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(VimFieldTests)
#include "tst_vimfield.moc"
