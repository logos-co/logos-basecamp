#include "TestShellView.h"

#include "ShellCore.h"
#include "TestShellFrame.h"

#include <QQuickStyle>

TestShellView::TestShellView(QObject* parent)
    : QObject(parent)
{
}

TestShellView::~TestShellView()
{
    destroyShell(m_shell.data());
}

QWidget* TestShellView::createShell(IShellHost* host)
{
    if (!host) qFatal("TestShellView::createShell requires an IShellHost");
    if (!m_shell) {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        m_shell = new ShellCore(host, [](const ShellFrameParts& parts) {
            return new TestShellFrame(parts);
        });
    }
    return m_shell.data();
}

void TestShellView::destroyShell(QWidget* widget)
{
    if (!widget) return;
    // Detached first, so no host callback reaches a half-destroyed core.
    if (widget == m_shell) {
        m_shell->detachFromHost();
        m_shell = nullptr;
    }
    delete widget;
}

int TestShellView::hostAbiVersion() const
{
    return IShellHost_abi;
}
