#include "WorkerThreads.h"

#include <QCoreApplication>
#include <QObject>
#include <QThread>

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace logos::lcn::workers {

namespace {

std::mutex& mu() {
    static std::mutex m;
    return m;
}

std::condition_variable& ended() {
    static std::condition_variable cv;
    return cv;
}

int& count() {
    static int n = 0;
    return n;
}

}  // namespace

void start(std::function<void()> work) {
    {
        std::lock_guard<std::mutex> lock(mu());
        ++count();
    }
    QThread* t = QThread::create([work = std::move(work)]() {
        if (work) work();
        {
            std::lock_guard<std::mutex> lock(mu());
            --count();
        }
        ended().notify_all();
    });
    QObject::connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

int running() {
    std::lock_guard<std::mutex> lock(mu());
    return count();
}

bool waitAll(int timeoutMs) {
    std::unique_lock<std::mutex> lock(mu());
    return ended().wait_for(lock, std::chrono::milliseconds(timeoutMs), [] { return count() == 0; });
}

bool onGuiThread() {
    const QCoreApplication* app = QCoreApplication::instance();
    return app && QThread::currentThread() == app->thread();
}

}  // namespace logos::lcn::workers
