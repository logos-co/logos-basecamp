#pragma once

#include <QList>
#include <QObject>
#include <QPointer>

#include <functional>

class QKeyEvent;
class QWidget;

// The window's own keys, for a person who uses no mouse. F6 takes the keyboard to the next part of the window, Shift+F6 to the one before: an
// app keeps Tab for its own fields, so without this nobody could leave it [G1484]. Ctrl+W (Cmd+W on macOS, Ctrl+F4 too on Windows) closes the
// app in front [G1545]. Both are taken where the window gets them, before any app or shortcut, and no app hears them.
// It also knows whether anybody has used the window yet: with a hand, or with a key that types no letter [G1517].
class WindowParts final : public QObject {
    Q_OBJECT

public:
    // `parts` is asked at each press: what is in `inWindow`'s window now, in the order of F6.
    WindowParts(QWidget* inWindow, std::function<QList<QWidget*>()> parts, std::function<void()> closeTheApp = [] {});

    bool wasUsed() const { return m_wasUsed; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void go(bool back) const;
    bool takesClose(const QKeyEvent* key);

    QPointer<QWidget> m_inWindow;
    std::function<QList<QWidget*>()> m_parts;
    std::function<void()> m_closeTheApp;
    int m_closedBy = 0;   // the key that is held since, by its letter and by itself. Nothing more of it is for the app that comes in front
    quint32 m_closedAt = 0;
    bool m_wasUsed = false;
};
