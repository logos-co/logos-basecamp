// srcdeps: links/LinkFetch.cpp
//
// LinkFetch, the https read behind a link's install (#626), against a local
// TLS server: a total deadline however slowly the bytes come (a transfer
// timeout restarts with every byte), the size cap as the bytes arrive and of
// what arrives (nothing is unpacked), an HTTP error as a code, and an abort
// that answers nothing.

#include "links/LinkFetch.h"

#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTest>
#include <QTimer>

#include <memory>

namespace {

// A throwaway self-signed certificate for 127.0.0.1, for this test only.
const char kCert[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIBjzCCATagAwIBAgIUPwPrfRRV6n7ZVUTMKfWt35EfsMIwCgYIKoZIzj0EAwIw\n"
    "FDESMBAGA1UEAwwJMTI3LjAuMC4xMCAXDTI2MTIyMzExNTU1NloYDzIxMjYxMTI5\n"
    "MTE1NTU2WjAUMRIwEAYDVQQDDAkxMjcuMC4wLjEwWTATBgcqhkjOPQIBBggqhkjO\n"
    "PQMBBwNCAART8p5jp1vKvLl/aOc6q2UGhxfmX8lLuwvAPkE2k4YgoKahLF7Brwcv\n"
    "amc/r+sHK7v6aZL/t8X2ohmrDWn462cco2QwYjAdBgNVHQ4EFgQUX1wGfcgVGook\n"
    "IFKqika0CBdGW9YwHwYDVR0jBBgwFoAUX1wGfcgVGookIFKqika0CBdGW9YwDwYD\n"
    "VR0TAQH/BAUwAwEB/zAPBgNVHREECDAGhwR/AAABMAoGCCqGSM49BAMCA0cAMEQC\n"
    "ICltQmGaJWcqDHk4EXSEFAXZ+8o3dncm1tDitiy3BxbQAiA9DXVQ0NJ8CkiQIUUT\n"
    "NyQSq9pRzEWnYq1H7GSkSeuzhQ==\n"
    "-----END CERTIFICATE-----\n";
const char kKey[] =
    "-----BEGIN PRIVATE KEY-----\n"
    "MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgs1VWu6PK4vV+bTYp\n"
    "oZfFHNZatrRUtGWAy9CVTx4Qx0ehRANCAART8p5jp1vKvLl/aOc6q2UGhxfmX8lL\n"
    "uwvAPkE2k4YgoKahLF7Brwcvamc/r+sHK7v6aZL/t8X2ohmrDWn462cc\n"
    "-----END PRIVATE KEY-----\n";

// Answers every request with `head`, then sends `body` one byte per `everyMs`.
class SlowServer : public QSslServer {
public:
    SlowServer(QByteArray head, QByteArray body, int everyMs)
        : m_head(std::move(head)), m_body(std::move(body)), m_everyMs(everyMs)
    {
        QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
        ssl.setLocalCertificate(QSslCertificate(QByteArray(kCert)));
        ssl.setPrivateKey(QSslKey(QByteArray(kKey), QSsl::Ec));
        setSslConfiguration(ssl);
        connect(this, &QTcpServer::pendingConnectionAvailable, this, [this] {
            auto* socket = qobject_cast<QSslSocket*>(nextPendingConnection());
            if (!socket) return;
            connect(socket, &QSslSocket::readyRead, socket, [this, socket] {
                m_request += socket->readAll();
                if (socket->property("answered").toBool()) return;
                socket->setProperty("answered", true);
                socket->write(m_head);
                auto* drip = new QTimer(socket);
                auto sent = std::make_shared<int>(0);
                connect(drip, &QTimer::timeout, socket, [this, socket, drip, sent] {
                    if (*sent >= m_body.size()) { drip->stop(); socket->disconnectFromHost(); return; }
                    socket->write(m_body.mid((*sent)++, 1));
                });
                drip->start(m_everyMs);
            });
        });
        listen(QHostAddress::LocalHost, 0);
    }
    // What was asked, headers included.
    QByteArray request() const { return m_request; }
    QUrl url() const { return QUrl(QStringLiteral("https://127.0.0.1:%1/index.json").arg(serverPort())); }

private:
    QByteArray m_head, m_body, m_request;
    int m_everyMs;
};

QByteArray okHead(qint64 length)
{
    return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
           + QByteArray::number(length) + "\r\nConnection: close\r\n\r\n";
}

struct Answer {
    int count = 0;
    bool ok = false;
    QByteArray body;
    QString reason, detail;
    LinkFetch::Done done()
    {
        return [this](bool o, const QByteArray& b, const QString& r, const QString& d) {
            ++count; ok = o; body = b; reason = r; detail = d;
        };
    }
};

} // namespace

class TestLinkFetch : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void readsABody();
    void aTrickleEndsAtTheDeadline();
    void tooLargeIsRefusedAsItArrives();
    void packedBytesAreNotUnpacked();
    void anHttpErrorIsACode();
    void onlyHttps();
    void anAbortAnswersNothing();
};

void TestLinkFetch::initTestCase()
{
    if (!QSslSocket::supportsSsl()) QSKIP("No TLS backend in this Qt");
    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    ssl.addCaCertificate(QSslCertificate(QByteArray(kCert)));
    QSslConfiguration::setDefaultConfiguration(ssl);
}

void TestLinkFetch::readsABody()
{
    SlowServer server(okHead(4), "{\"a\"", 1);
    QNetworkAccessManager network;
    Answer a;
    LinkFetch::get(&network, server.url(), 1024, 5000, a.done());
    QTRY_COMPARE_WITH_TIMEOUT(a.count, 1, 5000);
    QVERIFY2(a.ok, qPrintable(a.reason + QLatin1Char(' ') + a.detail));
    QCOMPARE(a.body, QByteArray("{\"a\""));
}

void TestLinkFetch::aTrickleEndsAtTheDeadline()
{
    // One byte every 50 ms of a 1000-byte body: a per-byte timeout of 600 ms
    // would never fire, and the read would take 50 s.
    SlowServer server(okHead(1000), QByteArray(1000, 'x'), 50);
    QNetworkAccessManager network;
    Answer a;
    QElapsedTimer clock;
    clock.start();
    LinkFetch::get(&network, server.url(), 4096, 600, a.done());
    QTRY_COMPARE_WITH_TIMEOUT(a.count, 1, 5000);
    QVERIFY(!a.ok);
    QCOMPARE(a.reason, QStringLiteral("timeout"));
    QVERIFY2(clock.elapsed() < 3000, qPrintable(QString::number(clock.elapsed())));
    QTest::qWait(200);
    QCOMPARE(a.count, 1);
}

void TestLinkFetch::tooLargeIsRefusedAsItArrives()
{
    SlowServer server(okHead(1 << 20), QByteArray(1 << 20, 'x'), 1);
    QNetworkAccessManager network;
    Answer a;
    LinkFetch::get(&network, server.url(), 1024, 5000, a.done());
    QTRY_COMPARE_WITH_TIMEOUT(a.count, 1, 5000);
    QVERIFY(!a.ok);
    QCOMPARE(a.reason, QStringLiteral("too_large"));
}

// The bound counts the bytes that arrive. A packed body would unpack to far
// more (this one, 96 bytes, to 64 KiB) before anything could check it, so none
// is asked for, and one sent anyway stays as it came.
void TestLinkFetch::packedBytesAreNotUnpacked()
{
    // gzip of 64 KiB of zeros.
    const QByteArray packed = QByteArray::fromHex(
        "1f8b0800000000000203edc101010000008090feafee080a00000000000000000000000000000000"
        "00000000000000000000000000000000000000000000000000000000000000000000000000000000"
        "000000000000006aeb8e97d700000100");
    SlowServer server("HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: "
                          + QByteArray::number(packed.size()) + "\r\nConnection: close\r\n\r\n",
                      packed, 1);
    QNetworkAccessManager network;
    Answer a;
    LinkFetch::get(&network, server.url(), 1 << 20, 5000, a.done());
    QTRY_COMPARE_WITH_TIMEOUT(a.count, 1, 5000);
    QVERIFY2(server.request().toLower().contains("\r\naccept-encoding: identity\r\n"),
             server.request().constData());
    QVERIFY2(a.ok, qPrintable(a.reason + QLatin1Char(' ') + a.detail));
    QCOMPARE(a.body.size(), packed.size());
}

void TestLinkFetch::anHttpErrorIsACode()
{
    SlowServer server("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", {}, 1);
    QNetworkAccessManager network;
    Answer a;
    LinkFetch::get(&network, server.url(), 1024, 5000, a.done());
    QTRY_COMPARE_WITH_TIMEOUT(a.count, 1, 5000);
    QVERIFY(!a.ok);
    QCOMPARE(a.reason, QStringLiteral("http"));
    QCOMPARE(a.detail, QStringLiteral("404"));
}

void TestLinkFetch::onlyHttps()
{
    QNetworkAccessManager network;
    Answer a;
    LinkFetch::get(&network, QUrl(QStringLiteral("http://127.0.0.1:1/index.json")), 1024, 5000, a.done());
    QCOMPARE(a.count, 1);
    QCOMPARE(a.reason, QStringLiteral("not_https"));
}

void TestLinkFetch::anAbortAnswersNothing()
{
    SlowServer server(okHead(1000), QByteArray(1000, 'x'), 50);
    QNetworkAccessManager network;
    Answer a;
    const LinkFetch::Abort abort = LinkFetch::get(&network, server.url(), 4096, 600, a.done());
    QTest::qWait(100);
    abort();
    QTest::qWait(1000);   // past the deadline too
    QCOMPARE(a.count, 0);
    abort();              // twice is harmless
}

QTEST_GUILESS_MAIN(TestLinkFetch)
#include "link_fetch_test.moc"
