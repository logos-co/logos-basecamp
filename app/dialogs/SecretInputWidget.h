#pragma once
// SecretInputWidget.h: custom undo-free secret input `QWidget` (`B1-C2`, `CONSENT-PROMPT.md` §2.3).
//
// Normative compliance (`CONSENT-PROMPT.md` §2.3 l.107-112, `B1-C2`):
//   - Does NOT inherit `QLineEdit` (whose internal `QWidgetLineControl::m_history` retains typed
//     characters in undo history even across `clear()`).
//   - Sets dynamic Qt property `lcnSecretField = true` (`lcn::qt::kSecretFieldProperty`) so
//     `logos-qt-host`'s `LcnQt::guard_widgets` (`TrustedDialog.cpp`, `G1166`, `G1217`) isolates
//     `Qt.inputMethod` caret/anchor/position signals from any view in the process.
//   - Stores typed/pasted UTF-8 bytes directly in a pre-reserved `std::vector<char>` (zero undo
//     stack, zero QString shadow copy) and erases the entire capacity with `logos::sdk::secure_zero`
//     on Backspace, clear, submit, cancel, and destruction.
//   - Known toolkit limit (`CONSENT-PROMPT.md` §2.3 l.110-112): Qt delivers typed text via
//     transient `QKeyEvent::text()` / `QInputMethodEvent::commitString()` `QString` instances that
//     Qt frees without zeroing; this control erases everything it holds and does not claim more.

#include <QWidget>

#include <cstddef>
#include <cstdint>
#include <vector>

class QFocusEvent;
class QInputMethodEvent;
class QKeyEvent;
class QPaintEvent;

namespace logos::dialogs {

class SecretInputWidget final : public QWidget {
    Q_OBJECT

public:
    static constexpr std::size_t kDefaultMaxBytes = 1024u;

    explicit SecretInputWidget(QWidget* parent = nullptr);
    ~SecretInputWidget() override;

    SecretInputWidget(const SecretInputWidget&) = delete;
    SecretInputWidget& operator=(const SecretInputWidget&) = delete;

    void setMaxBytes(std::size_t maxBytes);
    std::size_t maxBytes() const noexcept { return m_maxBytes; }

    void setPlaceholderText(const QString& placeholder);
    QString placeholderText() const { return m_placeholder; }

    std::size_t byteLength() const noexcept { return m_utf8.size(); }
    std::size_t charCount() const noexcept { return m_charLens.size(); }
    bool isEmpty() const noexcept { return m_utf8.empty(); }

    // Constant-time-style byte equality comparison between two SecretInputWidgets without
    // allocating any temporary QString or QByteArray.
    bool equalsSecret(const SecretInputWidget& other) const noexcept;

    // Copies the current UTF-8 secret bytes into `out` and wipes this widget's buffer via
    // `logos::sdk::secure_zero`. Caller is responsible for wiping `out` after use.
    std::vector<std::uint8_t> takeSecret();

    // Erases the entire reserved buffer capacity via `logos::sdk::secure_zero` and resets state.
    void wipe() noexcept;

    // Test/accessibility inspection: raw buffer capacity (never exposes secret bytes).
    std::size_t bufferCapacity() const noexcept { return m_utf8.capacity(); }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

signals:
    void secretChanged();
    void returnPressed();
    void byteLimitReached();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    bool appendUtf8Text(const QString& text);
    void backspaceOne();

    std::size_t m_maxBytes = kDefaultMaxBytes;
    QString m_placeholder;
    std::vector<char> m_utf8;
    std::vector<std::uint8_t> m_charLens;
};

}  // namespace logos::dialogs
