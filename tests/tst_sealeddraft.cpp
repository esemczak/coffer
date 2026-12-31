#include <QtTest>

#include "sealeddraft.h"

class SealedDraftTests : public QObject {
    Q_OBJECT

private slots:
    void sealedDraftIsUnreadable() {
        SealedDraft sealed;
        sealed.setWork(1024);
        const QByteArray plain = R"({"name":"marked-name","password":"marked-pass"})";
        QByteArray text = plain;
        text.detach();
        QVERIFY(!sealed.seal(text)); // no key
        QVERIFY(text.isEmpty() && !sealed.waiting());

        const auto unlock = [&](const QString &password) {
            sealed.makeKeys(password);
            sealed.pool()->waitForDone();
            QVERIFY(sealed.ready());
        };
        const auto seal = [&] {
            text = plain;
            QVERIFY(sealed.seal(text));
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
        QVERIFY(!sealed.seal(text)); // the key is gone
        QVERIFY(text.isEmpty());
        sealed.setSealed(first);
        QVERIFY(!sealed.canOpen() && !sealed.open()); // nor can it be opened without one
        QCOMPARE(sealed.sealed(), first); // but it stays

        sealed.setSealed(first);
        unlock("invented");
        QCOMPARE(sealed.open(), plain);
        QVERIFY(!sealed.waiting() && !sealed.open());
        seal(); // each unlock has its own salt
        QVERIFY(sealed.sealed().first(16) != first.first(16));

        for (const char *wrong : {"Invented", "invented ", "x"}) {
            sealed.setSealed(first);
            unlock(wrong);
            QVERIFY(sealed.canOpen()); // it can be tried, and is given up then
            QVERIFY2(!sealed.open() && !sealed.waiting(), wrong);
        }
        for (qsizetype at = 0; at < first.size(); at += at < 48 ? 1 : 7) {
            QByteArray changed = first;
            changed[at] = char(changed[at] ^ 1);
            sealed.setSealed(changed);
            unlock("invented");
            QVERIFY2(!sealed.open(), qPrintable(QString::number(at)));
        }
        for (const QByteArray &cut : {first.first(first.size() - 1), first.first(44), first.first(10), first + 'x'}) {
            sealed.setSealed(cut);
            unlock("invented");
            QVERIFY(!sealed.open());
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
        QVERIFY(sealed.seal(text));
        const QByteArray kept = sealed.sealed();
        QSignalSpy made(&sealed, &SealedDraft::made);
        unlock(3); // which scrypt refuses
        QTRY_VERIFY(!made.isEmpty()); // it is told all the same
        QVERIFY(!sealed.canOpen() && !sealed.open());
        QCOMPARE(sealed.sealed(), kept);
        unlock(1024);
        QVERIFY(sealed.canOpen());
        QCOMPARE(sealed.open(), QByteArray("invented text"));
    }

    // Against what others make of the same password, salt and nonce.
    void encryptionIsTheStandardOne() {
        SealedDraft sealed;
        sealed.setWork(1024);
        // Node: scryptSync with N 1024, r 8, p 1, and createCipheriv("aes-256-gcm").
        sealed.setSealed(QByteArray::fromHex("07070707070707070707070707070707090909090909090909090909dae139ef58e7f809af492293d7d4d9bf4a4c93c8787691e415e623f56d"));
        sealed.makeKeys(QString::fromUtf8("zażółć"));
        sealed.pool()->waitForDone();
        QCOMPARE(sealed.open(), QByteArray("invented text"));
    }
};

QTEST_GUILESS_MAIN(SealedDraftTests)
#include "tst_sealeddraft.moc"
