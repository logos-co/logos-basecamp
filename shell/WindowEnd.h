#pragma once
// The end of the shell's window, and of the parts the window was given.
//
// The window and its backend keep plain pointers to parts that the shell made. In Form B the Qt host
// deletes the window, and it does so later while a nested event loop is open ([G1109]). So a part
// that the window uses has to live until the window is gone, and must not be deleted twice.
#include "../app/lcn/WorkerThreads.h"
#include "../app/views/FormBViewManager.h"

#include <QAccessible>
#include <QCoreApplication>
#include <QEvent>
#include <QObject>
#include <QPointer>
#include <QWidget>

#include <memory>
#include <utility>

namespace logos::shell {

// How long the shell waits for its own threads before the parts they call go. While logosd says nothing a reading is out most of
// the time, and a window that ends then waits all of it.
inline constexpr int kWorkersWaitMs = 1500;

// Hides the window and ends it: by the Qt host in Form B, here in Form A. Null when it is gone,
// otherwise the window that the Qt host deletes later.
template <class Window>
QPointer<Window> endWindow(std::unique_ptr<Window>& window, logos::views::FormBViewManager* formB)
{
    const auto runDeferredDeletes = [] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    };
    QPointer<Window> late(window.get());
    if (window) {
        window->hide();
        runDeferredDeletes();
    }
    const bool byQtHost = formB && formB->isRunning();
    if (!byQtHost && formB) formB->shutdown();
    if (byQtHost || window) {
        auto previousHandler = QAccessible::installUpdateHandler([](QAccessibleEvent*) {});
        if (byQtHost) {
            // The Qt host owns the window from here on.
            formB->teardownWindow(window.release(), nullptr);
        } else {
            window.reset();
        }
        runDeferredDeletes();
        QAccessible::installUpdateHandler(previousHandler);
    }
    return late;
}

// The window's backend takes the intents host as its child and deletes it. The shell deletes it only
// when nobody took it: a start that ended before there was a window.
template <class Part>
void freeIfUntaken(QPointer<Part>& part)
{
    if (part && !part->parent()) delete part.data();
    part.clear();
}

// A thread that has not ended after the wait still calls the part, for example the read of an app's record while the
// Package Manager is slow. The part stays then: this process is ending.
template <class Part>
void freeUnlessCalled(std::unique_ptr<Part> part, int waitMs)
{
    if (part && !logos::lcn::workers::waitAll(waitMs)) (void)part.release();
}

// Frees a part that the window uses but does not own: now, or as soon as a late window is gone. The caller has
// waited for the threads already.
// A late window frees it at its `destroyed`: after the window's own destructor, but before Qt deletes
// the window's children and what the window's end posted for deletion. So no destructor of those may
// call the part (the runtime client).
template <class Part>
void freeAfterWindow(QWidget* lateWindow, std::unique_ptr<Part> part)
{
    if (!part) return;
    if (!lateWindow) return freeUnlessCalled(std::move(part), 0);
    QObject::connect(lateWindow, &QObject::destroyed,
                     [kept = std::make_shared<std::unique_ptr<Part>>(std::move(part))]() {
                         // The window's end may have started a thread.
                         freeUnlessCalled(std::move(*kept), kWorkersWaitMs);
                     });
}

}  // namespace logos::shell
