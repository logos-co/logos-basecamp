#include "LegacyShellView.h"

#include "LegacyFrame.h"
#include "ShellCore.h"
#include "IShellHost.h"

#include <QQuickStyle>
#include <QWidget>

LegacyShellView::LegacyShellView(QObject* parent)
    : QObject(parent)
{
}

LegacyShellView::~LegacyShellView()
{
    // Null if Window already destroyed the central widget; otherwise this is
    // the last chance to detach the observer.
    destroyShell(m_shell.data());
}

QWidget* LegacyShellView::createShell(IShellHost* host)
{
    // Every host operation goes through this pointer; a null one would surface
    // later as a null dereference inside a click handler instead of here.
    if (!host) {
        qFatal("LegacyShellView::createShell requires an IShellHost");
    }

    if (!m_shell) {
        QQuickStyle::setStyle("Basic");
        m_shell = new ShellCore(host, [](const ShellFrameParts& parts) {
            return new LegacyFrame(parts);
        });
    }
    return m_shell.data();
}

void LegacyShellView::destroyShell(QWidget* widget)
{
    if (!widget) {
        return;
    }

    // Detach before deleting so no in-flight host callback reaches a
    // half-destroyed observer. ShellCore's destructor does the same when
    // Qt's teardown gets there first; both are idempotent.
    if (widget == m_shell) {
        m_shell->detachFromHost();
        m_shell = nullptr;
    }

    delete widget;
}

int LegacyShellView::hostAbiVersion() const
{
    return IShellHost_abi;
}
