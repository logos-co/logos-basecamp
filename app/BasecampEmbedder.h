#pragma once
// The names Basecamp gives logos-qt-host's guard library (lcn/qt/Embedder.h) [G1161]: its name in the
// library's messages, the category of the sandbox's own lines and the category a view's output is logged
// under. Both mains (main.cpp, qml_host/main.cpp) pass them first, before anything else of the library's,
// and so do the tests that read the library's lines as Basecamp's.
#include <lcn/qt/Embedder.h>

inline ::lcn::qt::EmbedderNames basecampEmbedderNames()
{
    return {QStringLiteral("Logos Basecamp"), QByteArrayLiteral("logos.basecamp.sandbox"),
            QByteArrayLiteral("basecamp.view")};
}
