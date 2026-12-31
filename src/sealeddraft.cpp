#include "sealeddraft.h"

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>

#include <atomic>
#include <climits>

namespace {

constexpr int saltSize = 16, nonceSize = 12, tagSize = 16, headSize = saltSize + nonceSize + tagSize;
constexpr int keySize = 32;

template <typename T, void (*release)(T *)> struct Release {
    void operator()(T *it) const { release(it); }
};
using Cipher = std::unique_ptr<EVP_CIPHER, Release<EVP_CIPHER, EVP_CIPHER_free>>;
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, Release<EVP_CIPHER_CTX, EVP_CIPHER_CTX_free>>;
using Kdf = std::unique_ptr<EVP_KDF, Release<EVP_KDF, EVP_KDF_free>>;
using KdfContext = std::unique_ptr<EVP_KDF_CTX, Release<EVP_KDF_CTX, EVP_KDF_CTX_free>>;

unsigned char *bytesOf(QByteArray &bytes) {
    return reinterpret_cast<unsigned char *>(bytes.data());
}
const unsigned char *bytesOf(const QByteArray &bytes) {
    return reinterpret_cast<const unsigned char *>(bytes.constData());
}

QByteArray randomBytes(int count) {
    QByteArray bytes(count, 0);
    return RAND_bytes(bytesOf(bytes), count) == 1 ? bytes : QByteArray();
}

bool derive(const QByteArray &password, const QByteArray &salt, quint64 n, unsigned char *key) {
    const Kdf kdf(EVP_KDF_fetch(nullptr, "SCRYPT", nullptr));
    const KdfContext context(kdf ? EVP_KDF_CTX_new(kdf.get()) : nullptr);
    if (!context)
        return false;
    uint64_t work = n, most = 256 * 1024 * 1024;
    uint32_t blocks = 8, lanes = 1;
    const auto text = [](const char *name, const QByteArray &bytes) { // which it only reads
        return OSSL_PARAM_construct_octet_string(name, const_cast<char *>(bytes.constData()), size_t(bytes.size()));
    };
    const OSSL_PARAM parameters[] = {
        text(OSSL_KDF_PARAM_PASSWORD, password),
        text(OSSL_KDF_PARAM_SALT, salt),
        OSSL_PARAM_construct_uint64(OSSL_KDF_PARAM_SCRYPT_N, &work),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_SCRYPT_R, &blocks),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_SCRYPT_P, &lanes),
        OSSL_PARAM_construct_uint64(OSSL_KDF_PARAM_SCRYPT_MAXMEM, &most),
        OSSL_PARAM_construct_end(),
    };
    return EVP_KDF_derive(context.get(), key, keySize, parameters) > 0;
}

} // namespace

struct SealedDraft::Password {
    ~Password() { wipe(text); }
    QByteArray text;
};

// Shared with the thread that makes it, and wiped once both let go of it.
struct SealedDraft::Key {
    enum State { Making, Made, Failed };

    ~Key() { OPENSSL_cleanse(bytes, sizeof bytes); }
    QByteArray salt;
    unsigned char bytes[keySize] = {};
    std::atomic<State> state = Making; // the bytes are for others only once this is Made
    std::atomic<bool> wanted = true;
};

SealedDraft::SealedDraft(QObject *parent) : QObject(parent) {}

SealedDraft::~SealedDraft() {
    dropKeys();
    m_pool.waitForDone(); // it tells this object
}

void SealedDraft::wipe(QByteArray &bytes) {
    if (!bytes.isEmpty())
        OPENSSL_cleanse(bytes.data(), size_t(bytes.size()));
    bytes.clear();
}

// Keys

void SealedDraft::makeKeys(const QString &password) {
    dropKeys();
    const auto given = std::make_shared<Password>();
    given->text = password.toUtf8();
    if (const QByteArray salt = randomBytes(saltSize); !salt.isEmpty())
        m_key = make(salt, m_work, given);
    if (waiting())
        m_opening = make(m_sealed.first(qMin(m_sealed.size(), qsizetype(saltSize))), m_openingWork, given);
}

std::shared_ptr<SealedDraft::Key> SealedDraft::make(const QByteArray &salt, quint64 work,
                                                    const std::shared_ptr<Password> &password) {
    const auto key = std::make_shared<Key>();
    key->salt = salt;
    m_pool.start([this, key, password, work] {
        if (!key->wanted)
            return;
        key->state = derive(password->text, key->salt, work, key->bytes) ? Key::Made : Key::Failed;
        QMetaObject::invokeMethod(this, [this] {
            if ((m_key || m_opening) && ready())
                emit made();
        }, Qt::QueuedConnection);
    });
    return key;
}

void SealedDraft::dropKeys() {
    for (std::shared_ptr<Key> *key : {&m_key, &m_opening}) {
        if (*key)
            (*key)->wanted = false;
        key->reset();
    }
}

bool SealedDraft::ready() const {
    return (!m_key || m_key->state != Key::Making) && (!m_opening || m_opening->state != Key::Making);
}

// What is kept

bool SealedDraft::seal(QByteArray &plain, const QByteArray &owner) {
    drop();
    const auto encrypted = [&]() -> QByteArray {
        const QByteArray nonce = randomBytes(nonceSize);
        if (!canSeal() || owner.isEmpty() || nonce.isEmpty() || plain.isEmpty() || plain.size() > INT_MAX / 2)
            return {};
        const Cipher cipher(EVP_CIPHER_fetch(nullptr, "AES-256-GCM", nullptr));
        const CipherContext context(EVP_CIPHER_CTX_new());
        QByteArray tag(tagSize, 0), text(plain.size(), 0);
        int size = 0, rest = 0;
        const bool done = cipher && context
            && EVP_EncryptInit_ex2(context.get(), cipher.get(), m_key->bytes, bytesOf(nonce), nullptr) == 1
            // Without an output it is additional data: bound to the text, and not kept in it.
            && EVP_EncryptUpdate(context.get(), nullptr, &size, bytesOf(owner), int(owner.size())) == 1
            && EVP_EncryptUpdate(context.get(), bytesOf(text), &size, bytesOf(std::as_const(plain)), int(plain.size())) == 1
            && size == text.size() // a stream cipher, so nothing is left for the end
            && EVP_EncryptFinal_ex(context.get(), bytesOf(text) + size, &rest) == 1 && rest == 0
            && EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_GET_TAG, tagSize, tag.data()) == 1;
        return done ? m_key->salt + nonce + tag + text : QByteArray();
    };
    m_sealed = encrypted();
    wipe(plain);
    m_owner = waiting() ? owner : QByteArray();
    return waiting();
}

bool SealedDraft::canSeal() const {
    return m_key && m_key->state == Key::Made;
}

bool SealedDraft::canOpen() const {
    return waiting() && canSeal() && m_opening && m_opening->state == Key::Made;
}

std::optional<QByteArray> SealedDraft::open(const QByteArray &owner) {
    if (!canOpen())
        return std::nullopt;
    const QByteArray sealed = std::exchange(m_sealed, {});
    const auto key = std::exchange(m_opening, {});
    m_owner.clear();
    if (owner.isEmpty() || sealed.size() <= headSize || sealed.size() > INT_MAX)
        return std::nullopt;
    const Cipher cipher(EVP_CIPHER_fetch(nullptr, "AES-256-GCM", nullptr));
    const CipherContext context(EVP_CIPHER_CTX_new());
    const unsigned char *const from = bytesOf(sealed);
    QByteArray tag = sealed.sliced(saltSize + nonceSize, tagSize), plain(sealed.size() - headSize, 0);
    int size = 0, rest = 0;
    const bool done = cipher && context
        && EVP_DecryptInit_ex2(context.get(), cipher.get(), key->bytes, from + saltSize, nullptr) == 1
        && EVP_DecryptUpdate(context.get(), nullptr, &size, bytesOf(owner), int(owner.size())) == 1
        && EVP_DecryptUpdate(context.get(), bytesOf(plain), &size, from + headSize, int(plain.size())) == 1
        && size == plain.size()
        && EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_SET_TAG, tagSize, tag.data()) == 1
        && EVP_DecryptFinal_ex(context.get(), bytesOf(plain) + size, &rest) == 1 && rest == 0;
    if (!done) {
        wipe(plain); // what came out is not to be used
        return std::nullopt;
    }
    return plain;
}

void SealedDraft::drop() {
    m_sealed.clear();
    m_owner.clear();
}
