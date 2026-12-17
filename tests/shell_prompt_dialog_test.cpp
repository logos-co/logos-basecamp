// srcdeps: views/ShellPromptDialog.cpp views/ShellViewHost.cpp views/HostControlFrames.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp
// libdeps: Qt6::GuiPrivate
//
// The shell-drawn sheet itself (QML surface design §3.9, S1; step 1), its real widgets offscreen:
// - the shell names the app; the view's title, text and labels show as plain text, markup letter for
//   letter;
// - `confirm` asks twice and OK stays off on a mismatch; a value over its field's size keeps OK off,
//   and one under its least size (Q4);
// - a field's name is held as a label is, and the text to kMaxTextLines lines (Q4);
// - the values leave as bytes and the line edits are emptied;
// - the platform hook (ShellFileDialogs::platform) opens it window-modal and hands the values over,
//   or nothing on a cancel.

#include "../app/views/PromptKeys.h"
#include "../app/views/ShellPromptDialog.h"
#include "../app/views/ShellViewHost.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QVBoxLayout>
#include <QtTest>

#include <functional>

namespace qv = logos::qt::view;
using logos::views::ShellFileDialogs;
using logos::views::ShellPromptDialog;

namespace {

qv::PromptRequest request()
{
    qv::PromptRequest r;
    r.title = QStringLiteral("<b>Unlock</b>");
    r.text = QStringLiteral("<a href=\"https://example.invalid\">click</a>\nsecond line");
    r.fields = {qv::PromptField{QStringLiteral("passphrase"), QStringLiteral("<i>Passphrase</i>"), true, 8},
                qv::PromptField{QStringLiteral("pin"), QStringLiteral("PIN"), false, 0}};
    return r;
}

QPushButton* okOf(QDialog* d) { return d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok); }

ShellPromptDialog* openSheet()
{
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* d = qobject_cast<ShellPromptDialog*>(w); d && d->isVisible()) return d;
    return nullptr;
}

}  // namespace

class ShellPromptDialogTest : public QObject {
    Q_OBJECT

private slots:
    void theSheetShowsTheViewsWordsAsPlainText()
    {
        ShellPromptDialog d(nullptr, QStringLiteral("delivery_demo"), request());
        auto* app = d.findChild<QLabel*>(QStringLiteral("app"));
        auto* title = d.findChild<QLabel*>(QStringLiteral("title"));
        auto* text = d.findChild<QLabel*>(QStringLiteral("text"));
        auto* label = d.findChild<QLabel*>(QStringLiteral("label.0"));
        QVERIFY(app && title && text && label);
        QVERIFY(app->text().contains(QStringLiteral("delivery_demo")));
        for (QLabel* l : {app, title, text, label}) {
            QCOMPARE(l->textFormat(), Qt::PlainText);
            QVERIFY(!l->openExternalLinks());
        }
        QCOMPARE(title->text(), QStringLiteral("<b>Unlock</b>"));
        QVERIFY(text->text().startsWith(QStringLiteral("<a href=")));
        QCOMPARE(label->text(), QStringLiteral("<i>Passphrase</i>"));
        QCOMPARE(d.findChild<QLineEdit*>(QStringLiteral("value.0"))->echoMode(), QLineEdit::Password);
        QVERIFY(d.findChild<QLineEdit*>(QStringLiteral("again.0")));
        QVERIFY(!d.findChild<QLineEdit*>(QStringLiteral("again.1")));
    }

    void theSheetRefusesAMismatchAndAnOversizedValue()
    {
        ShellPromptDialog d(nullptr, QStringLiteral("demo"), request());
        auto* value = d.findChild<QLineEdit*>(QStringLiteral("value.0"));
        auto* again = d.findChild<QLineEdit*>(QStringLiteral("again.0"));
        auto* pin = d.findChild<QLineEdit*>(QStringLiteral("value.1"));
        QVERIFY(okOf(&d)->isEnabled());  // both empty: equal, within size
        value->setText(QStringLiteral("abcd"));
        QVERIFY(!okOf(&d)->isEnabled());
        QVERIFY(!d.problem().isEmpty());
        again->setText(QStringLiteral("abcd"));
        QVERIFY(okOf(&d)->isEnabled());
        // The field declares 8 bytes: 9 are refused; 4 two-byte letters fit.
        value->setText(QStringLiteral("123456789"));
        again->setText(QStringLiteral("123456789"));
        QVERIFY(!okOf(&d)->isEnabled());
        value->setText(QStringLiteral("éééé"));
        again->setText(QStringLiteral("éééé"));
        QVERIFY(okOf(&d)->isEnabled());
        // No size declared: held to kMaxSecretBytes.
        pin->setText(QString(logos::views::kMaxSecretBytes + 1, QLatin1Char('1')));
        QVERIFY(!okOf(&d)->isEnabled());
        pin->setText(QStringLiteral("4321"));
        QVERIFY(okOf(&d)->isEnabled());

        const qv::SecretValues values = d.takeValues();
        QCOMPARE(values.size(), std::size_t{2});
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(values[0].data()), qsizetype(values[0].size())),
                 QStringLiteral("éééé").toUtf8());
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(values[1].data()), qsizetype(values[1].size())),
                 QByteArray("4321"));
        QVERIFY(value->text().isEmpty() && again->text().isEmpty() && pin->text().isEmpty());
    }

    // Q4 (Fable's step-1 review): a field declared `.size (8..64)` keeps OK off below 8 bytes, so a short
    // value is not sent only to come back INVALID_PARAMS. An empty field says nothing; a short one says
    // why. Bytes, not letters: four two-byte letters are 8. Planted control: a field with no least
    // takes an empty value.
    void theSheetKeepsOkOffBelowTheLeastSize()
    {
        qv::PromptRequest r;
        r.fields = {qv::PromptField{QStringLiteral("passphrase"), QStringLiteral("Passphrase"), false, 64, 8}};
        ShellPromptDialog d(nullptr, QStringLiteral("demo"), r);
        auto* value = d.findChild<QLineEdit*>(QStringLiteral("value.0"));
        QVERIFY(!okOf(&d)->isEnabled());
        QVERIFY(d.problem().isEmpty());
        value->setText(QStringLiteral("1234567"));
        QVERIFY(!okOf(&d)->isEnabled());
        QCOMPARE(d.problem(), QStringLiteral("A value needs at least 8 bytes."));
        value->setText(QStringLiteral("éééé"));
        QVERIFY(okOf(&d)->isEnabled());
        QVERIFY(d.problem().isEmpty());
        value->setText(QString(65, QLatin1Char('x')));
        QVERIFY(!okOf(&d)->isEnabled());

        r.fields[0].minBytes = 0;
        ShellPromptDialog none(nullptr, QStringLiteral("demo"), r);
        QVERIFY(okOf(&none)->isEnabled());
    }

    // recheck() counts a value's UTF-8 bytes without making them (ShellPromptDialog::utf8Size), and must
    // count what toUtf8() makes, which takeValues() hands on. A lone surrogate counts none: Qt 6.10.2's
    // toUtf8() drops it (its '?' goes through a copy of the pointer). The `bytes` column is what toUtf8()
    // made then, so a Qt that changes it turns this red.
    void utf8SizeCountsWhatToUtf8Makes_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<qsizetype>("bytes");
        const auto units = [](std::initializer_list<char16_t> u) {
            return QString(reinterpret_cast<const QChar*>(u.begin()), qsizetype(u.size()));
        };
        QTest::newRow("empty") << QString() << qsizetype(0);
        QTest::newRow("ASCII") << QStringLiteral("abc") << qsizetype(3);
        QTest::newRow("each width's ends") << units({0x0, 0x7f, 0x80, 0x7ff, 0x800, 0xffff}) << qsizetype(12);
        QTest::newRow("a surrogate pair") << QStringLiteral("a\U0001F600") << qsizetype(5);
        QTest::newRow("a lone high surrogate") << units({u'a', 0xd800, u'b'}) << qsizetype(2);
        QTest::newRow("a lone low surrogate") << units({0xdc00, u'b'}) << qsizetype(1);
        QTest::newRow("a high surrogate at the end") << units({u'a', 0xd800}) << qsizetype(1);
        QTest::newRow("two highs, then a low") << units({0xd800, 0xd800, 0xdc00}) << qsizetype(4);
        QTest::newRow("a low, then a pair") << units({0xdc00, 0xdbff, 0xdfff}) << qsizetype(4);
    }

    void utf8SizeCountsWhatToUtf8Makes()
    {
        QFETCH(QString, text);
        QFETCH(qsizetype, bytes);
        QCOMPARE(text.toUtf8().size(), bytes);
        QCOMPARE(ShellPromptDialog::utf8Size(text), bytes);
    }

    // The same, on 20,000 strings of random UTF-16 units, surrogates often, from a fixed seed.
    void utf8SizeCountsWhatToUtf8MakesOnRandomText()
    {
        QRandomGenerator random(20261216);
        for (int n = 0; n < 20000; ++n) {
            QString text(random.bounded(0, 24), Qt::Uninitialized);
            for (QChar& c : text) {
                const quint32 pick = random.bounded(6u);
                c = QChar(char16_t(pick == 0   ? random.bounded(0x80u)
                                   : pick == 1 ? 0x80 + random.bounded(0x780u)
                                   : pick == 2 ? 0x800 + random.bounded(0xd000u)
                                   : pick == 3 ? 0xe000 + random.bounded(0x2000u)
                                               : 0xd800 + random.bounded(0x800u)));
            }
            QVERIFY2(ShellPromptDialog::utf8Size(text) == text.toUtf8().size(),
                     qPrintable(QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(text.utf16()),
                                                               text.size() * 2).toHex())));
        }
    }

    // The keys a prompt keeps from every shortcut (PromptKeys.h, Fable's stack review §7): every key,
    // except on macOS the menu bar's question (no text, Cmd or Ctrl held) and elsewhere Alt with the
    // letter of one of the prompt's own buttons that can take it. Each event carries the text a real key
    // press has, since the rule reads it.
    void aPromptKeepsEveryKeyButOne_data()
    {
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("modifiers");
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("kept");
        const auto row = [](const char* name, int key, Qt::KeyboardModifiers m, const QString& text, bool kept) {
            QTest::newRow(name) << key << int(m) << text << kept;
        };
        row("Return", Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"), true);
        row("Enter", Qt::Key_Enter, Qt::KeypadModifier, QStringLiteral("\r"), true);
        row("Esc", Qt::Key_Escape, Qt::NoModifier, QStringLiteral("\x1b"), true);
        row("Tab", Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"), true);
        row("Shift+Tab", Qt::Key_Backtab, Qt::ShiftModifier, QString(), true);
        row("a letter", Qt::Key_K, Qt::NoModifier, QStringLiteral("k"), true);
        row("a capital", Qt::Key_K, Qt::ShiftModifier, QStringLiteral("K"), true);
        row("a character outside the BMP", Qt::Key_unknown, Qt::NoModifier, QStringLiteral("\U0001F600"), true);
        row("Up, no text", Qt::Key_Up, Qt::NoModifier, QString(), true);
        row("F2, no text", Qt::Key_F2, Qt::NoModifier, QString(), true);
#ifdef Q_OS_MACOS
        row("Option+A types å", Qt::Key_A, Qt::AltModifier, QStringLiteral("å"), true);
        row("Option+E, a dead key, no text", Qt::Key_E, Qt::AltModifier, QString(), true);
        row("Option+G, a letter of the prompt's button", Qt::Key_G, Qt::AltModifier, QStringLiteral("©"), true);
        row("Cmd+J typed", Qt::Key_J, Qt::ControlModifier, QStringLiteral("j"), true);
        row("Cmd+. typed", Qt::Key_Period, Qt::ControlModifier, QStringLiteral("."), true);
        row("Ctrl+A typed", Qt::Key_A, Qt::MetaModifier, QStringLiteral("\x01"), true);
        row("Cmd+Q, the menu's question", Qt::Key_Q, Qt::ControlModifier, QString(), false);
        row("Cmd+M, the menu's question", Qt::Key_M, Qt::ControlModifier, QString(), false);
        row("Cmd+Option+Q, the menu's question", Qt::Key_Q, Qt::ControlModifier | Qt::AltModifier, QString(), false);
        row("Ctrl+A, the menu's question", Qt::Key_A, Qt::MetaModifier, QString(), false);
#else
        row("AltGr+Q types @ (Ctrl+Alt on Windows)", Qt::Key_Q, Qt::ControlModifier | Qt::AltModifier, QStringLiteral("@"), true);
        row("Ctrl+Q", Qt::Key_Q, Qt::ControlModifier, QStringLiteral("\x11"), true);
        row("Ctrl+Return", Qt::Key_Return, Qt::ControlModifier, QStringLiteral("\r"), true);
        row("Super+A", Qt::Key_A, Qt::MetaModifier, QStringLiteral("a"), true);
        row("Alt+K, no button's letter", Qt::Key_K, Qt::AltModifier, QStringLiteral("k"), true);
        row("Shift+Alt+G", Qt::Key_G, Qt::ShiftModifier | Qt::AltModifier, QStringLiteral("G"), true);
        row("Alt+H, a hidden button's letter", Qt::Key_H, Qt::AltModifier, QStringLiteral("h"), true);
        row("Alt+O, a disabled button's letter", Qt::Key_O, Qt::AltModifier, QStringLiteral("o"), true);
        row("Alt+G, the prompt's button's letter", Qt::Key_G, Qt::AltModifier, QStringLiteral("g"), false);
#endif
    }

    void aPromptKeepsEveryKeyButOne()
    {
        QFETCH(int, key);
        QFETCH(int, modifiers);
        QFETCH(QString, text);
        QFETCH(bool, kept);
        QDialog dialog;
        auto* layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QPushButton(QStringLiteral("&Go"), &dialog));
        auto* hidden = new QPushButton(QStringLiteral("&Hidden"), &dialog);
        layout->addWidget(hidden);
        hidden->hide();
        auto* off = new QPushButton(QStringLiteral("&Off"), &dialog);
        layout->addWidget(off);
        off->setEnabled(false);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QKeyEvent e(QEvent::ShortcutOverride, key, Qt::KeyboardModifiers(modifiers), text);
        QCOMPARE(logos::views::promptKeepsKey(&dialog, &e), kept);
    }

    // Q4: the request's own rules, checked by the shell whatever the view host says. With no label the
    // sheet shows the field's name, so it is held as a label is; the text to kMaxTextLines lines; a
    // least size the field cannot hold is refused. Planted controls: the limits themselves pass.
    void theRequestHoldsNamesLinesAndSizes()
    {
        const auto why = [](const std::function<void(qv::PromptRequest&)>& change) {
            qv::PromptRequest r;
            r.fields = {qv::PromptField{QStringLiteral("passphrase"), QString(), false, 64, 8}};
            change(r);
            return ShellPromptDialog::checkRequest(r);
        };
        QCOMPARE(why([](qv::PromptRequest&) {}), QString());
        QCOMPARE(why([](qv::PromptRequest& r) { r.fields[0].field = QString(64, QLatin1Char('n')); }), QString());
        QCOMPARE(why([](qv::PromptRequest& r) { r.fields[0].field = QString(65, QLatin1Char('n')); }),
                 QStringLiteral("a field's name is over 64 bytes"));
        QCOMPARE(why([](qv::PromptRequest& r) { r.fields[0].field = QStringLiteral("pass\nphrase"); }),
                 QStringLiteral("a field's name holds a control character"));
        const int lines = ShellPromptDialog::kMaxTextLines;
        QCOMPARE(why([&](qv::PromptRequest& r) { r.text = QString(lines - 1, QLatin1Char('\n')); }), QString());
        QCOMPARE(why([&](qv::PromptRequest& r) { r.text = QString(lines, QLatin1Char('\n')); }),
                 QStringLiteral("the text is over %1 lines").arg(lines));
        QCOMPARE(why([](qv::PromptRequest& r) { r.fields[0].minBytes = 64; }), QString());
        QCOMPARE(why([](qv::PromptRequest& r) { r.fields[0].minBytes = 65; }),
                 QStringLiteral("a prompt field's least size is over what it may hold"));
        QCOMPARE(why([](qv::PromptRequest& r) {
                     r.fields[0].maxBytes = 0;
                     r.fields[0].minBytes = logos::views::kMaxSecretBytes + 1;
                 }),
                 QStringLiteral("a prompt field's least size is over what it may hold"));
    }

    void thePlatformHookHandsOverTheValuesOrNothing()
    {
        const ShellFileDialogs dialogs = ShellFileDialogs::platform();
        QWidget window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        std::optional<QByteArray> got;
        bool called = false;
        dialogs.prompt(&window, QStringLiteral("demo"), request(), [&](qv::SecretValues* v) {
            called = true;
            if (v) got = QByteArray(reinterpret_cast<const char*>(v->at(1).data()), qsizetype(v->at(1).size()));
        });
        ShellPromptDialog* sheet = nullptr;
        QTRY_VERIFY((sheet = openSheet()));
        QCOMPARE(sheet->windowModality(), Qt::WindowModal);
        QCOMPARE(sheet->parentWidget(), &window);
        sheet->findChild<QLineEdit*>(QStringLiteral("value.0"))->setText(QStringLiteral("pw"));
        sheet->findChild<QLineEdit*>(QStringLiteral("again.0"))->setText(QStringLiteral("pw"));
        sheet->findChild<QLineEdit*>(QStringLiteral("value.1"))->setText(QStringLiteral("9999"));
        okOf(sheet)->click();
        QTRY_VERIFY(called);
        QCOMPARE(got, std::optional<QByteArray>(QByteArray("9999")));

        called = false;
        got.reset();
        dialogs.prompt(&window, QStringLiteral("demo"), request(), [&](qv::SecretValues* v) {
            called = true;
            QVERIFY(!v);
        });
        QTRY_VERIFY((sheet = openSheet()));
        sheet->reject();
        QTRY_VERIFY(called);
        QVERIFY(!got);

        // Q5: the host closes the sheet with what the hook returned; it answers as a cancel, once, and
        // closing it again does nothing.
        int answers = 0;
        const ShellFileDialogs::Close close = dialogs.prompt(&window, QStringLiteral("demo"), request(),
                                                             [&](qv::SecretValues* v) {
                                                                 ++answers;
                                                                 QVERIFY(!v);
                                                             });
        QTRY_VERIFY((sheet = openSheet()));
        QVERIFY(close);
        sheet->findChild<QLineEdit*>(QStringLiteral("value.0"))->setText(QStringLiteral("typed, not sent"));
        close();
        QCOMPARE(answers, 1);
        QTRY_VERIFY(!openSheet());
        close();
        QCOMPARE(answers, 1);
    }
};

QTEST_MAIN(ShellPromptDialogTest)
#include "shell_prompt_dialog_test.moc"
