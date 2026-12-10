// srcdeps: lcn/WorkerThreads.cpp
//
// The store step's and the uninstall's threads are counted until their work ends, so the shell waits
// for them at quit before the runtime they call goes (Fable's smaller point on 70b4d0a).

#include "lcn/WorkerThreads.h"

#include <QTest>
#include <QThread>

#include <atomic>

namespace workers = logos::lcn::workers;

class TestWorkerThreads : public QObject {
    Q_OBJECT
private slots:
    void aQuitWaitsForTheWorkToEnd();
    void aWorkerIsNotTheGuiThread();
};

// Planted control: while the work is held, the wait times out and the work still counts.
void TestWorkerThreads::aQuitWaitsForTheWorkToEnd() {
    QVERIFY(workers::waitAll(5000));
    std::atomic<bool> release{false};
    std::atomic<int> done{0};
    for (int i = 0; i < 2; ++i) {
        workers::start([&]() {
            while (!release.load()) QThread::msleep(5);
            ++done;
        });
    }
    QCOMPARE(workers::running(), 2);
    QVERIFY(!workers::waitAll(100));
    QCOMPARE(done.load(), 0);

    release = true;
    QVERIFY(workers::waitAll(5000));
    QCOMPARE(done.load(), 2);
    QCOMPARE(workers::running(), 0);
}

// LcnCoreRuntime writes its module cache only where this says the GUI thread is: lcn_call's activator
// runs on these threads, and the GUI thread reads the cache unlocked. Planted control: the test's own
// thread, the application's, is the GUI thread.
void TestWorkerThreads::aWorkerIsNotTheGuiThread() {
    QVERIFY(workers::onGuiThread());
    std::atomic<int> seen{-1};
    workers::start([&]() { seen = workers::onGuiThread() ? 1 : 0; });
    QVERIFY(workers::waitAll(5000));
    QCOMPARE(seen.load(), 0);
}

QTEST_MAIN(TestWorkerThreads)
#include "worker_threads_test.moc"
