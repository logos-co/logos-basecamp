#include "BasecampiumShellView.h"

#include "BasecampiumFrame.h"
#include "ShellCore.h"

#include <QQuickStyle>

BasecampiumShellView::BasecampiumShellView(QObject* parent)
    : QObject(parent)
{
}

BasecampiumShellView::~BasecampiumShellView()
{
    destroyShell(m_shell.data());
}

QWidget* BasecampiumShellView::createShell(IShellHost* host)
{
    if (!host) qFatal("BasecampiumShellView::createShell requires an IShellHost");
    if (!m_shell) {
        // The design system's controls are drawn on Basic.
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        m_shell = new ShellCore(host, [](const ShellFrameParts& parts) {
            return new BasecampiumFrame(parts);
        });
    }
    return m_shell.data();
}

void BasecampiumShellView::destroyShell(QWidget* widget)
{
    if (!widget) return;
    // Detached first, so no host callback reaches a half-destroyed core.
    if (widget == m_shell) {
        m_shell->detachFromHost();
        m_shell = nullptr;
    }
    delete widget;
}

int BasecampiumShellView::hostAbiVersion() const
{
    return IShellHost_abi;
}
