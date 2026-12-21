// srcdeps: HomeService.cpp AppsFilterProxy.cpp
//
// contracts/basecamp_api_home.lidl and HomeService say the same thing
// (contract_check.h).

#include "HomeService.h"
#include "contract_check.h"

class HomeContractTest : public QObject {
    Q_OBJECT

private slots:
    void serviceAndContractMatch()
    {
        contract_check::compare(QStringLiteral("contracts/basecamp_api_home.lidl"),
                                HomeService::staticMetaObject);
    }
};

QTEST_GUILESS_MAIN(HomeContractTest)
#include "home_contract_test.moc"
