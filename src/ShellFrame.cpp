#include "ShellFrame.h"

ShellFrame::ShellFrame(const ShellFrameParts& parts)
    : QWidget(parts.parent)
    , m_model(parts.model)
    , m_views(parts.views)
    , m_backend(parts.backend)
{
}

// Out of line, so the frame's vtable and meta-object have a home.
ShellFrame::~ShellFrame() = default;
