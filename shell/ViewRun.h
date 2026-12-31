#pragma once
// The run of an app's view that a surface shows, and the late stop that ends this run and no other [G1501]. On the GUI thread.

#include "../app/lcn/LateStop.h"

#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <functional>
#include <optional>

namespace logos::shell {

class ShellRuntimeAdapter;

class ViewRun final : public QObject {
    Q_OBJECT

public:
    explicit ViewRun(ShellRuntimeAdapter* runtime, QObject* parent = nullptr, int lookAgainMs = logos::lcn::kLookAgainMs);

    // A view of this instance is there. Which wish it runs by is read now, and once: a later answer can be about a later run.
    void shown(const QString& instance);
    void gone() { m_shown = false; }
    // The app was closed, and its surface has sent a stop of its own.
    void closed();
    // Stops the instance if it still has the wish of the run that was shown last. `onceStopped` is called when the
    // Runtime has taken the stop, and not when it has refused it.
    void stopEnded(std::function<void()> onceStopped = {});

private:
    void look(int looks, const std::function<void()>& onceStopped);
    void lookAgain(int looks, const std::function<void()>& onceStopped, const char* why);

    QPointer<ShellRuntimeAdapter> m_runtime;
    const int m_lookAgainMs;
    QString m_instance;
    std::optional<std::uint64_t> m_wish;
    bool m_shown = false;
    quint64 m_turn = 0;   // a new one with each view and with the end of the surface: what was asked before counts no more
};

}  // namespace logos::shell
