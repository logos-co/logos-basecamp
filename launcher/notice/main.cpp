// basecamp-notice <title>: shows the text of its standard input in a small window, until the person closes it.

#include "NoticeWindow.h"

#include <QApplication>
#include <QFile>

#include <cstdio>

int main(int argc, char** argv)
{
    // The bundle without Wayland plugins runs under Wayland too, by X11.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "wayland;xcb");
    QApplication app(argc, argv);
    QApplication::setDesktopFileName(QStringLiteral("logos-basecamp"));
    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly)) return 1;
    const QStringList args = QApplication::arguments();
    QDialog window;
    logos::notice::fill(window, args.size() > 1 ? args.at(1) : QString(), QString::fromUtf8(in.read(65536)));
    return window.exec() == QDialog::Accepted ? 0 : 1;
}
