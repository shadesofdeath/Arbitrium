#include "ed25519.h"

extern "C" {
#include "thirdparty/tweetnacl.h"

/// TweetNaCl's key generation and signing draw randomness through this symbol, so the
/// object file references it even though nothing in this program calls either. Only
/// verification runs here, and verification needs no randomness; a call would mean the
/// private-key half of the library has been reached, which is a bug worth stopping on.
void randombytes(unsigned char *, unsigned long long)
{
    qFatal("Ed25519: randombytes() reached — nothing in Arbitrium signs or makes keys");
}
}

namespace Ed25519 {

bool verify(const QByteArray &message, const QByteArray &signature, const QByteArray &publicKey)
{
    if (signature.size() != SignatureBytes || publicKey.size() != PublicKeyBytes)
        return false;

    // crypto_sign_open takes the signature and the message as one buffer (signature
    // first) and needs an output buffer of the same length, into which it copies the
    // message on success and zeroes on failure. The message is not needed back — the
    // caller still holds it — so the output is scratch.
    const QByteArray signed_ = signature + message;
    QByteArray scratch(signed_.size(), Qt::Uninitialized);
    unsigned long long length = 0;
    return crypto_sign_open(reinterpret_cast<unsigned char *>(scratch.data()), &length,
                            reinterpret_cast<const unsigned char *>(signed_.constData()),
                            static_cast<unsigned long long>(signed_.size()),
                            reinterpret_cast<const unsigned char *>(publicKey.constData()))
           == 0;
}

} // namespace Ed25519
