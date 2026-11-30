#pragma once

#include "common/ModuleExport.hpp"
#include "core/Error.hpp"

#include <QByteArray>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>

namespace lumora::collab {

/// What a session host proves itself with: a self-signed X.509 certificate and its private key
/// (ECDSA P-256, or RSA-2048 where the TLS backend can only serve RSA: Windows' Schannel). There
/// is no certificate authority: guests pin the certificate's SHA-256 fingerprint, which travels
/// inside the address the host shares (lumora://host:port#<sha256>) or is confirmed once and
/// remembered (trust on first use).
struct HostIdentity {
    QSslCertificate certificate{};  // {}: its default constructor is explicit (MSVC rejects aggregate {} otherwise)
    QSslKey key{};
    QByteArray fingerprint;  // SHA-256 of the DER certificate, lower-case hex

    [[nodiscard]] bool isValid() const { return !certificate.isNull() && !key.isNull(); }
};

/// Selects the TLS backend before any TLS object exists: on Windows the system's Schannel, the only
/// one packaged editors ship (so tests on machines that also have OpenSSL check the same path);
/// elsewhere Qt's default. Called by everything in collab that touches TLS; cheap to repeat.
void useSystemTlsBackend();

enum class HostKeyType { Ec, Rsa };
/// RSA when the active TLS backend is Schannel: Qt hands Schannel the certificate and key as a
/// PKCS#12 bundle, which Qt writes for RSA and DSA keys only. EC everywhere else.
[[nodiscard]] HostKeyType preferredHostKeyType();
/// Whether the active TLS backend can serve a session with this key.
[[nodiscard]] bool backendCanHost(const QSslKey& key);

/// Creates a new identity (certificate valid for ten years). RSA keys are made by the system's
/// cryptography (Windows CNG), so on other systems only EC is available.
[[nodiscard]] Result<HostIdentity> createHostIdentity(const QString& commonName = QStringLiteral("Lumora session host"),
                                                      HostKeyType type = preferredHostKeyType());
/// The identity stored in `directory` (host.crt, host.key - owner-only), created on first use so
/// guests that pinned or remembered it keep trusting the host across sessions. A stored key the
/// TLS backend cannot serve (an EC key from an earlier version, on Windows) is replaced.
[[nodiscard]] Result<HostIdentity> loadOrCreateHostIdentity(const QString& directory);
/// Default storage folder: <AppData>/collab.
[[nodiscard]] QString defaultIdentityFolder();

[[nodiscard]] QByteArray certificateFingerprint(const QSslCertificate& certificate);
/// "ab12 cd34 ..." - groups of four for reading out loud; `groups` limits the length (0 = all).
[[nodiscard]] QString formatFingerprint(const QByteArray& hex, int groups = 0);

/// Fingerprints of hosts the user chose to trust, by "host:port" (QSettings).
class KnownHosts {
public:
    [[nodiscard]] static QByteArray fingerprintFor(const QString& host, quint16 port);
    static void remember(const QString& host, quint16 port, const QByteArray& fingerprint);
    static void forget(const QString& host, quint16 port);
};

} // namespace lumora::collab
