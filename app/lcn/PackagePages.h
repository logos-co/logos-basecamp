#pragma once

#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

namespace logos::lcn {

// Every entry of the Package Manager's `list_packages` or `list_installed_packages`, page by page. The call succeeds where the
// answer is an error, as it is without a list in use [SPEC PM §15]: then there are no entries, and `errorOut` says why.
inline QVariantList everyPackage(const std::function<QVariantMap(const QVariantMap& request, QString* error)>& ask, QString* errorOut) {
    constexpr int kMostPages = 1000;
    const auto no = [errorOut](const QString& why) {
        if (errorOut) *errorOut = why;
        return QVariantList{};
    };
    QVariantList all;
    QVariantMap request;
    for (int page = 0; page < kMostPages; ++page) {
        QString why;
        const QVariantMap answer = ask(request, &why);
        if (!why.isEmpty()) return no(why);
        if (answer.contains(QStringLiteral("error"))) {
            const QVariantMap error = answer.value(QStringLiteral("error")).toMap();
            const QString code = error.value(QStringLiteral("code")).toString(), message = error.value(QStringLiteral("message")).toString();
            return no(message.isEmpty() ? code : code + QStringLiteral(": ") + message);
        }
        if (!answer.contains(QStringLiteral("packages"))) return no(QStringLiteral("the Package Manager's answer is not clear"));
        all += answer.value(QStringLiteral("packages")).toList();
        const QString next = answer.value(QStringLiteral("next_cursor")).toString();
        if (next.isEmpty()) return all;
        if (next == request.value(QStringLiteral("cursor")).toString()) break;
        request.insert(QStringLiteral("cursor"), next);
    }
    return no(QStringLiteral("the Package Manager's list does not end"));
}

}  // namespace logos::lcn
