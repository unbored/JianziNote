#pragma once
#include <optional>
#include "BoundingBox.hpp"

namespace qin {

// Axis-aligned affine transform, distinct from the bounds of a region.
struct Transform {
    float tx = 0, ty = 0, sx = 1, sy = 1;

    static Transform FromBox(const BoundingBox& box) {
        return {box.x, box.y, box.w, box.h};
    }

    Point2f Apply(const Point2f& point) const {
        return {sx * point.x + tx, sy * point.y + ty};
    }

    BoundingBox Apply(const BoundingBox& box) const {
        const auto origin = Apply(Point2f{box.x, box.y});
        const float width = sx * box.w, height = sy * box.h;
        return {width < 0 ? origin.x + width : origin.x,
                height < 0 ? origin.y + height : origin.y,
                width < 0 ? -width : width, height < 0 ? -height : height};
    }
    // Apply inner first and then this transform.
    Transform Compose(const Transform& inner) const {
        return {sx * inner.tx + tx, sy * inner.ty + ty, sx * inner.sx, sy * inner.sy};
    }

    std::optional<Point2f> ApplyInverse(const Point2f& point) const {
        if (sx == 0 || sy == 0) return std::nullopt;
        return Point2f{(point.x - tx) / sx, (point.y - ty) / sy};
    }
};

}  // namespace qin
