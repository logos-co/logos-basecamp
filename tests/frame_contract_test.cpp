// srcdeps: FrameService.cpp OpenAppsStore.cpp
//
// contracts/basecamp_api_frame.lidl and FrameService say the same thing
// (contract_check.h).

#include "FrameService.h"
#include "contract_check.h"

class FrameContractTest : public QObject {
    Q_OBJECT

private slots:
    void serviceAndContractMatch()
    {
        contract_check::compare(QStringLiteral("contracts/basecamp_api_frame.lidl"),
                                FrameService::staticMetaObject);
    }
};

QTEST_GUILESS_MAIN(FrameContractTest)
#include "frame_contract_test.moc"
