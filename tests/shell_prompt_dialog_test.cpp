// srcdeps: views/ShellPromptDialog.cpp views/ShellViewHost.cpp views/HostControlFrames.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp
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

#include "../app/views/ShellPromptDialog.h"
#include "../app/views/ShellViewHost.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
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
