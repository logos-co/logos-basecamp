#include "TrustedDialogUtil.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QApplication>
#include <QBasicTimer>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <mutex>
#include <utility>

namespace logos::dialogs {

namespace {

std::mutex& hookMutex() {
    static std::mutex mu;
    return mu;
}

TrustDialogFn& hookSlot() {
    static TrustDialogFn fn;
    return fn;
}

constexpr char kFirstMoment[] = "trustedFirstMoment";

// A click that was meant for something else must not land on a Yes: a sheet can come up under the mouse, a moment after a click in the
// app that brought it about, and the second click of a double click is then on the way. So a sheet refuses every press on a button that
// is not its Cancel, and on a list, whose marked row a Yes can mean, until it was on the screen for yesWaitMs(). It refuses the press and
// leaves the button as it is: whether a button is on is the sheet's own rule, which can change while it is open, and a press needs both.
// It listens at the application, so a button that is made later waits too.
class FirstMoment final : public QObject {
public:
    FirstMoment(QDialog* sheet, QAbstractButton* cancel) : QObject(sheet), m_sheet(sheet), m_cancel(cancel) {
        setObjectName(QLatin1String(kFirstMoment));
        qApp->installEventFilter(this);
    }

    bool isOver() const { return m_over; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == m_sheet) {
            if (event->type() == QEvent::Show) {
                m_over = m_seen = false;
                m_time.stop();
            } else if (event->type() == QEvent::Paint && !m_seen) {
                m_seen = true;   // only now: a sheet can wait behind another one before it is on the screen
                begin();
            } else if (event->type() == QEvent::WindowUnblocked || event->type() == QEvent::WindowActivate) {
                begin();   // what was in front of it is gone, a later sheet or another program's window: so is what the mouse was on
            }
            return false;
        }
        switch (event->type()) {
        case QEvent::Show:   // the button has come, or another one came and moved it: what is under the mouse is new again
        case QEvent::Move:
            if (holds(watched)) begin();
            return false;
        case QEvent::KeyPress:
            if (const auto* key = static_cast<QKeyEvent*>(event);
                key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab || key->matches(QKeySequence::Cancel)
                || (key->matches(QKeySequence::InsertParagraphSeparator) && !qobject_cast<QAbstractButton*>(watched)))
                return false;   // the last is Return in a list, which hands it on to the default button, the Cancel
            [[fallthrough]];
        case QEvent::Shortcut:   // Alt with the button's letter
            return holds(watched) && refuses();
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
            if (watched == m_sheet->windowHandle()) m_focus = m_sheet->focusWidget();   // the sheet's window gets the press first
            if (!holds(watched)) return false;
            m_refused = refuses();
            // Qt has moved the focus to the button by now. Left there, Space would be a Yes as soon as the moment is over.
            if (QWidget* back = m_focus ? m_focus.data() : m_cancel; m_refused && back) back->setFocus();
            return m_refused;
        case QEvent::MouseMove:   // the rest of a press that was refused: a list would mark the rows it passes, or say it was clicked
        case QEvent::MouseButtonRelease:
            return m_refused && holds(watched)
                && (event->type() == QEvent::MouseButtonRelease || static_cast<QMouseEvent*>(event)->buttons() != Qt::NoButton);
        default:
            return false;
        }
    }

    // The end of the time has one more round, for the presses that waited while the program was busy. It is longer than one pass of the
    // event loop, because in a pass the timers can come before what the window system has queued.
    void timerEvent(QTimerEvent*) override {
        constexpr int kLastRoundMs = 50;
        if (std::exchange(m_lastRound, true)) {
            m_time.stop();
            m_over = true;
        } else {
            m_time.start(kLastRoundMs, this);
        }
    }

private:
    bool holds(QObject* watched) const {
        const auto* widget = qobject_cast<QWidget*>(watched);
        if (!widget || widget == m_cancel || widget->window() != m_sheet) return false;
        return qobject_cast<const QAbstractButton*>(widget) || qobject_cast<const QAbstractItemView*>(widget)
            || qobject_cast<const QAbstractItemView*>(widget->parentWidget());   // its rows are drawn on a child, which gets the mouse
    }

    bool refuses() {
        if (m_over) return false;
        begin();   // somebody who clicks on and on gets through only after a pause
        return true;
    }

    void begin() {
        if (!m_seen) return;
        m_over = m_lastRound = false;
        m_time.start(yesWaitMs(), Qt::PreciseTimer, this);   // another kind may end a twentieth early
    }

    QDialog* m_sheet;
    QAbstractButton* m_cancel;
    QPointer<QWidget> m_focus;   // who had the focus before the last press
    QBasicTimer m_time;
    bool m_seen = false, m_lastRound = false, m_over = false, m_refused = false;
};

}  // namespace

int yesWaitMs() {
    constexpr int kLeast = 500;
    return std::max(kLeast, QApplication::doubleClickInterval());
}

bool takesYes(const QDialog* sheet) {
    const auto* moment = sheet ? sheet->findChild<QObject*>(QLatin1String(kFirstMoment), Qt::FindDirectChildrenOnly) : nullptr;
    return moment && static_cast<const FirstMoment*>(moment)->isOver();
}

void setDefaultTrustDialogHook(TrustDialogFn fn) {
    std::lock_guard<std::mutex> lock(hookMutex());
    hookSlot() = std::move(fn);
}

TrustDialogFn defaultTrustDialogHook() {
    std::lock_guard<std::mutex> lock(hookMutex());
    return hookSlot();
}

bool configureTrustedDialog(QDialog* dlg,
                            const lcn_trusted_qt_host_v1_t* hostTable,
                            QPushButton* defaultCancelButton) {
    if (!dlg) return false;

    dlg->setWindowModality(Qt::WindowModal);
    dlg->setAttribute(Qt::WA_DeleteOnClose, false);

    if (defaultCancelButton) {
        defaultCancelButton->setAutoDefault(true);
        defaultCancelButton->setDefault(true);
    }
    new FirstMoment(dlg, defaultCancelButton);

    if (hostTable != nullptr) {
        if (hostTable->version != LCN_TRUSTED_QT_HOST_VERSION || hostTable->trust_dialog == nullptr) {
            return false;
        }
        return hostTable->trust_dialog(hostTable->host_ctx, dlg) != nullptr;
    }

    const TrustDialogFn fn = defaultTrustDialogHook();
    if (!fn) {
        return false;
    }
    return fn(dlg) != nullptr;
}

QLabel* makePlainLabel(const QString& text, QWidget* parent, const char* objectName) {
    auto* label = new QLabel(parent);
    if (objectName && objectName[0] != '\0') {
        label->setObjectName(QLatin1String(objectName));
    }
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::NoTextInteraction);
    label->setWordWrap(true);
    label->setText(text);
    return label;
}

QFrame* makeUntrustedMessageBox(const QString& heading,
                                const QString& untrustedText,
                                QWidget* parent,
                                const char* bodyObjectName) {
    auto* frame = new QFrame(parent);
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setFrameShadow(QFrame::Plain);
    frame->setObjectName(QStringLiteral("untrustedMessageFrame"));

    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(4);

    auto* hdr = makePlainLabel(heading, frame, "untrustedMessageHeading");
    QFont hf = hdr->font();
    hf.setBold(true);
    hdr->setFont(hf);
    layout->addWidget(hdr);

    auto* body = makePlainLabel(untrustedText, frame, bodyObjectName ? bodyObjectName : "untrustedMessageBody");
    layout->addWidget(body);
    return frame;
}

}  // namespace logos::dialogs
