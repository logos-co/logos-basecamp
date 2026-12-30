#pragma once

#include <logos/qt/app_route_session.hpp>

#include <QByteArray>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <memory>

class QWidget;

namespace logos::lcn {

// C++-owned sensitive passphrase entry & transmission ([BC-C10], IFC l.380, BCP l.399).
//
// Of the older start only (`app-stage2`) and never in the shell module, whose question for a secret is ConsentPromptDialog
// (shell-single-image-gate, check 6).
//
// Passphrases NEVER pass through QML's V4 JavaScript garbage-collected string heap:
// when a UI app submits a `basecamp.sensitive.prompt` / `promptSensitive` intent,
// Basecamp presents a native C++ password dialog (never QML TextField), encodes the
// `_sensitive` CBOR request in C++, submits it over the app's 1:1 `IAppRouteSession`
// with `sensitive = true`, and immediately zero-wipes the QByteArray & CBOR buffers
// via `logos::sdk::wipe` / `logos::sdk::secure_zero`.
//
// The typed text itself is not erased. The dialog's QLineEdit keeps it in its own string, in
// its undo history (an entry per character, in password mode too) and in buffers it freed
// without zeroing, and Qt offers no way to wipe them; the copy `text()` returns shares the
// line edit's buffer, so zeroing it would detach and zero a fresh copy. See docs/project.md,
// Known Limitations, "A typed secret stays in the shell's memory".
class SensitivePrompt {
public:
    struct Request {
        QString title;
        QString prompt;
        QString fieldName = QStringLiteral("password");
        QString targetMethod;  // e.g. "unlock_keystore"
        QVariantMap extraFields;
    };

    // Zeroes a QByteArray in place with `logos::sdk::secure_zero`, then clears it. A buffer
    // shared with another QByteArray is only released, not zeroed: zeroing through `buf` would
    // detach and zero a fresh copy.
    static void wipeByteArray(QByteArray& buf) noexcept;

    // Encodes `{ fieldName: secretBytes, ...extraFields }` into deterministic CBOR,
    // submits via `session->submitCall(..., sensitive=true)`, and wipes both `secretUtf8`
    // and the encoded CBOR request buffer immediately after submission!
    static bool submitSecretAndWipe(const std::shared_ptr<logos::qt::IAppRouteSession>& session,
                                    const Request& req,
                                    QByteArray& secretUtf8,
                                    std::function<void(bool ok, const QString& error)> done);

    // Interactive C++ QDialog prompt (a QLineEdit in Password mode), keeping its keys from every
    // shortcut, a view's included (lcn/qt/TrustedDialog.h). On accept, the UTF-8
    // copy of the text is wiped by `submitSecretAndWipe`; the line edit's own copies are not
    // erased (see the class comment).
    static void promptAndSubmit(QWidget* parent,
                                const std::shared_ptr<logos::qt::IAppRouteSession>& session,
                                const Request& req,
                                std::function<void(bool ok, const QString& error)> done);
};

}  // namespace logos::lcn
