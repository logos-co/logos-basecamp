// srcdeps: LegacyFrame.cpp ShellFrame.cpp WorkspaceArea.cpp ShellDevQml.cpp ShellPicture.cpp
// libdeps: Logos::DesignSystem
//
// Legacy's frame on its own, against a fake host. Its QML (the sidebar, the
// Welcome tab) isn't in unit tests and loads nothing here.

#include "DefaultApps.h"
#include "LegacyFrame.h"
#include "fake_shell_host.h"

#include <QtTest/QtTest>

namespace {

QString sectionApp(int section)
{
    const auto* app = logos::defaultapps::appInSection(section);
    return app ? app->app : QString();
}

} // namespace

class LegacyFrameTest : public QObject {
    Q_OBJECT

private slots:
    // A section's app keeps its page, so its stopped panel offers Reopen
    // only. Where the host doesn't offer the section (standalone mode) the app
    // is a dock like any other, and can be closed.
    void onlyAnOfferedSectionKeepsItsAppOpen()
    {
        const QString packages = sectionApp(ShellSection::PackageManager);
        QVERIFY(!packages.isEmpty());

        FakeShellHost desktop;
        LegacyFrame full({&desktop, new QWidget, nullptr});
        QVERIFY(full.keepsOpen(packages));
        QVERIFY(!full.keepsOpen(QStringLiteral("chat_ui")));

        FakeShellHost standalone;
        standalone.backend.setProperty("availableSections",
            QVariantList{int(ShellSection::Workspace), int(ShellSection::Settings)});
        LegacyFrame docked({&standalone, new QWidget, nullptr});
        QVERIFY(!docked.keepsOpen(packages));
    }
};

QTEST_MAIN(LegacyFrameTest)
#include "legacy_frame_test.moc"
