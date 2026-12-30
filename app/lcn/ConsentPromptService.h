#pragma once
// ConsentPromptService.h: `consent_prompt` provider state machine (`G1264`, `CONSENT-PROMPT.md` §2).
//
// Enforces every normative provider rule:
//   - §2.1 / §2.6: locality check (`!isRemoteMode`, `caller_runtime_id == local_runtime_id`,
//     non-empty `caller_instance_id` -> not a system service); maps `caller_instance_id` to app
//     identity strictly via Runtime Control / Package Manager records (never from the request).
//   - §1.1 / §2.2: validates `purpose`, `min_bytes`/`max_bytes` (1..1024, min <= max), and
//     `message` (UTF-8 1..512 bytes, no C0/C1 control except LF, no DEL, no U+2028/U+2029, no
//     bidi/direction marks, <= 8 lines).
//   - §2.4 (rule S2): shows dialog immediately ONLY when caller's app is the active visible app
//     AND the shell window is active; otherwise queues the prompt and signals `waitingAppsChanged`
//     so the sidebar shows a waiting-prompt badge until the user switches to that app.
//     While the window is hidden, Basecamp's icon says it (`SheetGate`); with no icon the answer is
//     `unavailable` at once. What nobody has looked at for 30 minutes ends as `unavailable` too.
//   - §2.5: max 1 pending prompt per caller instance, max 16 global pending prompts (`busy` beyond);
//     after 3 consecutive `declined` answers within 60 s, holds back prompts from that caller for
//     30 s (answering `declined` without showing UI).
//   - §2.7: handles caller cancellation (`cancelPrompt`) and shell shutdown (`shutdownDrain`),
//     always completing every pending prompt exactly once with `unavailable` and wiping buffers.
//   - §2.8 (`SPEC INTERFACE l.375`): audit/log records ONLY `(caller_runtime_id, caller_module,
//     caller_instance_id, purpose, timestamp_ms, dialog_shown)` — NEVER secret, NEVER `failure.code`,
//     NEVER `failure.detail`!

#include "../dialogs/ConsentPromptDialog.h"

#include <lcn/trusted_qt_host.h>

#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace logos::dialogs {
class SheetGate;
}

namespace logos::lcn {

struct ConsentCallerIdentity {
    std::string runtimeId;
    std::string instanceId;  // empty -> system service or admission caller (refused with not-local)
    std::string moduleName;
    bool isSystemService = false;
    bool isAdmission = false;
};

struct ConsentCallerApp {
    QString appId;           // Basecamp app id (matches WorkspaceArea active app)
    QString moduleName;      // Authenticated module name
    QString packageName;     // Authenticated package name (optional for built-in)
    QString packageVersion;  // Authenticated package version
    QString signerLabel;     // Optional authenticated signer fingerprint/name
};

struct ConsentPromptRequest {
    std::string purpose;  // "unlock" | "create" | "enter"
    std::string message;
    std::optional<std::uint16_t> minBytes;
    std::optional<std::uint16_t> maxBytes;
};

struct ConsentPromptOutcome {
    bool hasSecret = false;
    std::vector<std::uint8_t> secret;  // Wiped by caller after CBOR encoding
    std::string failureCode;           // "declined" | "busy" | "invalid-request" | "not-local" | "unavailable"
    std::string failureDetail;         // Provider diagnostic (never typed text, never logged)

    void wipe() noexcept;
    ~ConsentPromptOutcome() { wipe(); }
    ConsentPromptOutcome() = default;
    ConsentPromptOutcome(ConsentPromptOutcome&& o) noexcept;
    ConsentPromptOutcome& operator=(ConsentPromptOutcome&& o) noexcept;
    ConsentPromptOutcome(const ConsentPromptOutcome&) = delete;
    ConsentPromptOutcome& operator=(const ConsentPromptOutcome&) = delete;
};

// Non-sensitive audit record (`CONSENT-PROMPT.md` §2.8): contains ZERO response fields!
struct ConsentAuditRecord {
    std::string callerRuntimeId;
    std::string callerModule;
    std::string callerInstanceId;
    std::string purpose;
    std::int64_t timestampMs = 0;
    bool dialogShown = false;
};

using ConsentReplyFn = std::function<void(ConsentPromptOutcome&&)>;
using CallerAppResolverFn = std::function<std::optional<ConsentCallerApp>(const ConsentCallerIdentity&)>;
using ConsentAuditSinkFn = std::function<void(const ConsentAuditRecord&)>;

// Pure normative §2.2 validator (unit-tested directly).
// Returns std::nullopt if valid, or a non-sensitive diagnostic detail string if invalid.
std::optional<std::string> validateConsentPromptMessage(std::string_view utf8Message);

// Pure request validator (§1.1, §2.2).
std::optional<std::string> validateConsentPromptRequest(const ConsentPromptRequest& req,
                                                        logos::dialogs::ConsentPurpose* outPurpose = nullptr,
                                                        std::uint16_t* outMin = nullptr,
                                                        std::uint16_t* outMax = nullptr);

class ConsentPromptService final : public QObject {
    Q_OBJECT

public:
    static constexpr std::size_t kMaxPendingPerCaller = 1u;
    static constexpr std::size_t kMaxPendingGlobal = 16u;
    static constexpr int kRefusalCooldownThreshold = 3;
    static constexpr std::int64_t kRefusalWindowMs = 60000;
    static constexpr std::int64_t kRefusalCooldownMs = 30000;
    static constexpr std::int64_t kMaxWaitMs = 30 * 60 * 1000;  // as long as intents_module keeps a request

    using ClockFn = std::function<std::int64_t()>;

    explicit ConsentPromptService(logos::dialogs::SheetGate& sheets,
                                  QWidget* parentWindow = nullptr,
                                  const lcn_trusted_qt_host_v1_t* hostTable = nullptr,
                                  QObject* parent = nullptr);
    ~ConsentPromptService() override;

    void setParentWindow(QWidget* parentWindow) { m_parentWindow = parentWindow; }
    void setHostTable(const lcn_trusted_qt_host_v1_t* hostTable) { m_hostTable = hostTable; }
    void setLocalRuntimeId(std::string runtimeId) { m_localRuntimeId = std::move(runtimeId); }
    void setRemoteMode(bool remote) { m_remoteMode = remote; }
    void setCallerAppResolver(CallerAppResolverFn resolver) { m_resolver = std::move(resolver); }
    void setAuditSink(ConsentAuditSinkFn sink) { m_auditSink = std::move(sink); }
    void setClock(ClockFn clock) { m_clock = std::move(clock); }

    // Foreground state (`CONSENT-PROMPT.md` §2.4 rule S2).
    void setForegroundState(const QString& activeAppId, bool windowActive);
    QString activeAppId() const { return m_activeAppId; }
    bool isWindowActive() const noexcept { return m_windowActive; }

    // Submits an async `prompt_secret` call. Returns a non-zero prompt ID iff queued/shown
    // (0 if completed synchronously with an immediate failure). `reply` is ALWAYS called exactly once.
    std::uint64_t submitPrompt(const ConsentCallerIdentity& caller,
                               const ConsentPromptRequest& req,
                               ConsentReplyFn reply);

    // Caller cancelled (`CONSENT-PROMPT.md` §2.7): closes active dialog or removes queued entry,
    // wipes any partial input, and completes the prompt exactly once with `unavailable`.
    void cancelPrompt(std::uint64_t promptId);

    // Shell stopping (`CONSENT-PROMPT.md` §2.7, `SPEC INTERFACE l.2114-2115`): closes active dialog
    // and completes all pending prompts with `unavailable`. Subsequent submits immediately fail `unavailable`.
    void shutdownDrain();

    // Ends what has waited for kMaxWaitMs. Called by a timer of the service's own.
    void endLate();

    // Inspection helpers.
    QSet<QString> waitingAppIds() const;
    std::size_t pendingCount() const noexcept;
    logos::dialogs::ConsentPromptDialog* activeDialog() const noexcept { return m_activeDialog; }

signals:
    void waitingAppsChanged(const QSet<QString>& appIds);
    void promptShown(std::uint64_t promptId, const QString& appId);

private:
    struct PendingEntry {
        std::uint64_t id = 0;
        ConsentCallerIdentity caller;
        ConsentCallerApp app;
        logos::dialogs::ConsentPurpose purpose = logos::dialogs::ConsentPurpose::Unlock;
        std::string purposeStr;
        std::string message;
        std::uint16_t minBytes = 1u;
        std::uint16_t maxBytes = 1024u;
        ConsentReplyFn reply;
        std::int64_t askedMs = 0;
        bool completed = false;
    };

    struct CooldownState {
        std::deque<std::int64_t> recentDeclineTimestampsMs;
        std::int64_t holdUntilMs = 0;
    };

    std::int64_t nowMs() const;
    void emitAudit(const ConsentCallerIdentity& caller, const std::string& purpose, bool dialogShown);
    void completeEntry(PendingEntry& entry, ConsentPromptOutcome&& outcome, bool dialogShown);
    bool isInCooldown(const std::string& instanceId, std::int64_t now);
    void recordDecline(const std::string& instanceId, std::int64_t now);
    void resetCooldown(const std::string& instanceId);
    void tryShowNextForForeground();
    void showEntry(std::shared_ptr<PendingEntry> entry);
    void emitWaitingAppsChanged();
    // Ends each that waits and that `ends` says yes to, as `unavailable` with `detail`.
    void endWaiting(const std::function<bool(const PendingEntry&)>& ends, const std::string& detail);

    logos::dialogs::SheetGate& m_sheets;
    QTimer m_late;
    QWidget* m_parentWindow = nullptr;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    std::string m_localRuntimeId;
    bool m_remoteMode = false;
    bool m_stopping = false;

    QString m_activeAppId;
    bool m_windowActive = false;

    CallerAppResolverFn m_resolver;
    ConsentAuditSinkFn m_auditSink;
    ClockFn m_clock;

    std::uint64_t m_nextId = 1u;
    std::deque<std::shared_ptr<PendingEntry>> m_queue;
    std::shared_ptr<PendingEntry> m_activeEntry;
    logos::dialogs::ConsentPromptDialog* m_activeDialog = nullptr;
    std::map<std::string, CooldownState> m_cooldowns;
};

}  // namespace logos::lcn
