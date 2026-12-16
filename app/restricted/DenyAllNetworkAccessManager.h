#pragma once

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QString>

#include <memory>

namespace QmlSandbox {
class RefusalBudget;
}

class QIODevice;

class DenyAllNetworkAccessManager : public QNetworkAccessManager {
public:
    explicit DenyAllNetworkAccessManager(QObject* parent = nullptr,
                                         const QString& pluginLabel = QString(),
                                         std::shared_ptr<QmlSandbox::RefusalBudget> budget = {});

protected:
    QNetworkReply* createRequest(Operation op,
                                 const QNetworkRequest& request,
                                 QIODevice* outgoingData = nullptr) override;

private:
    QString m_pluginLabel;
    std::shared_ptr<QmlSandbox::RefusalBudget> m_budget;
};
