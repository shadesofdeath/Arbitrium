// ed25519.h — checks the signature a release carries on its digest file.
//
// The updater compares a download against the .sha256 published beside it, which proves
// the bytes are whole and are what the release serves — and nothing about who put them
// there. The sums file and the executable are uploaded by the same account through the
// same button, so anyone able to replace one replaces the other in the same motion, and
// a TLS-inspecting proxy with its root on the machine can substitute both.
//
// A signature over the sums file, made with a key that never touches GitHub, is what
// closes that. The private half lives in a repository secret and signs each release's
// .sha256 in the publish job; the public half is compiled into this executable
// (src/releasekey.h), and the updater refuses a release whose signature is missing or
// does not verify. A leaked token, a compromised action, a proxy: none of them holds the
// key, so none of them can produce a sums file this program will believe.
//
// The arithmetic is TweetNaCl's (src/thirdparty), public domain, eight hundred lines that
// have been read by more people than any alternative this size. Windows' own CNG has no
// Ed25519, and the OpenSSL this project does not link would be a strange thing to pull in
// for one verify. Nothing here signs: the private key has no business in this process.

#pragma once

#include <QByteArray>

namespace Ed25519 {

constexpr int PublicKeyBytes = 32;
constexpr int SignatureBytes = 64;

/// True when \a signature (64 raw bytes) is a valid Ed25519 signature over \a message by
/// the holder of \a publicKey (32 raw bytes). False for anything else, including inputs
/// of the wrong size — a malformed asset is not a signature that failed, it is no
/// signature at all, and both are refused the same way.
bool verify(const QByteArray &message, const QByteArray &signature, const QByteArray &publicKey);

} // namespace Ed25519
