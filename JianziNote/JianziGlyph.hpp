#pragma once
#include <optional>
#include "Jianzi.hpp"

namespace qin {

// Immutable after the containing library has been constructed.
struct Jianzi::Glyph {
    std::string type = "Other";
    BorderFlags border_flags;
    int vertical_segments = 1;
    std::optional<Capsule> capsule;
    BoundingBox range;
    bool has_range = false;
    bool fixed_outline = false;
    std::vector<PathData> outline;
    std::vector<Stroke> strokes;
};

}  // namespace qin
