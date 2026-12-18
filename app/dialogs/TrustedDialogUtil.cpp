#include "TrustedDialogUtil.h"

#include <QDialog>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <mutex>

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

}  // namespace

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
