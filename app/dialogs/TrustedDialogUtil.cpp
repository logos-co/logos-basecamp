#include "TrustedDialogUtil.h"

#include <QAbstractButton>
#include <QApplication>
#include <QBasicTimer>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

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
// is not its Cancel until it was on the screen for yesWaitMs(). It refuses the press and leaves the button as it is: whether a button
// is on is the sheet's own rule, which can change while it is open, and a press needs both.
class FirstMoment final : public QObject {
public:
    FirstMoment(QDialog* sheet, const QAbstractButton* cancel) : QObject(sheet), m_sheet(sheet), m_cancel(cancel) {
        setObjectName(QLatin1String(kFirstMoment));
        sheet->installEventFilter(this);
    }

    bool isOver() const { return m_over; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == m_sheet) {
            if (event->type() == QEvent::Show) {
                m_over = m_seen = false;
                m_time.stop();
                for (auto* button : m_sheet->findChildren<QAbstractButton*>())
                    if (button != m_cancel) button->installEventFilter(this);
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
            begin();
            return false;
        case QEvent::KeyPress:
            if (const auto* key = static_cast<QKeyEvent*>(event);
                key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab || key->matches(QKeySequence::Cancel))
                return false;
            [[fallthrough]];
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::Shortcut:   // Alt with the button's letter
            if (m_over) return false;
            begin();   // somebody who clicks on and on gets through only after a pause
            return true;
        default:
            return false;
        }
    }

    // The end of the time goes round the event loop once more, behind the presses that waited while the program was busy.
    void timerEvent(QTimerEvent*) override {
        if (std::exchange(m_lastRound, true)) {
            m_time.stop();
            m_over = true;
        } else {
            m_time.start(0, this);
        }
    }

private:
    void begin() {
        if (!m_seen) return;
        m_over = m_lastRound = false;
        m_time.start(yesWaitMs(), this);
    }

    QDialog* m_sheet;
    const QAbstractButton* m_cancel;
    QBasicTimer m_time;
    bool m_seen = false, m_lastRound = false, m_over = false;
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
