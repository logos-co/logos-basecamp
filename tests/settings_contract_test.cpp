// srcdeps: SettingsService.cpp ModuleInstanceModel.cpp
//
// contracts/basecamp_api_settings.lidl and SettingsService say the same thing
// (contract_check.h).

#include "SettingsService.h"
#include "contract_check.h"

class SettingsContractTest : public QObject {
    Q_OBJECT

private slots:
    void serviceAndContractMatch()
    {
        contract_check::compare(QStringLiteral("contracts/basecamp_api_settings.lidl"),
                                SettingsService::staticMetaObject);
    }
};

QTEST_GUILESS_MAIN(SettingsContractTest)
#include "settings_contract_test.moc"
