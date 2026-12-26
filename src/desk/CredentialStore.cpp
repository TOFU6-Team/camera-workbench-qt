#include "simulation/Isolation.h"
#include "CredentialStore.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QByteArray>
#ifdef Q_OS_MACOS
#include <Security/Security.h>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#elif defined(CAMERA_LIBSECRET)
#undef signals
#include <libsecret/secret.h>
#endif

namespace vault {
bool supported() {
    if (isolation::simulated())
        return false;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN) || defined(CAMERA_LIBSECRET)
    return true;
#else
    return false;
#endif
}

bool access(Action mode, const QString &identity, QString &account, QString &secret) {
    if (isolation::simulated())
        return false;
#ifdef Q_OS_MACOS
    auto item = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                          &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(item, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(item, kSecAttrService, CFSTR("TOFU6 Startup"));
    auto name = identity.toCFString();
    CFDictionarySetValue(item, kSecAttrAccount, name);
    CFRelease(name);
    bool ok = false;
    if (mode == Action::Remove) {
        auto status = SecItemDelete(item);
        ok = status == errSecSuccess || status == errSecItemNotFound;
    } else if (mode == Action::Store) {
        auto values = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                                &kCFTypeDictionaryValueCallBacks);
        auto payload = QJsonDocument(QJsonArray{account, secret}).toJson(QJsonDocument::Compact);
        auto data =
            CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(payload.constData()), payload.size());
        CFDictionarySetValue(values, kSecValueData, data);
        const auto status = SecItemUpdate(item, values);
        if (status == errSecItemNotFound) {
            CFDictionarySetValue(item, kSecValueData, data);
            ok = SecItemAdd(item, nullptr) == errSecSuccess;
        } else
            ok = status == errSecSuccess;
        CFRelease(values);
        CFRelease(data);
    } else {
        CFDictionarySetValue(item, kSecReturnData, kCFBooleanTrue);
        CFTypeRef data = nullptr;
        if (SecItemCopyMatching(item, &data) == errSecSuccess && data) {
            auto fields =
                QJsonDocument::fromJson(QByteArray::fromCFData(static_cast<CFDataRef>(data))).array();
            if (fields.size() == 2) {
                account = fields.at(0).toString();
                secret = fields.at(1).toString();
                ok = !account.isEmpty() && !secret.isEmpty();
            }
            CFRelease(data);
        }
    }
    CFRelease(item);
    return ok;
#elif defined(Q_OS_WIN)
    const auto id = (QStringLiteral("TOFU6/") + identity).toStdWString();
    if (mode == Action::Remove)
        return CredDeleteW(id.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    if (mode == Action::Store) {
        auto bytes = QJsonDocument(QJsonArray{account, secret}).toJson(QJsonDocument::Compact);
        if (bytes.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE)
            return false;
        CREDENTIALW cred{};
        cred.Type = CRED_TYPE_GENERIC;
        cred.TargetName = const_cast<wchar_t *>(id.c_str());
        cred.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
        cred.CredentialBlobSize = DWORD(bytes.size());
        cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
        const bool ok = CredWriteW(&cred, 0);
        bytes.fill(0);
        return ok;
    }
    PCREDENTIALW entry = nullptr;
    if (!CredReadW(id.c_str(), CRED_TYPE_GENERIC, 0, &entry))
        return false;
    const auto fields =
        QJsonDocument::fromJson(
            QByteArray(reinterpret_cast<const char *>(entry->CredentialBlob), int(entry->CredentialBlobSize)))
            .array();
    CredFree(entry);
    if (fields.size() != 2)
        return false;
    account = fields.at(0).toString();
    secret = fields.at(1).toString();
    return !account.isEmpty() && !secret.isEmpty();
#elif defined(CAMERA_LIBSECRET)
    static const SecretSchema schema = {
        "org.cameraworkbench.Login",
        SECRET_SCHEMA_NONE,
        {{"profile", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}}};
    const auto key = identity.toUtf8();
    GError *issue = nullptr;
    bool ok = false;
    if (mode == Action::Store) {
        auto bytes = QJsonDocument(QJsonArray{account, secret}).toJson(QJsonDocument::Compact);
        ok = secret_password_store_sync(&schema, SECRET_COLLECTION_DEFAULT, "TOFU6", bytes.constData(),
                                        nullptr, &issue, "profile", key.constData(), nullptr);
        bytes.fill(0);
    } else if (mode == Action::Remove) {
        secret_password_clear_sync(&schema, nullptr, &issue, "profile", key.constData(), nullptr);
        ok = !issue;
    } else if (auto *text = secret_password_lookup_sync(&schema, nullptr, &issue, "profile", key.constData(),
                                                        nullptr)) {
        const auto fields = QJsonDocument::fromJson(QByteArray(text)).array();
        secret_password_free(text);
        if (fields.size() == 2) {
            account = fields.at(0).toString();
            secret = fields.at(1).toString();
            ok = !account.isEmpty() && !secret.isEmpty();
        }
    }
    if (issue)
        g_error_free(issue);
    return ok;
#else
    Q_UNUSED(mode)
    Q_UNUSED(identity)
    Q_UNUSED(account)
    Q_UNUSED(secret)
    return false;
#endif
}

} // namespace vault
