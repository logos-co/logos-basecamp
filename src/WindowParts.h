#pragma once

#include <QList>
#include <QObject>
#include <QPointer>

#include <functional>

class QWidget;

// F6 takes the keyboard to the next part of the window, Shift+F6 to the one before. An app keeps Tab for its own fields, so without this a
// person who uses no mouse cannot leave it [G1484]. The keys are taken where the window gets them, before any app or shortcut.
class WindowParts final : public QObject {
    Q_OBJECT

public:
    // `parts` is asked at each press: what is in `inWindow`'s window now, in the order of F6.
    WindowParts(QWidget* inWindow, std::function<QList<QWidget*>()> parts);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void go(bool back) const;

    QPointer<QWidget> m_inWindow;
    std::function<QList<QWidget*>()> m_parts;
};
