#include "JianziLayoutEngine.hpp"

namespace qin {

auto Jianzi::LayoutEngine::Evaluation::Warn(LayoutDiagnosticCode code, std::string message) -> void {
    if (std::none_of(output.diagnostics.begin(), output.diagnostics.end(),
                     [code](const LayoutDiagnostic& warning) { return warning.code == code; }))
        output.diagnostics.push_back({code, std::move(message)});
}

auto Jianzi::LayoutEngine::Evaluation::ScopeFrame() const -> BoundingBox {
    return {(1 - scope_width) / 2, (1 - scope_height) / 2, scope_width, scope_height};
}

auto Jianzi::LayoutEngine::Evaluation::AssignAspectOwners(Item& item, Item* owner) -> void {
    if (item.op != Operation::Leaf) {
        if (!owner && (Horizontal(item.op) || item.op == Operation::Capsule)) owner = &item;
        AssignAspectOwners(*item.first, owner);
        AssignAspectOwners(*item.second, owner);
    } else item.topology.aspect_owner = owner ? owner : &item;
}

auto Jianzi::LayoutEngine::Evaluation::Flag(const BorderFlags& f, int side) -> bool {
    return side == T ? f.t : side == B ? f.b : side == L ? f.l : f.r;
}

auto Jianzi::LayoutEngine::Evaluation::SetFlag(BorderFlags& f, int side, BottomAvoidance mode) -> void {
    if (side == T)
        f.t = true;
    else if (side == B) {
        if (!f.b || mode == BottomAvoidance::Segment) f.bottom_mode = mode;
        f.b = true;
    } else if (side == L)
        f.l = true;
    else
        f.r = true;
}

auto Jianzi::LayoutEngine::Evaluation::Add(std::vector<Item*>& into, const std::vector<Item*>& from) -> void {
    for (auto* leaf : from)
        if (std::find(into.begin(), into.end(), leaf) == into.end()) into.push_back(leaf);
}

auto Jianzi::LayoutEngine::Evaluation::Envelope(const std::vector<Stroke>& strokes, const Capsule* cap,
                       const std::vector<PathData>* outline) -> Bounds {
    double x1 = std::numeric_limits<double>::max(), y1 = x1;
    double x2 = -x1, y2 = -x1;
    bool found = false;
    const auto add = [&](auto p) {
        x1 = std::min(x1, double(p.x));
        x2 = std::max(x2, double(p.x));
        y1 = std::min(y1, double(p.y));
        y2 = std::max(y2, double(p.y));
        found = true;
    };
    for (const auto& stroke : strokes)
        for (const auto& vertex : stroke.vertice) add(vertex.pt);
    if (outline) {
        Point2f start{}, first{};
        for (const auto& command : *outline) {
            if (command.key == PathKey::Close) { add(first); start = first; continue; }
            const auto end = command.pts.back();
            if (command.key == PathKey::MoveTo) { first = start = end; add(end); continue; }
            add(start); add(end);
            const auto point = [&](double t) {
                const double u = 1 - t;
                if (command.key == PathKey::QuadTo) {
                    const auto c = command.pts[0];
                    return Point2<double>{u*u*start.x+2*u*t*c.x+t*t*end.x, u*u*start.y+2*u*t*c.y+t*t*end.y};
                }
                const auto c = command.pts[0], d = command.pts[1];
                return Point2<double>{u*u*u*start.x+3*u*u*t*c.x+3*u*t*t*d.x+t*t*t*end.x,
                               u*u*u*start.y+3*u*u*t*c.y+3*u*t*t*d.y+t*t*t*end.y};
            };
            if (command.key == PathKey::QuadTo || command.key == PathKey::CubicTo)
                for (int axis = 0; axis < 2; ++axis) {
                    const double p = axis ? start.y : start.x, q = axis ? end.y : end.x,
                                c = axis ? command.pts[0].y : command.pts[0].x;
                    const auto root = [&](double t) { if (t > 0 && t < 1) add(point(t)); };
                    if (command.key == PathKey::QuadTo) {
                        const double d = p - 2*c + q;
                        if (std::abs(d) > 1e-12) root((p-c)/d);
                    } else {
                        const double d = axis ? command.pts[1].y : command.pts[1].x,
                                    a = -p+3*c-3*d+q, b = 2*(p-2*c+d), v = c-p;
                        if (std::abs(a) < 1e-12) { if (std::abs(b) > 1e-12) root(-v/b); }
                        else { const double disc = b*b-4*a*v; if (disc >= 0) {
                            root((-b+std::sqrt(disc))/(2*a)); root((-b-std::sqrt(disc))/(2*a));
                        }}
                    }
                }
            start = end;
        }
    }
    if (cap) {
        add(cap->tl);
        add(cap->br);
    }
    return found ? Bounds{{float(x1), float(y1), float(x2 - x1), float(y2 - y1)}, false} : Bounds{};
}

auto Jianzi::LayoutEngine::Evaluation::Weight(float ratio) const -> float {
    return config.weight_area * std::sqrt(std::max(0.0f, ratio)) + config.weight_base;
}

auto Jianzi::LayoutEngine::Evaluation::CapsuleExposed(const Item& host) -> std::array<bool, 4> {
    const auto& cap = *host.source->glyph->capsule;
    const auto& box = host.original.box;
    return {host.original.empty || cap.tl.y <= box.y + 1e-7f,
            host.original.empty || cap.br.y >= box.y + box.h - 1e-7f,
            host.original.empty || cap.tl.x <= box.x + 1e-7f,
            host.original.empty || cap.br.x >= box.x + box.w - 1e-7f};
}

auto Jianzi::LayoutEngine::Evaluation::InheritCapsuleExterior(Item& item) -> void {
    if (item.op == Operation::Leaf) return;
    if (item.op == Operation::Capsule) {
        const auto exposed = CapsuleExposed(*item.first);
        for (int side = 0; side < 4; ++side)
            if (item.first->constraints.outer[side] && exposed[side])
                for (auto* leaf : item.second->topology.faces[side]) {
                    leaf->constraints.outer[side] = 1;
                    leaf->constraints.inherited_outer[side] = 1;
                }
    }
    InheritCapsuleExterior(*item.first);
    InheritCapsuleExterior(*item.second);
}

auto Jianzi::LayoutEngine::Evaluation::MarkColumnCenters(Item& item, bool centered,
                       std::optional<float> shared_margin) -> void {
    if (item.op == Operation::Leaf) {
        item.topology.center_x = centered;
        item.topology.center_margin = shared_margin;
        return;
    }
    if (item.op == Operation::Capsule) {
        // The filled host is one external participant. Its contents
        // establish their own alignment inside the transformed capsule.
        item.first->topology.center_x = centered;
        item.first->topology.center_margin = shared_margin;
        MarkColumnCenters(*item.second);
        return;
    }
    if (Horizontal(item.op)) {
        // Center the complete row, without rewriting its internal spacing.
        item.topology.center_group = centered;
        MarkColumnCenters(*item.first);
        MarkColumnCenters(*item.second);
        return;
    }
    const bool center = centered || item.op == Operation::Vertical;
    if (item.op == Operation::Vertical) {
        float minimum = shared_margin.value_or(std::numeric_limits<float>::infinity());
        for (int side : {L, R})
            for (const auto* leaf : item.topology.faces[side])
                minimum = std::min(minimum, std::min(leaf->constraints.margins[L], leaf->constraints.margins[R]));
        if (std::isfinite(minimum)) shared_margin = minimum;
    }
    MarkColumnCenters(*item.first, center, shared_margin);
    MarkColumnCenters(*item.second, center, shared_margin);
}

auto Jianzi::LayoutEngine::Evaluation::CollectVerticalAtoms(Item& item, std::vector<Item*>& atoms) -> void {
    if (item.op == Operation::Leaf || item.op == Operation::Capsule) {
        atoms.push_back(item.op != Operation::Leaf ? item.first : &item);
        return;
    }
    if (Horizontal(item.op)) return;
    CollectVerticalAtoms(*item.first, atoms);
    CollectVerticalAtoms(*item.second, atoms);
}

auto Jianzi::LayoutEngine::Evaluation::MarkStackBodies(Item& item) -> void {
    if (item.op == Operation::Leaf) return;
    if (item.op == Operation::Vertical || item.op == Operation::VerticalHalf) {
        std::vector<Item*> atoms;
        CollectVerticalAtoms(item, atoms);
        if (atoms.size() > 1)
            for (auto* leaf : atoms) leaf->topology.stacked_body = true;
    }
    MarkStackBodies(*item.first);
    MarkStackBodies(*item.second);
}

auto Jianzi::LayoutEngine::Evaluation::Build(const Node& source) -> Item* {
    items.push_back(std::make_unique<Item>());
    auto* item = items.back().get();
    item->source = &source;
    item->op = source.operation;
    if (item->op == Operation::Leaf) {
        const auto& glyph = *source.glyph;
        item->flags = glyph.border_flags;
        item->original = Envelope(glyph.strokes, glyph.capsule ? &*glyph.capsule : nullptr,
                                  glyph.fixed_outline ? &glyph.outline : nullptr);
        const auto& b = item->original.box;
        const auto& f = glyph.range;
        item->constraints.margins = {std::max(0.0f, b.y - f.y), std::max(0.0f, f.y + f.h - b.y - b.h),
                         std::max(0.0f, b.x - f.x), std::max(0.0f, f.x + f.w - b.x - b.w)};
        item->base = item->effective = std::max(0, glyph.vertical_segments);
        item->constraints.base_tree = item->base;
        for (int side = 0; side < 4; ++side) item->topology.faces[side] = {item};
        for (const auto& stroke : glyph.strokes) item->max_width = std::max(item->max_width, stroke.width);
        return item;
    }
    item->first = Build(*source.first);
    item->second = Build(*source.second);
    auto *a = item->first, *b = item->second;
    if (item->op == Operation::Capsule && (!a->source->glyph || !a->source->glyph->capsule)) item->op = Operation::Vertical;
    if (item->op == Operation::Capsule) {
        if (a->op != Operation::Leaf) {
            error = "Capsule host must be a single glyph.";
            return item;
        }
        const auto& cap = *a->source->glyph->capsule;
        const auto exposed = CapsuleExposed(*a);
        for (int side = 0; side < 4; ++side) {
            item->topology.faces[side] = a->topology.faces[side];
            // The host represents the filled capsule in external relations.
            if (exposed[side])
                for (const auto* leaf : b->topology.faces[side])
                    if (Flag(leaf->flags, side)) SetFlag(a->flags, side, leaf->flags.bottom_mode);
            relations.push_back({item,
                                 side,
                                 side,
                                 {a},
                                 b->topology.faces[side],
                                 true,
                                 false,
                                 Flag(cap.border_flags, side),
                                 cap.border_flags.bottom_mode});
        }
    } else {
        const bool horizontal = Horizontal(item->op);
        for (int side = 0; side < 4; ++side) {
            const bool first = horizontal ? side == L : side == T, second = horizontal ? side == R : side == B;
            if (!second) Add(item->topology.faces[side], a->topology.faces[side]);
            if (!first) Add(item->topology.faces[side], b->topology.faces[side]);
        }
        const int sa = horizontal ? R : B, sb = horizontal ? L : T;
        relations.push_back({item, sa, sb, a->topology.faces[sa], b->topology.faces[sb], false, horizontal, false});
    }
    return item;
}

auto Jianzi::LayoutEngine::Evaluation::SegmentCount(std::int64_t value) -> int {
    if (value < 0 || value > std::numeric_limits<int>::max()) {
        error = "Composition segment count exceeds the supported range.";
        return 0;
    }
    return static_cast<int>(value);
}

auto Jianzi::LayoutEngine::Evaluation::Measure(Item& item) -> int {
    if (item.op == Operation::Leaf) {
        item.effective = SegmentCount(static_cast<std::int64_t>(item.base) +
                                      static_cast<int>(item.constraints.reserved[T] + item.constraints.reserved[B]));
        item.constraints.extra = item.effective - item.base;
        return item.effective;
    }
    auto& a = *item.first;
    auto& b = *item.second;
    const int ca = Measure(a), cb = Measure(b);
    if (Horizontal(item.op))
        item.effective = std::max(ca, cb);
    else if (item.op == Operation::Capsule && a.source->glyph->fixed_outline)
        item.effective = ca;
    else if (item.op == Operation::Capsule)
        item.effective =
            SegmentCount(static_cast<std::int64_t>(ca) + std::max(cb, a.source->glyph->capsule->v_segments) -
                         a.source->glyph->capsule->v_segments);
    else {
        item.constraints.above = ca;
        if (item.op == Operation::VerticalHalf && a.constraints.base_tree > 0 && b.constraints.base_tree > 0)
            item.constraints.above = SegmentCount(
                static_cast<std::int64_t>(std::max(std::min(a.constraints.base_tree, b.constraints.base_tree),
                                                   static_cast<int>(std::round(b.constraints.base_tree * .3f)))) +
                a.constraints.extra);
        item.effective = SegmentCount(static_cast<std::int64_t>(item.constraints.above) + cb);
    }
    if (item.constraints.base_tree < 0) item.constraints.base_tree = item.effective;
    item.constraints.extra = std::max(0, item.effective - item.constraints.base_tree);
    return item.effective;
}

auto Jianzi::LayoutEngine::Evaluation::Overlap(const Item& a, const Item& b, bool horizontal) -> bool {
    const auto& x = a.placement.allocation;
    const auto& y = b.placement.allocation;
    return horizontal ? std::min(x.y + x.h, y.y + y.h) - std::max(x.y, y.y) > Epsilon()
                      : std::min(x.x + x.w, y.x + y.w) - std::max(x.x, y.x) > Epsilon();
}

auto Jianzi::LayoutEngine::Evaluation::NeedsSegmentConflict(const Item& a, const Item& b, const Relation& relation) -> bool {
    if (relation.capsule)
        return relation.side_b != B || relation.wall_mode != BottomAvoidance::Distance ||
               b.flags.bottom_mode != BottomAvoidance::Distance;
    return relation.side_a != B || a.flags.bottom_mode != BottomAvoidance::Distance;
}

auto Jianzi::LayoutEngine::Evaluation::Resolve() -> bool {
    for (const auto& relation : relations) {
        struct Pair {
            Item *a, *b;
            bool used = false;
        };
        std::vector<Pair> pairs;
        for (auto* a : relation.first)
            for (auto* b : relation.second)
                if (relation.capsule || Overlap(*a, *b, relation.horizontal)) pairs.push_back({a, b});
        // Only marked conflicts form the graph used for the unsupported
        // many-to-many check. Ordinary contacts still determine distance
        // avoidance and which side of a one-to-many relation owns a gap.
        if (!relation.capsule) {
            std::vector<Pair> conflicts;
            for (const auto& pair : pairs)
                if (Flag(pair.a->flags, relation.side_a) && Flag(pair.b->flags, relation.side_b) &&
                    NeedsSegmentConflict(*pair.a, *pair.b, relation))
                    conflicts.push_back(pair);
            for (size_t seed = 0; seed < conflicts.size(); ++seed)
                if (!conflicts[seed].used) {
                    std::vector<Item*> as{conflicts[seed].a}, bs{conflicts[seed].b};
                    conflicts[seed].used = true;
                    bool changed = true;
                    while (changed) {
                        changed = false;
                        for (auto& pair : conflicts)
                            if (!pair.used && (std::find(as.begin(), as.end(), pair.a) != as.end() ||
                                               std::find(bs.begin(), bs.end(), pair.b) != bs.end())) {
                                Add(as, {pair.a});
                                Add(bs, {pair.b});
                                pair.used = true;
                                changed = true;
                            }
                    }
                    if (as.size() > 1 && bs.size() > 1) {
                        error = "Connected many-to-many border avoidance is not supported: " +
                                relation.node->source->name;
                        return false;
                    }
                }
        }
        for (size_t seed = 0; seed < pairs.size(); ++seed)
            if (!pairs[seed].used) {
                std::vector<Item*> as{pairs[seed].a}, bs{pairs[seed].b};
                std::vector<size_t> group{seed};
                pairs[seed].used = true;
                bool changed = true;
                while (changed) {
                    changed = false;
                    for (size_t i = 0; i < pairs.size(); ++i) {
                        auto& p = pairs[i];
                        if (!p.used && (std::find(as.begin(), as.end(), p.a) != as.end() ||
                                        std::find(bs.begin(), bs.end(), p.b) != bs.end())) {
                            Add(as, {p.a});
                            Add(bs, {p.b});
                            group.push_back(i);
                            p.used = true;
                            changed = true;
                        }
                    }
                }
                for (size_t index : group) {
                    const auto& p = pairs[index];
                    auto& a = *p.a;
                    auto& b = *p.b;
                    const bool x = relation.horizontal || relation.side_b == L || relation.side_b == R;
                    if (!relation.capsule) {
                        if (x)
                            a.constraints.active_x = true;
                        else
                            a.constraints.active_y = true;
                    }
                    if (x)
                        b.constraints.active_x = true;
                    else
                        b.constraints.active_y = true;
                    const bool fa = relation.capsule ? relation.wall : Flag(a.flags, relation.side_a),
                               fb = Flag(b.flags, relation.side_b), conflict = fa && fb;
                    const bool segment_conflict = conflict && NeedsSegmentConflict(a, b, relation),
                               distance_conflict = conflict && !segment_conflict;
                    if (segment_conflict && !relation.horizontal &&
                        (relation.side_b == T || relation.side_b == B)) {
                        auto& owner = relation.capsule || bs.size() > 1 ? b : a;
                        owner.constraints.reserved[&owner == &b ? relation.side_b : relation.side_a] = 1;
                        if (!relation.capsule) {
                            a.placement.segment_space[relation.side_a] = 1;
                            b.placement.segment_space[relation.side_b] = 1;
                        }
                    }
                    if (relation.capsule) {
                        const bool vertical = relation.side_b == T || relation.side_b == B;
                        const float coefficient =
                            relation.wall ? (vertical ? (fb ? (distance_conflict ? 2.0f : 0.0f) : 1.0f)
                                                      : (fb ? 2.0f : 1.0f))
                                          : 0;
                        b.constraints.coefficients[relation.side_b] = std::max(
                            b.constraints.coefficients[relation.side_b], b.base == 0 && vertical ? 0.0f : coefficient);
                    } else {
                        const bool special = relation.node->op == Operation::HorizontalGap;
                        const float coefficient = conflict   ? (relation.horizontal ? 1.0f : 0.0f)
                                                  : fa != fb ? .5f
                                                             : .25f;
                        a.constraints.coefficients[relation.side_a] =
                            std::max(a.constraints.coefficients[relation.side_a], distance_conflict ? 2.0f
                                                                      : special         ? (fa ? 2.0f : 1.0f)
                                                                                        : coefficient);
                        b.constraints.coefficients[relation.side_b] = std::max(b.constraints.coefficients[relation.side_b],
                                                                   special ? (fb ? 2.0f : 1.0f) : coefficient);
                    }
                }
            }
    }
    return true;
}

auto Jianzi::LayoutEngine::Evaluation::CheckFixedRoot(const Node& node, bool allowed) -> bool {
    if (node.operation == Operation::Leaf)
        return node.glyph && (!node.glyph->fixed_outline || (allowed && !node.glyph->outline.empty()));
    if (!node.first || !node.second) return false;
    if (allowed && node.operation == Operation::Capsule && node.first->glyph && node.first->glyph->fixed_outline)
        return node.first->glyph->capsule && CheckFixedRoot(*node.first) && CheckFixedRoot(*node.second, false);
    return CheckFixedRoot(*node.first, false) && CheckFixedRoot(*node.second, false);
}

}  // namespace qin
