#pragma once
// The run of an app's view that a surface shows, and its stops, which end this run and no other [G1501]. On the GUI thread.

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

    // The instance that the surface opens.
    void is(const QString& instance) { m_instance = instance; }
    // The app is closed: whatever the view does, it is stopped. `atTheStop` is called right before, for what else the surface ends then. Both
    // happen once: a surface comes here again when it is deleted, and the view may be somebody else's by then.
    void close(const std::function<void()>& atTheStop = {});
    // A view of this instance is there. Which wish it runs by is read now, and once: a later answer can be about a later run.
    void shown(const QString& instance);
    void gone() { m_shown = false; }
    // Stops the instance if it still has the wish of the run that was shown last. `onceStopped` is called when the
    // Runtime has taken the stop, and not when it has refused it.
    void stopEnded(std::function<void()> onceStopped = {});

private:
    void look(int looks, const std::function<void()>& onceStopped);
    void lookAgain(int looks, const std::function<void()>& onceStopped, const QString& why);

    QPointer<ShellRuntimeAdapter> m_runtime;
    const int m_lookAgainMs;
    QString m_instance;
    std::optional<std::uint64_t> m_wish;
    QString m_saw;   // what the last look has shown, for the log
    bool m_shown = false;
    quint64 m_turn = 0;   // a new one with each view and with the end of the surface: what was asked before counts no more
};

}  // namespace logos::shell
