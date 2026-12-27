#pragma once

#include "core/ComponentFields.hpp"

namespace Supersonic {

// Explicit focus neighbours (S14): where a direction goes from this button, toggle, slider or text field, named by stable id (core/EntityIds.hpp). A name that cannot be
// focused now (unset, destroyed, hidden, disabled, under a higher layer) leaves that direction to the geometric rule (UICanvas::NavigateFocus). Naming the element itself
// holds the focus there. A slider's own axis still steps it. Saved with the scene as "UINavigationNeighbours".
struct UINavigationNeighboursComponent {
    EntityRef up;
    EntityRef down;
    EntityRef left;
    EntityRef right;
};

} // namespace Supersonic
