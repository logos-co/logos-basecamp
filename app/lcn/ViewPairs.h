#pragma once

// The facts the shell reads about per-app views ([G967 on], G980; tier5-plans/basecamp-per-app-plan.md
// §2.2, §2.5): which view instance belongs to which app, and which apps the operator lets open
// inside the shell's own process. logosd answers both on its control socket (`logosctl view-pairs`,
// ctl op `view-pairs`); the shell never reads logosd's state files, and never builds or parses a
// view instance's id, which is the Runtime's (G975).

#include "DaemonCtlClient.h"
#include "views/ViewHostConfinement.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace logos::lcn {

inline constexpr const char* kViewPairsOp = "view-pairs";
inline constexpr const char* kDaemonConfigFile = "daemon-config.cbor";
inline constexpr const char* kViewModule = "basecamp_view";
inline constexpr const char* kShellInstance = "basecamp_shell";
inline constexpr const char* kShellSocketName = "basecamp-shell.sock";

// One pair: an app's backend instance and its view instance, created together by
// `logosctl module create --package` (S2-4). `app` is the package name.
struct ViewPair {
    QString pair;     // 8 lower-case hex
    QString app;
    QString backend;  // the backend's instance id; empty until created
    QString view;     // the view instance's id (the Runtime's); empty until created
    QString socket;   // the view instance's socket: an absolute path whose name is v<pair>.sock
    QString state;    // "creating" | "ready" | "removing"
    bool usable = false;  // false when logosd could not provision the view at its start
    QString reason;       // why it is not usable, as logosd says it
    // A built-in app's pair, stated by protected input (`ui_views.builtin_apps`), not made by
    // `module create --package` (G984): logosd reports it `ready`, with both instances, at every
    // start, and nothing uninstalls it.
    bool configured = false;

    bool ready() const { return state == QLatin1String("ready"); }
    bool available() const { return ready() && usable; }
};

// logosd's answer to `view-pairs`.
struct ViewPairsSnapshot {
    std::uint64_t revision = 0;
    QStringList inProcess;  // apps whose view may run inside the shell's process (Q-C (a), G972)
    std::vector<ViewPair> pairs;
};

bool isValidPairId(const QString& pair);

// Decodes the `view-pairs` result: a map {revision, in_process, pairs}, with the keys
// `logosctl view-pairs --json` prints. An entry that lacks a field, whose socket is not an absolute
// path named v<pair>.sock, that is ready without both instances, whose view is its backend, or
// that shares a pair id or an instance with another entry is dropped and named in `dropped`.
// Nullopt when the result is not that map.
std::optional<ViewPairsSnapshot> parseViewPairsResult(std::span<const std::uint8_t> cbor,
                                                      QString* errorOut = nullptr,
                                                      QStringList* dropped = nullptr);
// The snapshot from logosd's reply to `{op: "view-pairs"}`; a refusal or an error is nullopt.
std::optional<ViewPairsSnapshot> viewPairsFromCtlReply(const CtlReply& reply, QString* errorOut = nullptr);

// Where the shell gets the snapshot: logosd's control socket, or a test's fake.
class IViewPairSource {
public:
    virtual ~IViewPairSource() = default;
    virtual std::optional<ViewPairsSnapshot> snapshot(QString* errorOut = nullptr) const = 0;
};

// Asks logosd on logosctl.sock, each time, within `readMs`. N2 (Fable's Q3/Q9 addendum): logosd
// answers `busy` at once while all its ctl workers are taken (the shell's own start_module and
// stop_module hold one for up to 30 s each). That is a live node whose command did not run, so the read
// asks again, pausing 100 ms and doubling to 1 s, until it gets another answer or `readMs` is spent;
// still busy then, the read has failed. An opening and the re-check are then not failed by a node
// that is only busy.
class CtlViewPairSource final : public IViewPairSource {
public:
    static constexpr int kReadMs = 10000;  // [IMPL] one read, retries included
    explicit CtlViewPairSource(const DaemonCtlClient& ctl, int readMs = kReadMs) : m_ctl(ctl), m_readMs(readMs) {}
    std::optional<ViewPairsSnapshot> snapshot(QString* errorOut = nullptr) const override;

private:
    const DaemonCtlClient& m_ctl;
    int m_readMs;
};

// The one pair of `app` that is ready and usable. One package, one app, one pair: two such
// pairs for one app is refused (nullopt, with `errorOut` saying so), as is none; a pair that is
// not usable is refused with logosd's reason, and one being created or removed says so.
std::optional<ViewPair> readyPairFor(const std::vector<ViewPair>& pairs, const QString& app,
                                     QString* errorOut = nullptr);

// What the shell knows about a view host here (view-host confinement plan §2.6, G1064).
struct ViewHostFacts {
    bool built = false;       // the compositor and the host binary are there, and no hot reload
    int probeAbi = 0;         // core's lcn_view_host_probe(): the Landlock ABI, or 0
    bool gatePassed = false;  // confinementAvailable(): the probe inside the confined host passed (§5.2)
    // A host that cannot confine counts as no host: it confines itself always, and exits when it cannot.
    bool canRun() const { return built && probeAbi >= logos::views::kViewHostAbiFloor; }
};

// Where an app's view may run (Q-C (a), G982; the built-in apps' ruling, G984; G1064). A view host
// whose confinement passed the gate takes any app. Before that, a view host is trusted only as far
// as the operator: the app must be one stated in protected input, listed in `ui_views.in_process`,
// or a built-in app's configured pair. Where no host can run, a listed app opens in the shell's
// process. Nothing else opens, and there is no fallback.
struct ViewOpening {
    bool allowed = false;
    bool processHost = false;  // in a view host of its own; otherwise in the shell's process
};
ViewOpening decideViewOpening(const ViewHostFacts& host, bool listedInProcess, bool configuredPair);

// What the person is told when an app's view is refused by that rule. It names the mark and what it
// gives (Fable's ruling on A3, 2026-12-10), in the words the owner approved for the mark (logosd's
// DEPLOYMENT.md has the same): "its screens are not confined: they can do what you can, such as read
// and write your files, start programs and reach the network". Qt has file writes the QML sandbox
// cannot see (TextEdit's textDocument, Canvas.save, grabToImage's saveToFile), and a worker reads what
// a file gives a JavaScript parser. The sandbox is a second line; the boundary is a confined view host.
QString viewNotOpenedMessage(const QString& app);

// Whether the facts an app's view was opened on still hold once its files have loaded. The shell
// reads view-pairs, then loads the app's files; a removal of the app and an install of another
// package of the same name between the two (basecamp-fixes, with G1050's signer-bound mark) show
// here as another pair for the app, a pair appearing or going, or the operator's mark gone. Empty
// when they hold; otherwise why not, for the person. `open`: the view had loaded (an open view
// checked again), and the words say "while it was open".
QString openingStillHolds(const ViewPairsSnapshot& before, const ViewPairsSnapshot& after, const QString& app,
                          bool open = false);

// What each open view was opened on (Fable, 2026-12-10: "re-check open views"). When the installed set
// may have changed, the shell reads view-pairs and closes each open view whose opening no longer holds.
class OpenViewDecisions {
public:
    void opened(const QString& app, const ViewPairsSnapshot& on);
    void closed(const QString& app);
    bool isOpen(const QString& app) const;
    bool empty() const { return m_open.empty(); }
    // The open views whose opening no longer holds against `now`, with why, for the person. None when
    // view-pairs' revision is the one a view was opened on.
    std::vector<std::pair<QString, QString>> noLongerHolding(const ViewPairsSnapshot& now) const;

    // Q9 (Fable's step-1 review): a re-check that cannot read view-pairs. An opening needs a read, so
    // a view is not kept open on no check either: once kFailedReadsToClose reads in a row have failed
    // and the first of them is kFailingToCloseMs old, every open view is to close, with why. A good
    // read starts it again. Counted from the run's first failure, not from the last good read (N1 of
    // Fable's Q3/Q9 addendum): a machine that slept made no read, and three failures a few seconds
    // after it wakes are not 30 s of failing. And across a sleep (Fable's note on the rest of the work):
    // on a clock that counts sleep, one failure before it and two after would be three over the sleep,
    // so a failed read more than kFailingToCloseMs after the one before it starts the run again; the
    // reads come every 3 s, or every 10 s on a node that does not answer, while a view is open.
    // `atMs` is a monotonic clock in milliseconds.
    static constexpr int kFailedReadsToClose = 3;        // [IMPL]
    static constexpr qint64 kFailingToCloseMs = 30000;   // [IMPL] past a slow logosd's 10 s answers
    void readSucceeded();
    // The open views to close, with why, once both thresholds are passed; none before, and none when
    // no view is open.
    std::vector<std::pair<QString, QString>> readFailed(qint64 atMs, const QString& error);

private:
    std::vector<std::pair<QString, ViewPairsSnapshot>> m_open;
    int m_failedReads = 0;
    qint64 m_firstFailedReadMs = 0;  // when the run's first failure was; meaningful once m_failedReads > 0
    qint64 m_lastFailedReadMs = 0;   // when the run's latest failure was; the same
};

// daemon-config `ui_views`, as far as the shell needs it.
struct UiViewsSettings {
    bool present = false;
    QStringList systemPackages;
    QString socketDir;           // where basecamp-shell.sock is; empty: run/
    bool packageManager = false; // beside `ui_views`: whether this node has a Package Manager
};

std::optional<UiViewsSettings> parseUiViews(std::span<const std::uint8_t> daemonConfigCbor,
                                            QString* errorOut = nullptr);
std::optional<UiViewsSettings> readUiViews(const QString& sessionDir, QString* errorOut = nullptr);

}  // namespace logos::lcn
