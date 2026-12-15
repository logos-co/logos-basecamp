#pragma once

#include <logos/qt/view/qml_imports.hpp>

#include <QString>
#include <QStringList>

#include <iterator>
#include <utility>
#include <vector>

// The QML modules a view may load are one list, the view runtime's logos/qt/view/qml_imports.hpp
// (F10; QML surface design §2 item 3), which logos-qml-check (T1) reads too. These adapt it for the
// sandbox. Nothing else in Basecamp lists a Qt module.
//
// An entry is one exact folder under each of Qt's import roots, and nothing under it: QtQml lets
// neither QtQml/XmlListModel nor QtQml/WorkerScript in. Every other Qt module is blocked; QtWebView,
// QtWebEngine and QtRemoteObjects, for example, open connections of their own that the deny-all
// network manager never sees. Of QtQuick.Controls' styles only Basic's folders are on it: the shell and the
// view host set that style (QQuickStyle::setStyle), so a platform style (macOS, Fusion) never loads.
//
// This holds only while Basecamp's own process loads none of the other Qt QML modules (linked, or
// imported by the shell's QML): Qt imports a module whose types are already registered in the process
// without reading its qmldir (tst_qml_sandbox's aRefusedModuleTheProcessLoadedIsCaughtAtLoad).
// QmlSandbox::refusedModulesInProcess() checks that for kRefusedQtModules() before a view loads.

// Each allowed module's folder (`QtQuick/Controls`), exact.
inline const QStringList& kAllowedQtModules()
{
    static const QStringList v = [] {
        QStringList out;
        for (const auto& a : logos::qt::view::qml_imports::kAllowedQtModules)
            out << QString::fromStdString(logos::qt::view::qml_imports::folderOf(a.uri));
        return out;
    }();
    return v;
}

// The modules a view may import by name, as the sandbox's log names them.
inline const QStringList& kViewImportableQtModules()
{
    static const QStringList v = [] {
        QStringList out;
        for (const auto& a : logos::qt::view::qml_imports::kAllowedQtModules)
            if (a.use == logos::qt::view::qml_imports::Use::View)
                out << QString::fromUtf8(a.uri.data(), static_cast<qsizetype>(a.uri.size()));
        return out;
    }();
    return v;
}

// Qt's modules that hand a view a file path, or write a file where the view says (Fable's review of
// the QML surface design, P1; a planted view did both through the sandbox at 70b4d0a). Refused even
// where an allowed folder would hold them, and named so the load check and the shell's own QML
// (tst_qml_sandbox) are held to the same list. What replaces them is Host.pickFile and Host.saveFile.
struct RefusedQtModule {
    QString dir;  // under each of Qt's import roots
    QString uri;
    QString why;
};

inline const std::vector<RefusedQtModule>& kRefusedQtModules()
{
    static const std::vector<RefusedQtModule> v = [] {
        // Read each entry as a constant expression so main_ui (which includes this header via
        // RefusedModulesInterceptor.h) never ODR-uses logos::qt::view::qml_imports::kRefusedQtModules
        // and stays free of logos::qt:: symbols under symbol-gate.
        auto one = []<std::size_t I>() -> RefusedQtModule {
            constexpr std::string_view uri = logos::qt::view::qml_imports::kRefusedQtModules[I].uri;
            constexpr std::string_view why = logos::qt::view::qml_imports::kRefusedQtModules[I].why;
            QString qUri = QString::fromUtf8(uri.data(), static_cast<qsizetype>(uri.size()));
            QString dir = qUri;
            dir.replace(QLatin1Char('.'), QLatin1Char('/'));
            return {std::move(dir), std::move(qUri),
                    QString::fromUtf8(why.data(), static_cast<qsizetype>(why.size()))};
        };
        return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
            return std::vector<RefusedQtModule>{one.template operator()<Is>()...};
        }(std::make_index_sequence<std::size(logos::qt::view::qml_imports::kRefusedQtModules)>{});
    }();
    return v;
}
