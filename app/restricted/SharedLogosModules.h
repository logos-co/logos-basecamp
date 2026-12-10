#pragma once

#include <logos/qt/view/qml_imports.hpp>

#include <QString>
#include <QStringList>

// The shared Logos.* QML modules, from the one list (the view runtime's logos/qt/view/qml_imports.hpp,
// F10). Used in two places that must not drift:
//
//   * QmlSandbox::configure — which Logos.<X> subdirs of the vetted appLibDir are allowed roots (so
//     `import Logos.<X>` resolves at all): the design system's modules.
//   * RestrictedUrlInterceptor — `import Logos.<X>` never resolves from a plugin tree, even when it
//     holds a colliding path (an asset-only qml/icons/, say): the design system's modules, and
//     Logos.View and Logos.Testing, which the view runtime registers in C++ and no folder answers for.

// The design system's modules, each a folder under appLibDir/Logos.
inline const QStringList& kSharedLogosModules()
{
    static const QStringList v = [] {
        QStringList out;
        for (auto m : logos::qt::view::qml_imports::kSharedLogosModules)
            out << QString::fromUtf8(m.data(), static_cast<qsizetype>(m.size()));
        return out;
    }();
    return v;
}

// Every Logos.<X> a plugin tree may not answer for.
inline const QStringList& kReservedLogosModules()
{
    static const QStringList v = [] {
        QStringList out = kSharedLogosModules();
        for (auto m : logos::qt::view::qml_imports::kReservedLogosModules)
            out << QString::fromUtf8(m.data(), static_cast<qsizetype>(m.size()));
        return out;
    }();
    return v;
}
