#pragma once

#include "ui/theme.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkRect.h"

namespace harbour {

enum class IconId {
    FilePlus,
    Magnet,
    Play,
    Pause,
    Trash,
    Settings,
    Search,
    ArrowDown,
    ArrowUp,
    Network,
    ChevronUp,
    ChevronDown,
    Layers,
    CheckCircle,
    PauseCircle,
    Activity,
    AlertTriangle,
    Refresh,
    Folder,
    Copy,
};

void DrawIcon(
    SkCanvas* canvas,
    IconId id,
    SkRect bounds,
    ColorRgba color,
    float stroke_width = 2.0F
);

} // namespace harbour
