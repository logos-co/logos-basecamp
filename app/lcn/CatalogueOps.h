#pragma once
// OfflineCatalogue.h's calls, on a node that runs.
#include "OfflineCatalogue.h"

namespace logos::lcn {

class LcnCoreRuntime;

// `node` outlives them. They block, so they are for a thread of WorkerThreads.h.
CatalogueOps catalogueOps(const LcnCoreRuntime& node, const QString& lcnPkg);

}  // namespace logos::lcn
