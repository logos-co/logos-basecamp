#include "ConsentPromptService.h"

#include "../dialogs/SheetGate.h"
#include "HiddenWindow.h"

#include <logos/sdk/wipe.hpp>

#include <QDebug>

#include <algorithm>
#include <cstdio>

namespace logos::lcn {

namespace {

bool decodeNextUtf8(std::string_view s, std::size_t& pos, char32_t& cp) noexcept {
    if (pos >= s.size()) return false;
    const unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80u) {
        cp = b0;
        pos += 1u;
        return true;
    }
    if ((b0 & 0xE0u) == 0xC0u) {
        if (pos + 1u >= s.size()) return false;
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1u]);
        if ((b1 & 0xC0u) != 0x80u) return false;
        cp = ((char32_t(b0 & 0x1Fu) << 6u) | char32_t(b1 & 0x3Fu));
        if (cp < 0x80u) return false;  // overlong
        pos += 2u;
        return true;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (pos + 2u >= s.size()) return false;
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1u]);
        const unsigned char b2 = static_cast<unsigned char>(s[pos + 2u]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
        cp = (char32_t(b0 & 0x0Fu) << 12u) | (char32_t(b1 & 0x3Fu) << 6u) | char32_t(b2 & 0x3Fu);
        if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
        pos += 3u;
        return true;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (pos + 3u >= s.size()) return false;
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1u]);
        const unsigned char b2 = static_cast<unsigned char>(s[pos + 2u]);
        const unsigned char b3 = static_cast<unsigned char>(s[pos + 3u]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
        cp = (char32_t(b0 & 0x07u) << 18u) | (char32_t(b1 & 0x3Fu) << 12u) |
             (char32_t(b2 & 0x3Fu) << 6u) | char32_t(b3 & 0x3Fu);
        if (cp < 0x10000u || cp > 0x10FFFFu) return false;
        pos += 4u;
        return true;
    }
    return false;
}

ConsentPromptOutcome makeFailureOutcome(std::string code, std::string detail) {
    ConsentPromptOutcome out;
    out.hasSecret = false;
    out.failureCode = std::move(code);
    out.failureDetail = std::move(detail);
    return out;
}

QString formatCallerBadge(const ConsentCallerApp& app, const ConsentCallerIdentity& caller) {
    const QString mod = !app.moduleName.isEmpty() ? app.moduleName
                                                  : QString::fromStdString(caller.moduleName);
    QString badge = mod.isEmpty() ? QString::fromStdString(caller.instanceId) : mod;
    if (!app.packageName.isEmpty()) {
        badge += QStringLiteral(" (package %1").arg(app.packageName);
        if (!app.packageVersion.isEmpty()) {
            badge += QStringLiteral("@%1").arg(app.packageVersion);
        }
        badge += QLatin1Char(')');
    }
    if (!app.signerLabel.isEmpty()) {
        badge += QStringLiteral(" [signer: %1]").arg(app.signerLabel);
    }
    return badge;
}

}  // namespace

void ConsentPromptOutcome::wipe() noexcept {
    if (secret.capacity() > 0u) {
        logos::sdk::secure_zero(secret.data(), secret.capacity());
    }
    secret.clear();
    logos::sdk::wipe(failureCode);
    logos::sdk::wipe(failureDetail);
    hasSecret = false;
}

ConsentPromptOutcome::ConsentPromptOutcome(ConsentPromptOutcome&& o) noexcept
    : hasSecret(o.hasSecret),
      secret(std::move(o.secret)),
      failureCode(std::move(o.failureCode)),
      failureDetail(std::move(o.failureDetail)) {
    o.wipe();
}

ConsentPromptOutcome& ConsentPromptOutcome::operator=(ConsentPromptOutcome&& o) noexcept {
    if (this != &o) {
        wipe();
        hasSecret = o.hasSecret;
        secret = std::move(o.secret);
        failureCode = std::move(o.failureCode);
        failureDetail = std::move(o.failureDetail);
        o.wipe();
    }
    return *this;
}

std::optional<std::string> validateConsentPromptMessage(std::string_view utf8Message) {
    if (utf8Message.empty() || utf8Message.size() > 512u) {
        return "message must be 1 to 512 UTF-8 bytes";
    }
    std::size_t pos = 0u;
    int lineBreaks = 0;
    while (pos < utf8Message.size()) {
        char32_t cp = 0;
        if (!decodeNextUtf8(utf8Message, pos, cp)) {
            return "message is not valid UTF-8";
        }
        if (cp == 0x0Au) {
            ++lineBreaks;
            if (lineBreaks >= 8) {
                return "message exceeds 8 lines";
            }
            continue;
        }
        // C0 controls (except LF) and DEL
        if (cp < 0x20u || cp == 0x7Fu) {
            return "message contains a forbidden control character";
        }
        // C1 controls
        if (cp >= 0x80u && cp <= 0x9Fu) {
            return "message contains a forbidden C1 control character";
        }
        // Line / paragraph separators
        if (cp == 0x2028u || cp == 0x2029u) {
            return "message contains a Unicode line or paragraph separator";
        }
        // Bidirectional embedding/override/isolate controls and direction marks
        if ((cp >= 0x202Au && cp <= 0x202Eu) ||
            (cp >= 0x2066u && cp <= 0x2069u) ||
            cp == 0x200Eu || cp == 0x200Fu || cp == 0x061Cu) {
            return "message contains a forbidden bidirectional control character";
        }
    }
    return std::nullopt;
}

std::optional<std::string> validateConsentPromptRequest(const ConsentPromptRequest& req,
                                                        logos::dialogs::ConsentPurpose* outPurpose,
                                                        std::uint16_t* outMin,
                                                        std::uint16_t* outMax) {
    logos::dialogs::ConsentPurpose p = logos::dialogs::ConsentPurpose::Unlock;
    if (req.purpose == "unlock") {
        p = logos::dialogs::ConsentPurpose::Unlock;
    } else if (req.purpose == "create") {
        p = logos::dialogs::ConsentPurpose::Create;
    } else if (req.purpose == "enter") {
        p = logos::dialogs::ConsentPurpose::Enter;
    } else {
        return "unknown purpose";
    }

    if (auto msgErr = validateConsentPromptMessage(req.message)) {
        return msgErr;
    }

    const std::uint16_t minB = req.minBytes.value_or(1u);
    const std::uint16_t maxB = req.maxBytes.value_or(1024u);
    if (minB < 1u || minB > 1024u || maxB < 1u || maxB > 1024u || minB > maxB) {
        return "min_bytes/max_bytes out of 1..1024 range or min_bytes > max_bytes";
    }

    if (outPurpose) *outPurpose = p;
    if (outMin) *outMin = minB;
    if (outMax) *outMax = maxB;
    return std::nullopt;
}

ConsentPromptService::ConsentPromptService(logos::dialogs::SheetGate& sheets,
                                           QWidget* parentWindow,
                                           const lcn_trusted_qt_host_v1_t* hostTable,
                                           QObject* parent)
    : QObject(parent),
      m_sheets(sheets),
      m_parentWindow(parentWindow),
      m_hostTable(hostTable),
      m_clock([]() -> std::int64_t {
          return std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now().time_since_epoch())
              .count();
      }) {
    m_late.setInterval(30000);
    connect(&m_late, &QTimer::timeout, this, &ConsentPromptService::endLate);
    connect(&m_sheets, &logos::dialogs::SheetGate::changed, this, &ConsentPromptService::tryShowNextForForeground);
    connect(&m_sheets, &logos::dialogs::SheetGate::nobodyToTell, this,
            [this]() { endWaiting([](const PendingEntry&) { return true; }, kOpenTheWindow); });
}

ConsentPromptService::~ConsentPromptService() {
    shutdownDrain();
}

std::int64_t ConsentPromptService::nowMs() const {
    return m_clock ? m_clock() : 0;
}

void ConsentPromptService::emitAudit(const ConsentCallerIdentity& caller,
                                     const std::string& purpose,
                                     bool dialogShown) {
    // [CONSENT-PROMPT.md §2.8, SPEC INTERFACE l.375]
    // Log ONLY caller identity, purpose, timestamp, and dialogShown — NEVER secret,
    // NEVER failure.code, NEVER failure.detail!
    ConsentAuditRecord rec;
    rec.callerRuntimeId = caller.runtimeId;
    rec.callerModule = caller.moduleName;
    rec.callerInstanceId = caller.instanceId;
    rec.purpose = purpose;
    rec.timestampMs = nowMs();
    rec.dialogShown = dialogShown;

    const QString line = QStringLiteral("consent_prompt: runtime=%1 module=%2 instance=%3 purpose=%4 dialog_shown=%5")
                             .arg(QString::fromStdString(rec.callerRuntimeId),
                                  QString::fromStdString(rec.callerModule),
                                  QString::fromStdString(rec.callerInstanceId),
                                  QString::fromStdString(rec.purpose),
                                  rec.dialogShown ? QStringLiteral("true") : QStringLiteral("false"));
    qInfo().noquote() << line;
    std::fprintf(stderr, "%s\n", line.toUtf8().constData());
    std::fflush(stderr);
    if (m_auditSink) {
        m_auditSink(rec);
    }
}

void ConsentPromptService::completeEntry(PendingEntry& entry,
                                         ConsentPromptOutcome&& outcome,
                                         bool dialogShown) {
    if (entry.completed) {
        outcome.wipe();
        return;
    }
    entry.completed = true;
    emitAudit(entry.caller, entry.purposeStr, dialogShown);
    if (entry.reply) {
        auto fn = std::move(entry.reply);
        fn(std::move(outcome));
    } else {
        outcome.wipe();
    }
}

bool ConsentPromptService::isInCooldown(const std::string& instanceId, std::int64_t now) {
    auto it = m_cooldowns.find(instanceId);
    if (it == m_cooldowns.end()) return false;
    return now < it->second.holdUntilMs;
}

void ConsentPromptService::recordDecline(const std::string& instanceId, std::int64_t now) {
    auto& st = m_cooldowns[instanceId];
    while (!st.recentDeclineTimestampsMs.empty() &&
           (now - st.recentDeclineTimestampsMs.front()) > kRefusalWindowMs) {
        st.recentDeclineTimestampsMs.pop_front();
    }
    st.recentDeclineTimestampsMs.push_back(now);
    if (static_cast<int>(st.recentDeclineTimestampsMs.size()) >= kRefusalCooldownThreshold) {
        st.holdUntilMs = now + kRefusalCooldownMs;
        st.recentDeclineTimestampsMs.clear();
    }
}

void ConsentPromptService::resetCooldown(const std::string& instanceId) {
    m_cooldowns.erase(instanceId);
}

void ConsentPromptService::setForegroundState(const QString& activeAppId, bool windowActive) {
    m_activeAppId = activeAppId;
    m_windowActive = windowActive;
    tryShowNextForForeground();
}

std::uint64_t ConsentPromptService::submitPrompt(const ConsentCallerIdentity& caller,
                                                 const ConsentPromptRequest& req,
                                                 ConsentReplyFn reply) {
    auto failImmediate = [&](std::string code, std::string detail) -> std::uint64_t {
        emitAudit(caller, req.purpose, false);
        if (reply) {
            reply(makeFailureOutcome(std::move(code), std::move(detail)));
        }
        return 0u;
    };

    if (m_stopping) {
        return failImmediate("unavailable", "shell stopping");
    }

    // 1. Locality & authentication gate (§2.1, §2.6, B1A-R4 fail-closed).
    if (m_remoteMode) {
        return failImmediate("not-local", "consent prompts are refused in remote mode");
    }
    if (m_localRuntimeId.empty()) {
        return failImmediate("unavailable", "local Runtime identity not yet resolved");
    }
    if (caller.isSystemService || caller.isAdmission || caller.instanceId.empty() ||
        caller.runtimeId.empty() || caller.runtimeId != m_localRuntimeId) {
        return failImmediate("not-local", "caller is not local to this Runtime");
    }

    // 2. Request & message validation (§1.1, §2.2).
    logos::dialogs::ConsentPurpose purpose = logos::dialogs::ConsentPurpose::Unlock;
    std::uint16_t minB = 1u;
    std::uint16_t maxB = 1024u;
    if (auto err = validateConsentPromptRequest(req, &purpose, &minB, &maxB)) {
        return failImmediate("invalid-request", *err);
    }

    // 3. Map caller instance to an app the user can open in Basecamp (§2.1, §2.4).
    std::optional<ConsentCallerApp> app;
    if (m_resolver) {
        app = m_resolver(caller);
    }
    if (!app || app->appId.isEmpty()) {
        return failImmediate("unavailable", "caller has no app in Basecamp");
    }

    // 4. Refusal cooldown (§2.5).
    const std::int64_t now = nowMs();
    if (isInCooldown(caller.instanceId, now)) {
        return failImmediate("declined", "prompt rate-limited after repeated refusals");
    }

    // 5. Per-caller (1) and global (16) queue bounds (§2.5, BCP l.383).
    std::size_t callerPending = 0u;
    if (m_activeEntry && !m_activeEntry->completed &&
        m_activeEntry->caller.instanceId == caller.instanceId) {
        ++callerPending;
    }
    for (const auto& q : m_queue) {
        if (q && !q->completed && q->caller.instanceId == caller.instanceId) {
            ++callerPending;
        }
    }
    if (callerPending >= kMaxPendingPerCaller) {
        return failImmediate("busy", "caller already has a prompt pending");
    }
    if (pendingCount() >= kMaxPendingGlobal) {
        return failImmediate("busy", "prompt queue is full");
    }

    if (!m_sheets.canTell()) {
        return failImmediate("unavailable", kOpenTheWindow);
    }

    auto entry = std::make_shared<PendingEntry>();
    entry->id = m_nextId++;
    entry->askedMs = now;
    entry->caller = caller;
    entry->app = *app;
    entry->purpose = purpose;
    entry->purposeStr = req.purpose;
    entry->message = req.message;
    entry->minBytes = minB;
    entry->maxBytes = maxB;
    entry->reply = std::move(reply);

    const std::uint64_t id = entry->id;
    m_queue.push_back(std::move(entry));
    emitWaitingAppsChanged();
    tryShowNextForForeground();
    return id;
}

void ConsentPromptService::cancelPrompt(std::uint64_t promptId) {
    if (promptId == 0u) return;

    if (m_activeEntry && m_activeEntry->id == promptId) {
        auto entry = std::move(m_activeEntry);
        if (m_activeDialog) {
            auto* dlg = m_activeDialog;
            m_activeDialog = nullptr;
            dlg->disconnect(this);
            dlg->wipeInputs();
            dlg->reject();
            dlg->deleteLater();
        }
        completeEntry(*entry, makeFailureOutcome("unavailable", "prompt cancelled"), true);
        emitWaitingAppsChanged();
        tryShowNextForForeground();
        return;
    }

    for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
        if (*it && (*it)->id == promptId) {
            auto entry = std::move(*it);
            m_queue.erase(it);
            completeEntry(*entry, makeFailureOutcome("unavailable", "prompt cancelled"), false);
            emitWaitingAppsChanged();
            return;
        }
    }
}

void ConsentPromptService::shutdownDrain() {
    m_stopping = true;

    if (m_activeEntry) {
        auto entry = std::move(m_activeEntry);
        if (m_activeDialog) {
            auto* dlg = m_activeDialog;
            m_activeDialog = nullptr;
            dlg->disconnect(this);
            dlg->wipeInputs();
            dlg->reject();
            delete dlg;
        }
        completeEntry(*entry, makeFailureOutcome("unavailable", "shell stopping"), true);
    }

    auto remaining = std::move(m_queue);
    m_queue.clear();
    for (auto& entry : remaining) {
        if (entry) {
            completeEntry(*entry, makeFailureOutcome("unavailable", "shell stopping"), false);
        }
    }
    emitWaitingAppsChanged();
}

QSet<QString> ConsentPromptService::waitingAppIds() const {
    QSet<QString> out;
    for (const auto& entry : m_queue) {
        if (entry && !entry->completed && !entry->app.appId.isEmpty()) {
            out.insert(entry->app.appId);
        }
    }
    return out;
}

std::size_t ConsentPromptService::pendingCount() const noexcept {
    return m_queue.size() + (m_activeEntry ? 1u : 0u);
}

void ConsentPromptService::tryShowNextForForeground() {
    if (m_stopping || m_activeEntry != nullptr || !m_windowActive || m_activeAppId.isEmpty() ||
        !m_sheets.isFree() || m_sheets.isBusy()) {
        return;
    }
    for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
        if (*it && !(*it)->completed && (*it)->app.appId == m_activeAppId) {
            auto entry = std::move(*it);
            m_queue.erase(it);
            emitWaitingAppsChanged();
            showEntry(std::move(entry));
            return;
        }
    }
}

void ConsentPromptService::showEntry(std::shared_ptr<PendingEntry> entry) {
    if (!entry || entry->completed) return;

    logos::dialogs::ConsentPromptViewModel vm;
    vm.purpose = entry->purpose;
    vm.authenticatedCallerBadge = formatCallerBadge(entry->app, entry->caller);
    vm.untrustedMessage = QString::fromUtf8(entry->message.data(),
                                            static_cast<qsizetype>(entry->message.size()));
    vm.minBytes = entry->minBytes;
    vm.maxBytes = entry->maxBytes;

    auto* dlg = new logos::dialogs::ConsentPromptDialog(vm, m_parentWindow, m_hostTable);
    if (!dlg->isTrusted()) {
        // Fail-closed: NEVER show a secret prompt without trusted-dialog protection!
        delete dlg;
        completeEntry(*entry, makeFailureOutcome("unavailable", "trusted dialog guard unavailable"), false);
        return;
    }

    m_activeEntry = entry;
    m_activeDialog = dlg;

    connect(dlg, &QDialog::finished, this, [this, entry, dlg](int result) {
        if (m_activeDialog == dlg) {
            m_activeDialog = nullptr;
        }
        if (m_activeEntry == entry) {
            m_activeEntry.reset();
        }
        if (!entry->completed) {
            if (result == QDialog::Accepted) {
                ConsentPromptOutcome ok;
                ok.hasSecret = true;
                ok.secret = dlg->takeSecret();
                resetCooldown(entry->caller.instanceId);
                completeEntry(*entry, std::move(ok), true);
            } else {
                dlg->wipeInputs();
                recordDecline(entry->caller.instanceId, nowMs());
                completeEntry(*entry, makeFailureOutcome("declined", "user declined"), true);
            }
        } else {
            dlg->wipeInputs();
        }
        dlg->deleteLater();
        emitWaitingAppsChanged();
        tryShowNextForForeground();
    });

    emit promptShown(entry->id, entry->app.appId);
    m_sheets.open(dlg);  // at once: tryShowNextForForeground has asked
}

void ConsentPromptService::endWaiting(const std::function<bool(const PendingEntry&)>& ends, const std::string& detail) {
    std::vector<std::shared_ptr<PendingEntry>> over;
    for (auto it = m_queue.begin(); it != m_queue.end();) {
        if (*it && ends(**it)) {
            over.push_back(std::move(*it));
            it = m_queue.erase(it);
        } else {
            ++it;
        }
    }
    if (over.empty()) return;
    for (const auto& entry : over) completeEntry(*entry, makeFailureOutcome("unavailable", detail), false);
    emitWaitingAppsChanged();
}

void ConsentPromptService::endLate() {
    endWaiting([now = nowMs()](const PendingEntry& e) { return now - e.askedMs >= kMaxWaitMs; }, "nobody answered in 30 minutes");
}

void ConsentPromptService::emitWaitingAppsChanged() {
    if (m_queue.empty()) m_late.stop();
    else if (!m_late.isActive()) m_late.start();
    m_sheets.setSecretsWaiting(static_cast<int>(m_queue.size()));
    emit waitingAppsChanged(waitingAppIds());
}

}  // namespace logos::lcn
