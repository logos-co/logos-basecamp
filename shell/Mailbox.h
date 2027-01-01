#pragma once
#include <QMetaObject>

#include <functional>
#include <mutex>
#include <utility>

namespace logos::shell {

// Work for an object's own thread, from any thread, until the object closes it.
template <class T>
class Mailbox {
public:
    explicit Mailbox(T* to) : m_to(to) {}
    void post(std::function<void(T&)> work)
    {
        const std::lock_guard<std::mutex> lock(m_mu);
        if (!m_to) return;
        QMetaObject::invokeMethod(m_to, [to = m_to, work = std::move(work)]() { work(*to); }, Qt::QueuedConnection);
    }
    void close()
    {
        const std::lock_guard<std::mutex> lock(m_mu);
        m_to = nullptr;
    }

private:
    std::mutex m_mu;
    T* m_to;
};

}  // namespace logos::shell
