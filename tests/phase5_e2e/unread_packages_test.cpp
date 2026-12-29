// The installed packages while the Package Manager does not answer (PackageCoordinator, as the shell module builds it): an
// answer that failed is not "nothing is installed". What was known stays, and it is asked again until there is an answer.
// logosd and lcn_call are played.
#include "../support/PlayedLogosd.h"

#include "AppsModel.h"
#include "CoreModuleManager.h"
#include "PackageCoordinator.h"
#include "UIPluginManager.h"
#include "lcn/LcnCallClient.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <poll.h>

#include <memory>

namespace {

using played::Entry;
using played::field;
using played::Value;

// Answers `package list` and `call … list_packages` once it `works`, and says before that that the provider is not there.
class PlayedLcnCall {
public:
    explicit PlayedLcnCall(const QString& path) {
        m_listen = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        const QByteArray p = QFile::encodeName(path);
        Q_ASSERT(m_listen >= 0 && std::size_t(p.size()) < sizeof(addr.sun_path));
        std::memcpy(addr.sun_path, p.constData(), std::size_t(p.size()));
        const bool listens = ::bind(m_listen, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
                             ::chmod(p.constData(), 0600) == 0 && ::listen(m_listen, 8) == 0;
        if (!listens) qFatal("lcn_call cannot be played");
        m_thread = std::thread([this]() {
            while (!m_ends) {
                pollfd ready{m_listen, POLLIN, 0};
                if (::poll(&ready, 1, 20) <= 0) continue;
                const int c = ::accept(m_listen, nullptr, nullptr);
                if (c < 0) return;
                serve(c);
                ::close(c);
            }
        });
    }
    ~PlayedLcnCall() {
        m_ends = true;
        m_thread.join();
        ::close(m_listen);
    }

    std::atomic<bool> works{false};
    std::atomic<int> lists{0}, catalogs{0};

private:
    static bool readAll(int fd, std::uint8_t* to, std::size_t n) {
        while (n > 0u) {
            const ssize_t got = ::read(fd, to, n);
            if (got <= 0) return false;
            to += got;
            n -= std::size_t(got);
        }
        return true;
    }
    static void reply(int fd, Value outcome) {
        const auto frame = logos::lcn::encodeFramedMessage(logos::sdk::cbor::encode(
            Value::map({field("outcome", std::move(outcome)), field("protocol", Value::text(logos::lcn::kCliProtocol))})));
        (void)!::write(fd, frame.data(), frame.size());
    }
    void serve(int c) {
        std::uint8_t head[4]{};
        iovec one{head, 1};   // the two pipes come with the first byte
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 8)]{};
        msghdr msg{};
        msg.msg_iov = &one;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        if (::recvmsg(c, &msg, 0) != 1) return;
        std::vector<int> fds;
        for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
            if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS) continue;
            fds.resize((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            std::memcpy(fds.data(), CMSG_DATA(cm), fds.size() * sizeof(int));
        }
        if (readAll(c, head + 1, 3)) {
            std::vector<std::uint8_t> body(logos::lcn::decodeFrameLength(head).value_or(0));
            if (readAll(c, body.data(), body.size())) {
                const auto message = logos::sdk::cbor::decode(body);
                const bool list = message->find("command")->find("op")->text_view() == "package";
                ++(list ? lists : catalogs);
                const bool now = works;
                reply(c, Value::map({field("status", Value::text("accepted"))}));
                const QByteArray said = now ? QByteArray(R"({"result":{"packages":[{"name":"kept_app","installType":"user","version":"1.0.0"}]}})")
                                            : QByteArray(R"({"code":"PROVIDER_UNAVAILABLE","message":"no provider answers"})");
                if (!fds.empty()) (void)!::write(fds.front(), said.constData(), std::size_t(said.size()));
                for (int& fd : fds) ::close(std::exchange(fd, -1));
                reply(c, Value::map({field("exit", Value::uint(now ? 0u : 4u)), field("status", Value::text("done"))}));
            }
        }
        for (const int fd : fds)
            if (fd >= 0) ::close(fd);
    }

    int m_listen = -1;
    std::atomic<bool> m_ends{false};
    std::thread m_thread;
};

const QString kApp = QStringLiteral("kept_app");

}  // namespace

class UnreadPackagesTest : public QObject {
    Q_OBJECT

    struct Shell {
        QTemporaryDir dir{QDir::tempPath() + QStringLiteral("/up-XXXXXX")};
        std::unique_ptr<played::Logosd> logosd;
        std::unique_ptr<PlayedLcnCall> lcnCall;
        std::unique_ptr<logos::lcn::LcnCoreRuntime> core;
        std::unique_ptr<CoreModuleManager> modules;
        std::unique_ptr<UIPluginManager> plugins;
        AppsModel apps;
        std::unique_ptr<PackageCoordinator> packages;

        explicit Shell(bool packageManager = true) {
            played::makeSession(dir.path(), packageManager);
            logosd = std::make_unique<played::Logosd>(dir.path() + QStringLiteral("/run/logosctl.sock"));
            lcnCall = std::make_unique<PlayedLcnCall>(dir.path() + QStringLiteral("/run/lcn_call.sock"));
            logos::lcn::NodeConnectionConfig c;
            c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
            c.sessionDir = dir.path();
            core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(c));
            core->start();
            modules = std::make_unique<CoreModuleManager>(core.get());
            plugins = std::make_unique<UIPluginManager>(modules.get());
            packages = std::make_unique<PackageCoordinator>(modules.get(), plugins.get(), &apps);
        }
        ~Shell() {
            packages.reset();
            plugins.reset();
            modules.reset();
            logos::lcn::workers::waitAll(10000);
        }
    };

private slots:
    void initTestCase() {
        static QTemporaryDir user;
        qputenv("LOGOS_USER_DIR", user.path().toUtf8());
    }

    void aFailedReadIsAskedAgain() {
        Shell s;
        QVERIFY(s.core->hasAnswered());
        QSignalSpy ready(s.packages.get(), &PackageCoordinator::dependencyDataReadyChanged);
        QSignalSpy read(s.packages.get(), &PackageCoordinator::installedPackagesRead);
        QSignalSpy unknown(s.packages.get(), &PackageCoordinator::installedUnknownChanged);
        s.packages->refresh();
        // Nothing says that there are no apps.
        QVERIFY(s.packages->installedUnknown() && !s.packages->dependencyDataReady());
        QCOMPARE(unknown.count(), 1);
        QCOMPARE(ready.count() + read.count(), 0);

        // Nobody refreshes: it asks by itself, more than once.
        QTRY_VERIFY_WITH_TIMEOUT(s.lcnCall->lists >= 3, 20000);
        QVERIFY(s.packages->installedUnknown());
        s.lcnCall->works = true;
        QTRY_VERIFY_WITH_TIMEOUT(s.packages->dependencyDataReady(), 20000);
        QVERIFY(!s.packages->installedUnknown());
        QCOMPARE(s.packages->installType(kApp), QStringLiteral("user"));
        QCOMPARE(read.count(), 1);
        QCOMPARE(unknown.count(), 2);

        // And then no more.
        const int asked = s.lcnCall->lists;
        QTest::qWait(3000);
        QCOMPARE(s.lcnCall->lists.load(), asked);

        // A later read that fails takes nothing away.
        s.lcnCall->works = false;
        s.packages->refresh();
        QCOMPARE(s.packages->installType(kApp), QStringLiteral("user"));
        QVERIFY(!s.packages->installedUnknown() && s.packages->dependencyDataReady());
        QCOMPARE(read.count(), 1);
        s.lcnCall->works = true;
        QTRY_COMPARE_WITH_TIMEOUT(read.count(), 2, 20000);
    }

    void aNodeWithoutAPackageManagerHasNoPackages() {
        Shell s(/*packageManager=*/false);
        s.packages->refresh();
        QVERIFY(!s.packages->installedUnknown() && s.packages->dependencyDataReady());
        QTest::qWait(3000);
        QCOMPARE(s.lcnCall->lists.load(), 1);
    }

    void aCatalogueThatCouldNotBeReadIsReadAtTheNextNeed() {
        Shell s;
        int went = 0;
        s.packages->whenCatalogLoaded([&] { ++went; });
        QCOMPARE(went, 1);   // who waits goes on without it
        QVERIFY(!s.packages->catalogFetched());
        s.lcnCall->works = true;
        s.packages->whenCatalogLoaded([&] { ++went; });
        QCOMPARE(went, 2);
        QVERIFY(s.packages->catalogFetched());
        s.packages->requestCatalog();
        QCOMPARE(s.lcnCall->catalogs.load(), 2);
    }
};

QTEST_MAIN(UnreadPackagesTest)
#include "unread_packages_test.moc"
