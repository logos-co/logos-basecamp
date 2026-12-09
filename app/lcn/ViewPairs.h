#pragma once

// The facts the shell reads about per-app views ([G967 on]; tier5-plans/basecamp-per-app-plan.md
// §2.2, §2.5): which view instance belongs to which app (the pair record logosd keeps), and which
// apps the operator lets open inside the shell's own process (daemon-config `ui_views.in_process`).
// Both are owner-only files of the node's session, read here and never written.

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace logos::lcn {

inline constexpr const char* kViewPairsFile = "state/view-pairs.cbor";
inline constexpr const char* kViewPairsFormat = "logos-core-nim.view-pairs.v1";
inline constexpr const char* kDaemonConfigFile = "daemon-config.cbor";
inline constexpr const char* kViewInstancePrefix = "logos_view_";
inline constexpr const char* kViewModule = "basecamp_view";
inline constexpr const char* kShellInstance = "basecamp_shell";
inline constexpr const char* kShellSocketName = "basecamp-shell.sock";
inline constexpr const char* kViewsDirName = "views";

// One pair: an app's backend instance and its view instance, created together by
// `logosctl module create --package` (S2-4). `app` is the package name.
struct ViewPair {
    QString pair;     // 8 lower-case hex
    QString app;
    QString backend;  // the backend's instance id; empty until created
    QString view;     // logos_view_<pair>; empty until created
    QString socket;   // v<pair>
    QByteArray commitment;
    QString state;    // "creating" | "ready" | "removing"

    bool ready() const { return state == QLatin1String("ready"); }
};

bool isValidPairId(const QString& pair);

// Parses the pair record (`lcn.view_pairs`, logosd's ui_views/view_pairs.cddl). An entry whose
// names disagree with its pair id (view not `logos_view_<pair>`, socket not `v<pair>`), that lacks
// a field, or that is ready without both instances is dropped and named in `dropped`. Nullopt when
// the document is not a `logos-core-nim.view-pairs.v1` record.
std::optional<std::vector<ViewPair>> parseViewPairs(std::span<const std::uint8_t> cbor,
                                                    QString* errorOut = nullptr,
                                                    QStringList* dropped = nullptr);
// Reads `<sessionDir>/state/view-pairs.cbor`; an absent file is an empty list.
std::optional<std::vector<ViewPair>> readViewPairs(const QString& sessionDir, QString* errorOut = nullptr);

// The one ready pair of `app`. One package, one app, one pair: two ready pairs for one app is
// refused (nullopt, with `errorOut` saying so), as is none.
std::optional<ViewPair> readyPairFor(const std::vector<ViewPair>& pairs, const QString& app,
                                     QString* errorOut = nullptr);

// `<runDir>/views/v<pair>.sock`.
QString viewSocketPath(const QString& runDir, const ViewPair& pair);

// daemon-config `ui_views`, as far as the shell needs it.
struct UiViewsSettings {
    bool present = false;
    QStringList inProcess;       // apps whose view may run inside the shell's process
    QStringList systemPackages;
    QString socketDir;           // where basecamp-shell.sock is; empty: run/
};

std::optional<UiViewsSettings> parseUiViews(std::span<const std::uint8_t> daemonConfigCbor,
                                            QString* errorOut = nullptr);
std::optional<UiViewsSettings> readUiViews(const QString& sessionDir, QString* errorOut = nullptr);

}  // namespace logos::lcn
