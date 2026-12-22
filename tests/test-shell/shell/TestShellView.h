#pragma once

#include "IShellView.h"

#include <QObject>
#include <QPointer>

class ShellCore;

// The test shell's plugin entry: a ShellCore (shell-common) holding a
// TestShellFrame. Built from the shell API alone; it never ships
// (docs/making-a-shell.md).
class TestShellView : public QObject, public IShellView {
    Q_OBJECT
    Q_INTERFACES(IShellView)
    Q_PLUGIN_METADATA(IID IShellView_iid FILE "metadata.json")

public:
    explicit TestShellView(QObject* parent = nullptr);
    ~TestShellView() override;

    QWidget* createShell(IShellHost* host) override;
    void     destroyShell(QWidget* widget) override;
    int      hostAbiVersion() const override;

private:
    QPointer<ShellCore> m_shell;
};
