#pragma once
// The one door for the dialogs of the shell [G1483]. The X hides Basecamp's window, and Basecamp goes on, so an app can ask for
// something while nobody looks. No sheet opens then: it would stand alone on the screen, brought there by an app. It waits here
// until the person has the window back, and the icon says that an app waits, once each time that the window is hidden. The window
// never comes by itself, but for one case: after a Quit that failed, which the person asked for and no app can. With no icon to say it,
// an app's question is refused at once.
//
// Every dialog of the shell opens through open() or openForApp(), and tst_sheet_gate looks for one that does not. An app's own
// file dialog is the view host's: it opens only for the view with `Host.active`, which no view has while the window is hidden.

#include <QList>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>

class QDialog;
class QWidget;

namespace logos::dialogs {

class SheetGate final : public QObject {
    Q_OBJECT

public:
    // As many of the apps' questions wait as secrets do (CONSENT-PROMPT.md §2.5), and one for each app.
    static constexpr int kMostWaiting = 16;

    explicit SheetGate(QWidget* window, QObject* parent = nullptr);

    // Whether there is an icon of ours, asked each time: a panel can come late, and go. None without a probe.
    void setIconProbe(std::function<bool()> probe) { m_icon = std::move(probe); }
    // Whether the system has put the window away without a word of ours: minimised, or hidden with the whole program.
    void setAwayProbe(std::function<bool()> probe) { m_away = std::move(probe); }

    // The shell's own sheet, or one that the person asked for. It waits for as long as it takes.
    void open(QDialog* sheet);
    // A sheet that an app asked for. `refused` is called in its place when nobody can be told of it, now or later; then the
    // sheet is the caller's to end.
    void openForApp(QDialog* sheet, std::function<void()> refused);
    // Before the sheets that wait: what became of the person's Quit.
    void openNext(QDialog* sheet);
    // The sheet after which the window hides: what comes meanwhile waits as if the window were hidden already.
    void openBeforeHiding(QDialog* sheet);

    // The window tells what becomes of it. `told`: before a crash, the person had heard that an app waits.
    void windowHidden(bool told = false);
    void windowShown();
    // Something may have changed that nobody tells: the system's own hide, the icon.
    void look();
    // Basecamp ends: nothing opens any more, and nobody hears of the window. Before the window is taken down, which closes its sheets.
    // Whatever leaves the window usable still goes when the window does.
    void stop();
    // It did not end after all. While nobody is there to read that, no sheet that came to the gate opens, and of an app that asks the person is
    // told as of a hidden window, until it goes on again with them.
    void goOn(bool somebodyIsThere = true);
    bool isStopped() const { return m_stopped; }

    // How many secrets wait. They have a queue of their own, since each waits for its app too.
    void setSecretsWaiting(int count);

    bool mayOpen() const;
    // Whether a sheet asked for now would be the next that the person sees.
    bool isFree() const { return mayOpen() && m_waiting.isEmpty(); }
    // A sheet is open, or made and not drawn yet: the window must not hide under it, and no second one opens. A dialog that
    // leaves the window usable is none of them: it goes with the window.
    bool isBusy() const;
    bool isHidden() const { return m_hidden; }
    bool hasTold() const { return m_told; }
    bool canTell() const { return !m_hidden || hasIcon(); }
    int waiting() const { return int(m_waiting.size()); }

signals:
    void hiddenChanged(bool hidden);
    // An app waits and the person does not see the window, or no longer. For the icon's mark.
    void appWaits(bool waits);
    // The one message for each time that the person does not see the window.
    void tell();
    // The window is hidden, and nothing can say that an app waits.
    void nobodyToTell();
    // Whether something may open now can have changed.
    void changed();

private:
    struct Waiting {
        QPointer<QDialog> sheet;
        std::function<void()> refused;   // an app's
    };

    void ask(QDialog* sheet, std::function<void()> refused);
    void listenTo(QDialog* sheet);
    void show(QDialog* sheet);
    void gone(QObject* sheet);
    void lookSoon();
    bool hasIcon() const { return m_icon && m_icon(); }
    bool isAway() const { return m_away && m_away() && hasIcon(); }

    QPointer<QWidget> m_window;
    std::function<bool()> m_icon, m_away;
    QList<QPointer<QDialog>> m_open;
    QList<Waiting> m_waiting;
    QPointer<QDialog> m_beforeHiding;
    QTimer m_soon, m_watch;
    int m_secrets = 0;
    bool m_hidden = false, m_stopped = false, m_alone = false, m_marked = false, m_told = false;
};

}  // namespace logos::dialogs
