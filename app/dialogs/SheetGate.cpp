#include "SheetGate.h"

#include <QDialog>
#include <QWidget>

#include <algorithm>
#include <utility>

namespace logos::dialogs {

namespace {
constexpr int kWatchMs = 5000;   // nothing tells when a panel goes with its icons

bool holdsTheWindow(const QDialog* sheet) { return sheet->windowModality() != Qt::NonModal; }
}

SheetGate::SheetGate(QWidget* window, QObject* parent) : QObject(parent), m_window(window) {
    m_soon.setSingleShot(true);
    m_watch.setInterval(kWatchMs);
    connect(&m_soon, &QTimer::timeout, this, &SheetGate::look);
    connect(&m_watch, &QTimer::timeout, this, &SheetGate::look);
}

void SheetGate::open(QDialog* sheet) { ask(sheet, {}); }
void SheetGate::openForApp(QDialog* sheet, std::function<void()> refused) { ask(sheet, std::move(refused)); }

void SheetGate::listenTo(QDialog* sheet) {
    connect(sheet, &QDialog::finished, this, [this, sheet] { gone(sheet); });
    connect(sheet, &QObject::destroyed, this, &SheetGate::gone);
}

void SheetGate::ask(QDialog* sheet, std::function<void()> refused) {
    listenTo(sheet);
    if (isFree()) {
        show(sheet);
    } else if (refused && !canTell()) {
        refused();
    } else {
        m_waiting.append({sheet, std::move(refused)});
        look();
    }
}

void SheetGate::openNext(QDialog* sheet) {
    listenTo(sheet);
    m_waiting.prepend({sheet, {}});
    look();
}

void SheetGate::openBeforeHiding(QDialog* sheet) {
    listenTo(sheet);
    m_beforeHiding = sheet;
    show(sheet);
}

void SheetGate::show(QDialog* sheet) {
    m_open.append(sheet);
    if (holdsTheWindow(sheet)) sheet->open();   // never exec() (G1109)
    else sheet->show();
}

void SheetGate::gone(QObject* sheet) {
    m_open.removeIf([sheet](const QPointer<QDialog>& p) { return !p || p.data() == sheet; });
    m_waiting.removeIf([sheet](const Waiting& w) { return !w.sheet || w.sheet.data() == sheet; });
    if (m_beforeHiding.data() == sheet) m_beforeHiding = nullptr;
    lookSoon();   // whoever answered may hide the window yet
}

void SheetGate::windowHidden(bool told) {
    if (m_hidden) return;
    if (!m_stopped) {
        m_hidden = true;
        m_told = told || (m_alone && m_told);   // whoever is not there has heard it once, whatever becomes of the window meanwhile
        emit hiddenChanged(true);
    }
    for (const QPointer<QDialog>& p : QList(m_open))
        if (p && !holdsTheWindow(p)) p->reject();
    look();
}

void SheetGate::windowShown() {
    if (m_stopped) return;
    if (m_hidden) {
        m_hidden = false;   // `m_told` stays until the person is there: a look can come before Basecamp is in front
        emit hiddenChanged(false);
    }
    lookSoon();   // the window is not on the screen before its show() is over
}

void SheetGate::stop() {
    m_stopped = true;
    m_soon.stop();
    m_watch.stop();
}

void SheetGate::goOn(bool somebodyIsThere) {
    m_stopped = false;
    m_alone = !somebodyIsThere;
    lookSoon();
}

void SheetGate::setSecretsWaiting(int count) {
    if (m_secrets == count) return;
    m_secrets = count;
    lookSoon();
}

void SheetGate::lookSoon() {
    if (!m_stopped) m_soon.start(0);
}

bool SheetGate::mayOpen() const {
    return !m_stopped && !m_alone && !m_hidden && !m_beforeHiding && m_window && m_window->isVisible() && !isAway();
}

bool SheetGate::isBusy() const {
    return std::any_of(m_open.cbegin(), m_open.cend(), [](const QPointer<QDialog>& p) { return p && holdsTheWindow(p); });
}

void SheetGate::look() {
    if (m_stopped) return;
    if (mayOpen()) {
        while (!isBusy() && !m_waiting.isEmpty())
            if (QDialog* next = m_waiting.takeFirst().sheet) show(next);
    } else if (!canTell()) {
        QList<Waiting> apps;
        for (auto it = m_waiting.begin(); it != m_waiting.end();) {
            if (it->refused) {
                apps.append(std::move(*it));
                it = m_waiting.erase(it);
            } else {
                ++it;
            }
        }
        for (const Waiting& w : apps)
            if (w.sheet) w.refused();
        emit nobodyToTell();
    }

    const bool unseen = m_hidden || m_alone || isAway();
    if (!m_hidden && !m_alone && !(m_away && m_away())) m_told = false;
    const bool app = m_secrets > 0 || std::any_of(m_waiting.cbegin(), m_waiting.cend(), [](const Waiting& w) { return bool(w.refused); });
    if (const bool waits = unseen && app; waits != m_marked) {
        m_marked = waits;
        emit appWaits(waits);
    }
    if (m_marked && !m_told) {
        m_told = true;
        emit tell();
    }
    if (unseen && (app || !m_waiting.isEmpty())) m_watch.start();
    else m_watch.stop();
    emit changed();
}

}  // namespace logos::dialogs
