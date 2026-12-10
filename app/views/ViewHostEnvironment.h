#pragma once
// What a view host is given from the shell's environment (view-host confinement plan, planning
// workspace tier5-plans/view-host-confinement-plan.md §2.4; Fable's code review of core's entry,
// tier5-plans/fable-checks/view-host-confine-code-review.md, "The variables the shell still passes").
//
// The view host confines itself before Qt starts: after that it reads only the Nix store, its own
// directory, Basecamp's own install path (a portable bundle's lib/, G1069), the app root and core's
// system list (fonts and the time zone, G1061). A path the shell passes outside those would fail
// inside the host instead of loading, with nothing in the log to say why. So the shell passes Qt's
// path variables with only the entries the host can read, and says what it left out.

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace logos::views {

// The folders the confined view host reads its own Qt from: the Nix store, the host's directory and
// Basecamp's own install path beside it. Paths given here are canonical.
inline constexpr const char* kViewHostLocaleKeys[] = {
    "LANG", "LANGUAGE", "LC_ALL", "LC_CTYPE", "LC_NUMERIC", "LC_TIME",
    "LC_MONETARY", "LC_MESSAGES", "LC_MEASUREMENT", "LC_COLLATE",
};

struct ViewHostReadable {
    QStringList qtRoots;
    // Where fontconfig's own configuration may be: the store, and the system's font configuration,
    // which core's list grants (G1061).
    QStringList fontConfigRoots;
};

// The roots for a view host at `hostExecutable` (resolved through links).
ViewHostReadable viewHostReadableFor(const QString& hostExecutable);

// [IMPL] The variables the shell passes a view host from `from`:
// - QT_PLUGIN_PATH, QML2_IMPORT_PATH, QML_IMPORT_PATH, LD_LIBRARY_PATH: each entry kept only when it
//   exists and lies within `readable.qtRoots`. Qt's plugins and QML come from Basecamp's own Qt; a
//   development build's own folders, or a system Qt's, do not reach the view host.
// - FONTCONFIG_FILE, FONTCONFIG_PATH: the same, within `readable.fontConfigRoots`.
// - QT_LOGGING_RULES: as it is (no path).
// - The person's locale: LANG, LANGUAGE, LC_ALL and the LC_* categories Qt reads (kViewHostLocaleKeys),
//   as they are unless a value holds a '/' (glibc reads such a name as a path to locale data). Qt's
//   compose table follows LC_ALL, LC_CTYPE, then LANG, and "C" without them, which xkbcommon reads as
//   en_US: without these a view composes by en_US's rules for everyone (pt_BR's dead_acute + c is
//   "ç", en_US's "ć"), and QLocale::system() is "C" in every view.
// A variable left with no entry is not passed. Each entry left out is named in `droppedOut`
// ("KEY: path").
QProcessEnvironment viewHostPassedEnvironment(const QProcessEnvironment& from, const ViewHostReadable& readable,
                                              QStringList* droppedOut = nullptr);

}  // namespace logos::views
