#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cmath>
#include <limits>
#include <optional>
#include "BoundingBox.hpp"
#include "VectorPath.hpp"

namespace qin {

class CurveBounds {
 public:
    template <typename Point>
    void AddPoint(Point p) {
        x1 = std::min(x1, double(p.x));
        x2 = std::max(x2, double(p.x));
        y1 = std::min(y1, double(p.y));
        y2 = std::max(y2, double(p.y));
        found = true;
    }

    // Both paths and the trial renderer provide float-quantized points.
    void AddCommand(PathKey key, const Point2f* points, std::size_t count) {
        assert(count == (key == PathKey::Close ? 0u : key == PathKey::QuadTo ? 2u : key == PathKey::CubicTo ? 3u : 1u));
        if (key == PathKey::Close) { AddPoint(first); start = first; return; }
        const auto end = points[count - 1];
        if (key == PathKey::MoveTo) { first = start = end; AddPoint(end); return; }
        AddPoint(start); AddPoint(end);
        const auto point = [&](double t) {
            const double u = 1 - t;
            if (key == PathKey::QuadTo) {
                const auto c = points[0];
                return Point2<double>{u*u*start.x+2*u*t*c.x+t*t*end.x, u*u*start.y+2*u*t*c.y+t*t*end.y};
            }
            const auto c = points[0], d = points[1];
            return Point2<double>{u*u*u*start.x+3*u*u*t*c.x+3*u*t*t*d.x+t*t*t*end.x,
                           u*u*u*start.y+3*u*u*t*c.y+3*u*t*t*d.y+t*t*t*end.y};
        };
        if (key == PathKey::QuadTo || key == PathKey::CubicTo)
            for (int axis = 0; axis < 2; ++axis) {
                const double p = axis ? start.y : start.x, q = axis ? end.y : end.x,
                            c = axis ? points[0].y : points[0].x;
                const auto root = [&](double t) { if (t > 0 && t < 1) AddPoint(point(t)); };
                if (key == PathKey::QuadTo) {
                    const double d = p - 2*c + q;
                    if (std::abs(d) > 1e-12) root((p-c)/d);
                } else {
                    const double d = axis ? points[1].y : points[1].x,
                                a = -p+3*c-3*d+q, b = 2*(p-2*c+d), v = c-p;
                    if (std::abs(a) < 1e-12) { if (std::abs(b) > 1e-12) root(-v/b); }
                    else { const double disc = b*b-4*a*v; if (disc >= 0) {
                        root((-b+std::sqrt(disc))/(2*a)); root((-b-std::sqrt(disc))/(2*a));
                    }}
                }
            }
        start = end;
    }

    std::optional<BoundingBox> Get() const {
        if (!found) return std::nullopt;
        return BoundingBox{float(x1), float(y1), float(x2 - x1), float(y2 - y1)};
    }

 private:
    double x1 = std::numeric_limits<double>::max(), y1 = x1;
    double x2 = -x1, y2 = -x1;
    bool found = false;
    Point2f start{}, first{};
};

}  // namespace qin
