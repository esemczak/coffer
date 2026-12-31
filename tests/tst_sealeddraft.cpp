#include <QtTest>

#include "sealeddraft.h"

class SealedDraftTests : public QObject {
    Q_OBJECT

    const QByteArray owner = "[\"user-1\",null]";

private slots:
    void sealedDraftIsUnreadable() {
        SealedDraft sealed;
        sealed.setWork(1024);
        const QByteArray plain = R"({"name":"marked-name","password":"marked-pass"})";
        QByteArray text = plain;
        text.detach();
        QVERIFY(!sealed.seal(text, owner)); // no key
        QVERIFY(text.isEmpty() && !sealed.waiting());

        const auto unlock = [&](const QString &password) {
            sealed.makeKeys(password);
            sealed.pool()->waitForDone();
            QVERIFY(sealed.ready());
        };
        const auto seal = [&] {
            text = plain;
            QVERIFY(sealed.seal(text, owner));
            QVERIFY(text.isEmpty() && sealed.waiting());
        };
        unlock("invented");
        seal();
        const QByteArray first = sealed.sealed();
        QVERIFY(!first.contains("marked") && !first.contains("name"));
        QVERIFY(!first.contains("invented"));
        QVERIFY(first.size() >= plain.size() + 16 + 12 + 16);
        seal(); // never the same twice: another nonce
        QVERIFY(sealed.sealed() != first);
        QCOMPARE(sealed.sealed().first(16), first.first(16));
        QVERIFY(sealed.sealed().sliced(16, 12) != first.sliced(16, 12));

        sealed.dropKeys();
        text = plain;
        QVERIFY(!sealed.seal(text, owner)); // the key is gone
        QVERIFY(text.isEmpty());
        sealed.setSealed(first);
        QVERIFY(!sealed.canOpen() && !sealed.open(owner)); // nor can it be opened without one
        QCOMPARE(sealed.sealed(), first); // but it stays

        sealed.setSealed(first);
        unlock("invented");
        QCOMPARE(sealed.open(owner), plain);
        QVERIFY(!sealed.waiting() && !sealed.open(owner));
        seal(); // each unlock has its own salt
        QVERIFY(sealed.sealed().first(16) != first.first(16));

        for (const char *wrong : {"Invented", "invented ", "x"}) {
            sealed.setSealed(first);
            unlock(wrong);
            QVERIFY(sealed.canOpen()); // it can be tried, and is given up then
            QVERIFY2(!sealed.open(owner) && !sealed.waiting(), wrong);
        }
        for (qsizetype at = 0; at < first.size(); at += at < 48 ? 1 : 7) {
            QByteArray changed = first;
            changed[at] = char(changed[at] ^ 1);
            sealed.setSealed(changed);
            unlock("invented");
            QVERIFY2(!sealed.open(owner), qPrintable(QString::number(at)));
        }
        for (const QByteArray &cut : {first.first(first.size() - 1), first.first(44), first.first(10), first + 'x'}) {
            sealed.setSealed(cut);
            unlock("invented");
            QVERIFY(!sealed.open(owner));
        }
    }

    void keyThatFailsKeepsIt() {
        SealedDraft sealed;
        const auto unlock = [&](quint64 work) {
            sealed.setWork(work);
            sealed.makeKeys("invented");
            sealed.pool()->waitForDone();
            QVERIFY(sealed.ready());
        };
        unlock(1024);
        QByteArray text = "invented text";
        QVERIFY(sealed.seal(text, owner));
        const QByteArray kept = sealed.sealed();
        QSignalSpy made(&sealed, &SealedDraft::made);
        unlock(3); // which scrypt refuses
        QTRY_VERIFY(!made.isEmpty()); // it is told all the same
        QVERIFY(!sealed.canOpen() && !sealed.open(owner));
        QCOMPARE(sealed.sealed(), kept);
        unlock(1024);
        QVERIFY(sealed.canOpen());
        QCOMPARE(sealed.open(owner), QByteArray("invented text"));
    }

    // Then the next lock could not keep it: it is not brought back either.
    void onlyTheNextKeyFails() {
        SealedDraft sealed;
        sealed.setWork(1024);
        const auto unlock = [&] {
            sealed.makeKeys("invented");
            sealed.pool()->waitForDone();
        };
        unlock();
        QByteArray text = "invented text";
        QVERIFY(sealed.canSeal() && sealed.seal(text, owner));
        const QByteArray kept = sealed.sealed();
        sealed.setNextWork(3); // which scrypt refuses
        unlock();
        QVERIFY(sealed.ready() && !sealed.canSeal());
        QVERIFY(!sealed.canOpen() && !sealed.open(owner));
        QCOMPARE(sealed.sealed(), kept);
        sealed.setWork(1024);
        unlock();
        QCOMPARE(sealed.open(owner), QByteArray("invented text"));
    }

    // Bound by the encryption itself, not only by what belongsTo() compares.
    void opensOnlyForItsOwner() {
        SealedDraft sealed;
        sealed.setWork(1024);
        const auto unlock = [&] {
            sealed.makeKeys("invented");
            sealed.pool()->waitForDone();
        };
        unlock();
        QByteArray text = "invented text";
        QVERIFY(!sealed.seal(text, {})); // nobody's
        QVERIFY(text.isEmpty() && !sealed.waiting());
        text = "invented text";
        QVERIFY(sealed.seal(text, owner));
        QVERIFY(sealed.belongsTo(owner) && !sealed.belongsTo({}));
        const QByteArray kept = sealed.sealed();
        for (const char *other : {"[\"user-2\",null]", "[\"user-1\",\"https://a.example\"]", "[\"user-1\",null] ", ""}) {
            sealed.setSealed(kept);
            unlock();
            QVERIFY(!sealed.belongsTo(other));
            QVERIFY2(!sealed.open(other), other);
        }
        sealed.setSealed(kept);
        unlock();
        QCOMPARE(sealed.open(owner), QByteArray("invented text"));
    }

    // Against what others make of the same password, salt and nonce.
    void encryptionIsTheStandardOne() {
        SealedDraft sealed;
        sealed.setWork(1024);
        // Node: scryptSync with N 1024, r 8, p 1, and createCipheriv("aes-256-gcm") with setAAD.
        sealed.setSealed(QByteArray::fromHex("07070707070707070707070707070707090909090909090909090909ee850ecd87398649f2e05e50683123e24a4c93c8787691e415e623f56d"));
        sealed.makeKeys(QString::fromUtf8("zażółć"));
        sealed.pool()->waitForDone();
        QCOMPARE(sealed.open(owner), QByteArray("invented text"));
    }
};

QTEST_GUILESS_MAIN(SealedDraftTests)
#include "tst_sealeddraft.moc"
