#pragma once

#include <QSet>
#include <QString>

// An app whose view is there though nobody has asked for it in this window [G1517].
struct CameByItself {
    QString view;        // its instance
    QSet<QString> ran;   // the modules and instances that ran when it came, or that somebody wanted to run
};
