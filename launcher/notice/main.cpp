// basecamp-notice [--still-starting] <title>: shows the text of its standard input in a small window, until the person closes it.
// Ends with 0 for "OK". With --still-starting it has "Quit" too, which ends it with 2, and it goes with the program that started it.

#include "NoticeWindow.h"

#include <QApplication>
#include <QFile>
#include <QTimer>

#include <cstdio>
#include <unistd.h>

int main(int argc, char** argv)
{
    const pid_t parent = getppid();
    // The bundle without Wayland plugins runs under Wayland too, by X11.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "wayland;xcb");
    QApplication app(argc, argv);
    QApplication::setDesktopFileName(QStringLiteral("logos-basecamp"));
    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly)) return 1;
    QStringList args = QApplication::arguments().mid(1);
    const bool stillStarting = args.removeAll(QStringLiteral("--still-starting")) > 0;
    QDialog window;
    logos::notice::fill(window, args.value(0), QString::fromUtf8(in.read(65536)), stillStarting);
    QTimer alone;
    QObject::connect(&alone, &QTimer::timeout, &window, [&window, parent] { if (getppid() != parent) window.reject(); });
    if (stillStarting) alone.start(1000);
    const int end = window.exec();
    return end == QDialog::Accepted ? 0 : end == logos::notice::kQuit ? 2 : 1;
}
