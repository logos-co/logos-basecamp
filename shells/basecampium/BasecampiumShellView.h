#pragma once

#include "IShellView.h"

#include <QObject>
#include <QPointer>

class ShellCore;

// Basecampium's plugin entry: a ShellCore (shell-common) holding a
// BasecampiumFrame. Started with BASECAMP_SHELL=basecampium; Legacy starts
// instead when it fails to (app/utils/ShellStart.h).
class BasecampiumShellView : public QObject, public IShellView {
    Q_OBJECT
    Q_INTERFACES(IShellView)
    Q_PLUGIN_METADATA(IID IShellView_iid FILE "metadata.json")

public:
    explicit BasecampiumShellView(QObject* parent = nullptr);
    ~BasecampiumShellView() override;

    QWidget* createShell(IShellHost* host) override;
    void     destroyShell(QWidget* widget) override;
    int      hostAbiVersion() const override;

private:
    QPointer<ShellCore> m_shell;
};
