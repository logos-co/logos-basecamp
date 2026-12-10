#include "restricted/QmlOpenUrlRefusal.h"

#include "restricted/SandboxLogging.h"

#include <QStringList>
#include <QUrl>

// The shell's first private Qt header (QmlOpenUrlRefusal.h): QQmlGuiProvider and QQml_setGuiProvider,
// exported from QtQml (Qt 6.10.2, private/qqmlglobal_p.h l.248-260).
#include <QtQml/private/qqmlglobal_p.h>

namespace logos::restricted {

namespace {

class RefusingGuiProvider final : public QQmlGuiProvider {
public:
    QQmlGuiProvider* inner = nullptr;

    QQmlApplication* application(QObject* parent) override
    {
        return inner ? inner->application(parent) : QQmlGuiProvider::application(parent);
    }
    QObject* inputMethod() override { return inner ? inner->inputMethod() : QQmlGuiProvider::inputMethod(); }
    QObject* styleHints() override { return inner ? inner->styleHints() : QQmlGuiProvider::styleHints(); }
    QStringList fontFamilies() override
    {
        return inner ? inner->fontFamilies() : QQmlGuiProvider::fontFamilies();
    }
    bool openUrlExternally(const QUrl& url) override
    {
        // The scheme only: a mailto: or an address can carry what a view put in it.
        qCWarning(lcBasecampSandbox).noquote() << "Blocked Qt.openUrlExternally of a" << (url.scheme() + QLatin1Char(':'))
                                       << "URL: no QML in Logos Basecamp opens a link through Qt";
        return false;
    }
    QString pluginName() const override { return inner ? inner->pluginName() : QQmlGuiProvider::pluginName(); }
};

// Lives for the process: QtQml keeps a plain pointer to it.
RefusingGuiProvider* refusing()
{
    static RefusingGuiProvider* p = new RefusingGuiProvider;
    return p;
}

bool g_installed = false;

}  // namespace

void installQmlOpenUrlRefusal()
{
    if (g_installed) return;
    RefusingGuiProvider* p = refusing();
    QQmlGuiProvider* previous = QQml_setGuiProvider(p);
    if (previous != p) p->inner = previous;
    g_installed = true;
}

bool qmlOpenUrlRefusalInstalled()
{
    return g_installed;
}

void removeQmlOpenUrlRefusalForTesting()
{
    if (!g_installed) return;
    QQml_setGuiProvider(refusing()->inner);
    g_installed = false;
}

}  // namespace logos::restricted
