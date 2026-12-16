#pragma once

#include <QNetworkAccessManager>
#include <QQmlNetworkAccessManagerFactory>
#include <QString>

#include <memory>

namespace QmlSandbox {
class RefusalBudget;
}

class DenyAllNAMFactory : public QQmlNetworkAccessManagerFactory {
public:
    // `budget`: the engine's, shared with its URL interceptor (SandboxLogging.h); none: every refusal logged.
    explicit DenyAllNAMFactory(const QString& pluginLabel = QString(),
                               std::shared_ptr<QmlSandbox::RefusalBudget> budget = {});

    QNetworkAccessManager* create(QObject* parent) override;

private:
    QString m_pluginLabel;
    std::shared_ptr<QmlSandbox::RefusalBudget> m_budget;
};
