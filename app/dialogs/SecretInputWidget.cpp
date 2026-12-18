#include "SecretInputWidget.h"
#include "TrustedDialogUtil.h"

#include <logos/sdk/wipe.hpp>

#include <QApplication>
#include <QClipboard>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QPainter>
#include <QPalette>
#include <QStyleOptionFrame>

#include <cstring>

namespace logos::dialogs {

namespace {

// Appends one Unicode codepoint as UTF-8 into `dst` (must have >= 4 bytes available) and returns
// its UTF-8 byte length (1..4), or 0 for disallowed control characters (C0 < 0x20 or DEL 0x7F).
std::uint8_t encodeCodepointUtf8(char32_t cp, char out[4]) noexcept {
    if (cp < 0x20u || cp == 0x7Fu) return 0u;
    if (cp < 0x80u) {
        out[0] = static_cast<char>(cp);
        return 1u;
    }
    if (cp < 0x800u) {
        out[0] = static_cast<char>(0xC0u | (cp >> 6u));
        out[1] = static_cast<char>(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp < 0x10000u) {
        out[0] = static_cast<char>(0xE0u | (cp >> 12u));
        out[1] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
        out[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = static_cast<char>(0xF0u | (cp >> 18u));
        out[1] = static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu));
        out[2] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
        out[3] = static_cast<char>(0x80u | (cp & 0x3Fu));
        return 4u;
    }
    return 0u;
}

}  // namespace

SecretInputWidget::SecretInputWidget(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("secretInputWidget"));
    // [B1-C2, G1166, G1217] Marks this non-QLineEdit widget for TrustedDialog's input-method
    // caret/signal isolation inside `lcn-qt-host`'s single-image `LcnQt::guard_widgets`.
    setProperty(kSecretFieldProperty, true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled, true);
    setInputMethodHints(Qt::ImhHiddenText | Qt::ImhSensitiveData |
                        Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    setAttribute(Qt::WA_KeyCompression, false);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    m_utf8.reserve(m_maxBytes);
    m_charLens.reserve(m_maxBytes);
}

SecretInputWidget::~SecretInputWidget() {
    wipe();
}

void SecretInputWidget::setMaxBytes(std::size_t maxBytes) {
    if (maxBytes == 0u) maxBytes = 1u;
    if (maxBytes > kDefaultMaxBytes) maxBytes = kDefaultMaxBytes;
    m_maxBytes = maxBytes;
    if (m_utf8.capacity() < m_maxBytes) {
        // Reserve without leaking previous bytes in freed old heap buffer: copy -> wipe old -> swap.
        std::vector<char> grown;
        grown.reserve(m_maxBytes);
        grown.assign(m_utf8.begin(), m_utf8.end());
        if (m_utf8.capacity() > 0u) {
            logos::sdk::secure_zero(m_utf8.data(), m_utf8.capacity());
        }
        m_utf8.swap(grown);
        if (grown.capacity() > 0u) {
            logos::sdk::secure_zero(grown.data(), grown.capacity());
        }
    }
    while (m_utf8.size() > m_maxBytes && !m_charLens.empty()) {
        backspaceOne();
    }
}

void SecretInputWidget::setPlaceholderText(const QString& placeholder) {
    m_placeholder = placeholder;
    update();
}

bool SecretInputWidget::equalsSecret(const SecretInputWidget& other) const noexcept {
    if (m_utf8.size() != other.m_utf8.size()) return false;
    unsigned char diff = 0u;
    for (std::size_t i = 0; i < m_utf8.size(); ++i) {
        diff |= static_cast<unsigned char>(m_utf8[i]) ^ static_cast<unsigned char>(other.m_utf8[i]);
    }
    return diff == 0u;
}

std::vector<std::uint8_t> SecretInputWidget::takeSecret() {
    std::vector<std::uint8_t> out;
    out.reserve(m_utf8.size());
    for (char c : m_utf8) {
        out.push_back(static_cast<std::uint8_t>(c));
    }
    wipe();
    return out;
}

void SecretInputWidget::wipe() noexcept {
    const bool hadBytes = !m_utf8.empty();
    if (m_utf8.capacity() > 0u) {
        logos::sdk::secure_zero(m_utf8.data(), m_utf8.capacity());
    }
    m_utf8.clear();
    if (m_charLens.capacity() > 0u) {
        logos::sdk::secure_zero(m_charLens.data(), m_charLens.capacity());
    }
    m_charLens.clear();
    if (hadBytes) {
        update();
        emit secretChanged();
    }
}

QSize SecretInputWidget::sizeHint() const {
    const QFontMetrics fm(font());
    return QSize(260, qMax(30, fm.height() + 12));
}

QSize SecretInputWidget::minimumSizeHint() const {
    const QFontMetrics fm(font());
    return QSize(120, qMax(28, fm.height() + 10));
}

QVariant SecretInputWidget::inputMethodQuery(Qt::InputMethodQuery query) const {
    switch (query) {
        case Qt::ImHints:
            return static_cast<int>(Qt::ImhHiddenText | Qt::ImhSensitiveData |
                                    Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
        case Qt::ImCursorPosition:
        case Qt::ImAnchorPosition:
        case Qt::ImAbsolutePosition:
            return 0;
        case Qt::ImSurroundingText:
        case Qt::ImCurrentSelection:
            return QString();
        case Qt::ImCursorRectangle:
            return QRect(8, 4, 2, qMax(12, height() - 8));
        case Qt::ImEnabled:
            return isEnabled();
        default:
            return QWidget::inputMethodQuery(query);
    }
}

void SecretInputWidget::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRect r = rect().adjusted(1, 1, -1, -1);
    const QColor bg = palette().color(QPalette::Base);
    const QColor border = hasFocus() ? palette().color(QPalette::Highlight)
                                     : palette().color(QPalette::Mid);
    p.setBrush(bg);
    p.setPen(QPen(border, hasFocus() ? 2.0 : 1.0));
    p.drawRoundedRect(r, 4.0, 4.0);

    const int padX = 8;
    const QRect inner = r.adjusted(padX, 2, -padX, -2);
    p.setClipRect(inner);

    if (m_charLens.empty()) {
        if (!m_placeholder.isEmpty()) {
            p.setPen(palette().color(QPalette::PlaceholderText));
            p.drawText(inner, Qt::AlignVCenter | Qt::AlignLeft, m_placeholder);
        }
        if (hasFocus()) {
            const int cx = inner.left() + 1;
            p.setPen(palette().color(QPalette::Text));
            p.drawLine(cx, inner.top() + 4, cx, inner.bottom() - 4);
        }
        return;
    }

    // Paint masked bullets directly without constructing any QString of the secret.
    const int bulletR = 3;
    const int step = 10;
    const int totalW = static_cast<int>(m_charLens.size()) * step;
    int startX = inner.left() + bulletR + 1;
    if (totalW + 6 > inner.width()) {
        startX = inner.right() - totalW - 4;
    }
    const int cy = inner.center().y();

    p.setPen(Qt::NoPen);
    p.setBrush(palette().color(QPalette::Text));
    for (std::size_t i = 0; i < m_charLens.size(); ++i) {
        const int x = startX + static_cast<int>(i) * step;
        if (x + bulletR >= inner.left() && x - bulletR <= inner.right()) {
            p.drawEllipse(QPoint(x, cy), bulletR, bulletR);
        }
    }

    if (hasFocus()) {
        const int cx = qMin(inner.right() - 1, startX + static_cast<int>(m_charLens.size()) * step);
        p.setPen(palette().color(QPalette::Text));
        p.drawLine(cx, inner.top() + 4, cx, inner.bottom() - 4);
    }
}

bool SecretInputWidget::appendUtf8Text(const QString& text) {
    if (text.isEmpty()) return false;
    bool changed = false;
    bool hitLimit = false;
    const qsizetype n = text.size();
    for (qsizetype i = 0; i < n; ++i) {
        char32_t cp = text.at(i).unicode();
        if (QChar::isHighSurrogate(static_cast<char16_t>(cp)) && i + 1 < n &&
            QChar::isLowSurrogate(text.at(i + 1).unicode())) {
            cp = QChar::surrogateToUcs4(static_cast<char16_t>(cp), text.at(i + 1).unicode());
            ++i;
        } else if (QChar::isSurrogate(static_cast<char16_t>(cp))) {
            continue;  // drop lone surrogate
        }
        char buf[4] = {};
        const std::uint8_t len = encodeCodepointUtf8(cp, buf);
        if (len == 0u) continue;
        if (m_utf8.size() + len > m_maxBytes) {
            logos::sdk::secure_zero(buf, sizeof(buf));
            hitLimit = true;
            break;
        }
        for (std::uint8_t j = 0; j < len; ++j) {
            m_utf8.push_back(buf[j]);
        }
        m_charLens.push_back(len);
        logos::sdk::secure_zero(buf, sizeof(buf));
        changed = true;
    }
    if (changed) {
        update();
        emit secretChanged();
    }
    if (hitLimit) {
        emit byteLimitReached();
    }
    return changed;
}

void SecretInputWidget::backspaceOne() {
    if (m_charLens.empty()) return;
    const std::uint8_t len = m_charLens.back();
    m_charLens.pop_back();
    const std::size_t removeBytes = std::min<std::size_t>(len, m_utf8.size());
    const std::size_t newSize = m_utf8.size() - removeBytes;
    if (removeBytes > 0u) {
        logos::sdk::secure_zero(m_utf8.data() + newSize, removeBytes);
        m_utf8.resize(newSize);
    }
    update();
    emit secretChanged();
}

void SecretInputWidget::keyPressEvent(QKeyEvent* event) {
    if (!event) return;

    // Never allow copying, cutting, or undo/redo on a secret field.
    if (event->matches(QKeySequence::Copy) || event->matches(QKeySequence::Cut) ||
        event->matches(QKeySequence::Undo) || event->matches(QKeySequence::Redo)) {
        event->accept();
        return;
    }

    if (event->matches(QKeySequence::Paste)) {
        if (const QClipboard* cb = QApplication::clipboard()) {
            QString clip = cb->text();
            clip.remove(QLatin1Char('\r'));
            clip.remove(QLatin1Char('\n'));
            appendUtf8Text(clip);
            // Best-effort zero of our local QString buffer (Qt may still hold clipboard copy).
            if (!clip.isEmpty()) {
                logos::sdk::secure_zero(clip.data(), static_cast<std::size_t>(clip.size()) * sizeof(QChar));
                clip.clear();
            }
        }
        event->accept();
        return;
    }

    const int key = event->key();
    const Qt::KeyboardModifiers mods = event->modifiers();

    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        event->accept();
        emit returnPressed();
        return;
    }
    if (key == Qt::Key_Escape) {
        event->ignore();  // propagate to QDialog::reject()
        return;
    }
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        event->ignore();  // propagate to normal dialog focus traversal
        return;
    }
    if (key == Qt::Key_Backspace) {
        if ((mods & Qt::ControlModifier) != 0) {
            wipe();
        } else {
            backspaceOne();
        }
        event->accept();
        return;
    }
    if (key == Qt::Key_U && (mods & Qt::ControlModifier) != 0 && (mods & Qt::AltModifier) == 0) {
        wipe();
        event->accept();
        return;
    }

    // Ignore Ctrl/Meta command chords (except AltGr = Ctrl+Alt on Windows/X11 which carries text).
    const bool hasCmd = ((mods & Qt::ControlModifier) != 0 && (mods & Qt::AltModifier) == 0) ||
                        (mods & Qt::MetaModifier) != 0;
    if (!hasCmd && !event->text().isEmpty()) {
        appendUtf8Text(event->text());
        event->accept();
        return;
    }

    QWidget::keyPressEvent(event);
}

void SecretInputWidget::inputMethodEvent(QInputMethodEvent* event) {
    if (!event) return;
    if (!event->commitString().isEmpty()) {
        appendUtf8Text(event->commitString());
    }
    event->accept();
}

void SecretInputWidget::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    update();
}

void SecretInputWidget::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

}  // namespace logos::dialogs
