// releasekey.h — the public half of the key that signs each release's digest file.
//
// Empty until a key exists, and while it is empty the updater checks the digest only and
// says so in its offer (the way it has since 0.9.x). Once a key is pasted in, every
// release from then on MUST carry a matching Arbitrium-v<version>-win64.sha256.sig, or
// the updater built from this source refuses it — which is the point, and also why the
// release workflow refuses to publish an unsigned release when this is non-empty.
//
// Making the key, once, on a machine that is not a CI runner:
//
//     openssl genpkey -algorithm ed25519 -out arbitrium-release.pem
//     openssl pkey -in arbitrium-release.pem -pubout -outform DER | tail -c 32 | base64 -w0
//
// The second line prints the 44-character value that goes between the quotes below (the
// DER SubjectPublicKeyInfo of an Ed25519 key is a fixed 12-byte prefix and the 32 raw
// bytes; the prefix carries nothing). The .pem file becomes the repository secret
// ARBITRIUM_SIGNING_KEY, verbatim, and is otherwise kept offline: it is the one thing that
// turns a GitHub account compromise into a signed update. Losing it means a new key and a
// release users have to fetch by hand once, since their updater trusts the old one.
//
// The workflow prints the public key it derives from the secret on every release, so a
// mismatch between the two shows up in the log before anything is uploaded.

#pragma once

#include <QByteArray>

namespace ReleaseKey {

/// Base64 of the 32 raw public-key bytes, or empty for "no key yet".
constexpr const char *PublicKeyBase64 = "";

inline bool present()
{
    return PublicKeyBase64[0] != '\0';
}

/// The raw 32 bytes, or empty.
inline QByteArray publicKey()
{
    return QByteArray::fromBase64(QByteArray(PublicKeyBase64));
}

} // namespace ReleaseKey
