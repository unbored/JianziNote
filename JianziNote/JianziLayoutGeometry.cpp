#include "JianziLayoutEngine.hpp"
#include <cstring>

namespace qin {

auto Jianzi::LayoutEngine::Evaluation::CollectAtoms(Item& item, std::vector<Item*>& atoms) -> void {
    if (item.op == Operation::Leaf || item.op == Operation::Capsule) {
        atoms.push_back(item.op != Operation::Leaf ? item.first : &item);
        return;
    }
    CollectAtoms(*item.first, atoms);
    CollectAtoms(*item.second, atoms);
}

auto Jianzi::LayoutEngine::Evaluation::RequiredHeight(const Item& item, float unit, int segments, bool skip_self) const -> float {
    if (subtree_aspect && !skip_self) unit *= item.limits.aspect_height;
    if (item.op == Operation::Leaf || item.op == Operation::Capsule) {
        const auto& leaf = item.op != Operation::Leaf ? *item.first : item;
        const auto& p = leaf.placement.padding;
        const float reserved = leaf.constraints.reserved[T] + leaf.constraints.reserved[B];
        return (std::max(0.0f, segments - reserved) * p.body_ratio + reserved) * unit +
               p.top + p.bottom + std::max(0.0f, p.distance_top - leaf.constraints.reserved[T] * unit) +
               std::max(0.0f, p.distance_bottom - leaf.constraints.reserved[B] * unit);
    }
    const auto& a = *item.first;
    const auto& b = *item.second;
    if (Horizontal(item.op))
        return std::max(RequiredHeight(a, unit, segments), RequiredHeight(b, unit, segments));
    unit *= item.effective > 0 ? static_cast<float>(segments) / item.effective : 1;
    const float ratio = a.effective > 0 ? static_cast<float>(item.constraints.above) / a.effective : 1;
    return RequiredHeight(a, unit * ratio, a.effective) + RequiredHeight(b, unit, b.effective);
}

auto Jianzi::LayoutEngine::Evaluation::MakeVerticalPlan(Item& item, const BoundingBox& box, bool allow_atom) -> std::optional<VerticalPlan> {
    if (item.op == Operation::Capsule && !allow_atom) return std::nullopt;
    std::vector<Item*> atoms;
    CollectAtoms(item, atoms);
    bool active = false;
    for (const auto* leaf : atoms) {
        if (!leaf->base) return std::nullopt;
        active |= leaf->constraints.active_y;
    }
    if (!active) return std::nullopt;
    for (auto* leaf : atoms) {
        const auto& m = leaf->constraints.margins;
        const float cropped = leaf->source->glyph->range.h - 2 * std::min(m[T], m[B]),
                    frame_height = cropped > Epsilon() ? cropped : leaf->source->glyph->range.h;
        const float body_ratio = leaf->topology.stacked_body && leaf->constraints.active_y && leaf->original.box.h > Epsilon()
                                   ? leaf->original.box.h / frame_height : 1;
        leaf->placement.padding = {
            leaf->constraints.outer[T] ? std::max(0.0f, m[T] - leaf->placement.exterior_credit[T]) - leaf->limits.exterior_release[T] : 0,
            leaf->constraints.outer[B] ? std::max(0.0f, m[B] - leaf->placement.exterior_credit[B]) - leaf->limits.exterior_release[B] : 0,
            std::max(0.0f, leaf->constraints.coefficients[T] * DistanceWidth() * leaf->placement.reference_weight),
            std::max(0.0f, leaf->constraints.coefficients[B] * DistanceWidth() * leaf->placement.reference_weight), body_ratio};
    }
    if (RequiredHeight(item, 0, item.effective, true) > box.h + Epsilon()) return std::nullopt;
    float low = 0, high = box.h / std::max(1, item.effective);
    for (int i = 0; i < 48 && RequiredHeight(item, high, item.effective, true) <= box.h; ++i) high *= 2;
    for (int i = 0; i < 48; ++i) {
        const float middle = (low + high) / 2;
        if (RequiredHeight(item, middle, item.effective, true) <= box.h) {
            if (middle == low) break;
            low = middle;
        } else {
            if (middle == high) break;
            high = middle;
        }
    }
    return VerticalPlan{low, item.effective, std::nullopt};
}

auto Jianzi::LayoutEngine::Evaluation::ZeroPadding(const Item& item, float inherited) const -> Sides {
    Sides padding{};
    if (item.op == Operation::Leaf) {
        for (int side : {T, B}) {
            if (item.placement.segment_space[side]) continue;
            const float blank = item.constraints.outer[side]
                                    ? std::max(0.0f, (item.source->glyph->has_range ? item.constraints.margins[side]
                                                                           : config.zero_segment_edge_width) -
                                                         item.placement.exterior_credit[side])
                                    : 0;
            padding[side] = item.max_width * inherited + blank;
        }
        return padding;
    }
    if (item.op == Operation::Capsule) return ZeroPadding(*item.first, inherited);
    const auto a = ZeroPadding(*item.first, inherited), b = ZeroPadding(*item.second, inherited);
    if (Horizontal(item.op)) {
        padding[T] = std::max(a[T], b[T]);
        padding[B] = std::max(a[B], b[B]);
    } else {
        padding[T] = a[T] + a[B];
        padding[B] = b[T] + b[B];
    }
    return padding;
}

auto Jianzi::LayoutEngine::Evaluation::Distribute(Item& item, BoundingBox box, const std::vector<float>& ratios, bool provisional,
                std::optional<VerticalPlan> plan,
                std::optional<float> zero_inherited) -> void {
    if (subtree_aspect && !provisional) {
        if (&item == aspect_scope && &item != root)
            box = {box.x + box.w * (1 - scope_width) / 2, box.y + box.h * (1 - scope_height) / 2,
                   box.w * scope_width, box.h * scope_height};
        const float factor = &item == aspect_scope ? 1 : item.limits.aspect_height;
        if (factor < 1) {
            if (plan) plan->unit *= factor;
            else { box.y += box.h * (1 - factor) / 2; box.h *= factor; }
        }
    }
    float entry_weight = 1;
    for (float ratio : ratios) entry_weight *= Weight(ratio);
    if (reference_phase) item.placement.reference_entry_weight = entry_weight;
    else entry_weight = item.placement.reference_entry_weight;
    if (!provisional && !plan && item.op != Operation::Leaf) plan = MakeVerticalPlan(item, box);
    const int layout_segments = plan ? plan->segments : item.effective;
    const auto offered = item.limits.aspect_height < 1 ? box : plan && plan->elastic_offer ? *plan->elastic_offer : box;
    if (plan) {
        const float height = RequiredHeight(item, plan->unit, layout_segments, true);
        const auto exterior = [&](int side) {
            return std::all_of(item.topology.faces[side].begin(), item.topology.faces[side].end(),
                               [side](const Item* leaf) { return leaf->constraints.outer[side] != 0; });
        };
        const bool top = exterior(T), bottom = exterior(B);
        const float spare = std::max(0.0f, box.h - height);
        box.y += top && !bottom ? 0 : bottom && !top ? spare : spare / 2;
        box.h = std::min(box.h, height);
    }
    item.placement.stack_offer.reset();
    if (plan && (item.op == Operation::Vertical || item.op == Operation::VerticalHalf)) {
        const auto internal = [&](int side) {
            return std::all_of(item.topology.faces[side].begin(), item.topology.faces[side].end(),
                               [side](const Item* leaf) { return !leaf->constraints.outer[side]; });
        };
        const auto anchor = absorb_slack ? item.placement.stack_anchor : std::nullopt;
        const float top = internal(T) ? std::min(box.y, offered.y) : anchor ? anchor->y : box.y,
                    bottom = internal(B) ? std::max(box.y + box.h, offered.y + offered.h)
                             : anchor    ? anchor->y + anchor->h
                                         : box.y + box.h;
        if (top < box.y - SlackEpsilon() || bottom > box.y + box.h + SlackEpsilon()) {
            item.placement.stack_offer = BoundingBox{box.x, top, box.w, bottom - top};
            if (absorb_slack) {
                // Expand a stacked subtree with one local segment unit,
                // retaining margins, reserved segments and proportions.
                float low = plan->unit,
                      high = std::max(low, item.placement.stack_offer->h / std::max(1, layout_segments));
                for (int i = 0; i < 48 && RequiredHeight(item, high, layout_segments) <= item.placement.stack_offer->h; ++i)
                    high *= 2;
                for (int i = 0; i < 48; ++i) {
                    const float middle = (low + high) / 2;
                    if (RequiredHeight(item, middle, layout_segments) <= item.placement.stack_offer->h)
                        low = middle;
                    else
                        high = middle;
                }
                plan->unit = low;
                box = *item.placement.stack_offer;
            }
        }
    }
    item.placement.allocation = box;
    item.placement.ratios = ratios;
    item.placement.applied_plan = plan;
    if (item.op == Operation::Leaf) {
        if (item.base == 0) {
            const float inherited = zero_inherited.value_or(entry_weight);
            item.placement.zero_padding = ZeroPadding(item, inherited);
        }
        item.placement.vertical_slot = plan;
        item.placement.slack_allocation = plan ? std::optional<BoundingBox>{{box.x, offered.y, box.w, offered.h}}
                                     : std::nullopt;
        return;
    }
    auto& a = *item.first;
    auto& b = *item.second;
    const auto descend = [&](Item& child, BoundingBox target, std::optional<float> ratio = std::nullopt,
                             std::optional<VerticalPlan> child_plan = std::nullopt, bool independent = false,
                             std::optional<float> child_zero = std::nullopt) {
        auto next = ratios;
        next.push_back(ratio.value_or(Area(box) > Epsilon() ? Area(target) / Area(box) : 1));
        Distribute(child, target, next, provisional,
                   child_plan ? child_plan : independent ? std::nullopt : plan,
                   child_zero ? child_zero : zero_inherited);
    };
    if (Horizontal(item.op)) {
        const float split = item.op == Operation::Side ? .33f : .5f;
        // Parallel branches share a physical row height, not a
        // segment unit determined by the other branch's whitespace.
        auto child_plan = subtree_aspect ? std::optional<VerticalPlan>{} : plan;
        if (child_plan) {
            child_plan->segments = layout_segments;
            child_plan->elastic_offer = offered;
        }
        const BoundingBox a_box{box.x, box.y, box.w * split, box.h},
                          b_box{box.x + box.w * split, box.y, box.w * (1 - split), box.h};
        descend(a, a_box, std::nullopt, subtree_aspect ? MakeVerticalPlan(a, a_box, true) : child_plan, subtree_aspect);
        descend(b, b_box, std::nullopt, subtree_aspect ? MakeVerticalPlan(b, b_box, true) : child_plan, subtree_aspect);
    } else if (item.op == Operation::Capsule) {
        if (plan) {
            a.placement.allocation = box;
            a.placement.ratios = ratios;
            a.placement.vertical_slot = plan;
            a.placement.slack_allocation = BoundingBox{box.x, offered.y, box.w, offered.h};
        } else
            Distribute(a, box, ratios, provisional);
        const auto& cap = *a.source->glyph->capsule;
        const float ratio =
            !a.source->glyph->fixed_outline && a.effective > 0 && item.effective > 0 ? static_cast<float>(a.effective) / item.effective : 1;
        const auto& host = a.original.box;
        const float top = host.y, bottom = host.y + host.h;
        auto adjusted = cap;
        adjusted.tl.y = top + (cap.tl.y - top) * ratio;
        adjusted.br.y = bottom - (bottom - cap.br.y) * ratio;
        // Adjusted skeleton nodes depend on the segment ratio and original
        // host, not on the current trial's allocation and weight.
        if (!provisional &&
            (!a.placement.capsule_adjusted ||
             std::memcmp(&a.placement.capsule_ratio, &ratio, sizeof(ratio)) != 0)) {
            a.ink.InvalidatePlaced();
            a.placement.capsule_ratio = ratio;
            a.placement.capsule_adjusted = true;
            a.placement.adjusted = a.source->glyph->strokes;
            for (auto& stroke : a.placement.adjusted) {
                const auto original = stroke.vertice;
                std::vector<double> along(original.size(), 0);
                for (size_t i = 1; i < original.size(); ++i)
                    along[i] = along[i - 1] + std::hypot(
                        static_cast<double>(original[i].pt.x) - original[i - 1].pt.x,
                        static_cast<double>(original[i].pt.y) - original[i - 1].pt.y);
                for (size_t i = 0; i < stroke.vertice.size(); ++i) {
                    auto& vertex = stroke.vertice[i];
                    if (vertex.region == VertexRegion::Top)
                        vertex.pt.y = top + (vertex.pt.y - top) * ratio;
                    else if (vertex.region == VertexRegion::Bottom)
                        vertex.pt.y = bottom - (bottom - vertex.pt.y) * ratio;
                    else if (vertex.region == VertexRegion::Medium) {
                        float upper = 0, lower = 1;
                        double top_distance = std::numeric_limits<double>::infinity(),
                               bottom_distance = std::numeric_limits<double>::infinity();
                        for (size_t j = 0; j < original.size(); ++j) {
                            const double distance = std::abs(along[j] - along[i]);
                            if (original[j].region == VertexRegion::Top && distance < top_distance - SlackEpsilon()) {
                                upper = original[j].pt.y;
                                top_distance = distance;
                            } else if (original[j].region == VertexRegion::Bottom && distance < bottom_distance - SlackEpsilon()) {
                                lower = original[j].pt.y;
                                bottom_distance = distance;
                            }
                        }
                        const float upper_shift = top + (upper - top) * ratio - upper,
                                    lower_shift = bottom - (bottom - lower) * ratio - lower;
                        const float t = lower - upper > Epsilon()
                                            ? std::clamp((vertex.pt.y - upper) / (lower - upper), 0.0f, 1.0f)
                                            : .5f;
                        vertex.pt.y += upper_shift + t * (lower_shift - upper_shift);
                    }
                }
            }
            a.placement.adjusted_capsule = adjusted;
        }
        const auto& f = a.source->glyph->range;
        const Point2f start = a.source->glyph->fixed_outline ? adjusted.tl : Transform::FromBox(box).Apply(Point2f{(adjusted.tl.x - f.x) / f.w, (adjusted.tl.y - f.y) / f.h}),
                      end = a.source->glyph->fixed_outline ? adjusted.br : Transform::FromBox(box).Apply(Point2f{(adjusted.br.x - f.x) / f.w, (adjusted.br.y - f.y) / f.h});
        descend(b, {start.x, start.y, std::max(0.0f, end.x - start.x), std::max(0.0f, end.y - start.y)},
                std::nullopt, std::nullopt, true);
    } else if (a.constraints.base_tree == 0 || b.constraints.base_tree == 0) {
        auto& zero = a.constraints.base_tree == 0 ? a : b;
        auto& other = &zero == &a ? b : a;
        const float inherited = zero_inherited.value_or(entry_weight);
        const auto padding = ZeroPadding(zero, inherited);
        const float height = std::min(box.h, padding[T] + padding[B]);
        const float remaining = std::max(0.0f, box.h - height),
                    other_height = other.effective > 0
                                       ? remaining * other.effective /
                                             (static_cast<float>(other.effective) + zero.effective)
                                       : remaining;
        const float gap = remaining - other_height, ratio = box.h > Epsilon() ? other_height / box.h : 1;
        float top_segments = 0, bottom_segments = 0;
        for (const auto* leaf : zero.topology.faces[T]) top_segments = std::max(top_segments, leaf->constraints.reserved[T]);
        for (const auto* leaf : zero.topology.faces[B]) bottom_segments = std::max(bottom_segments, leaf->constraints.reserved[B]);
        const float gap_segments = std::max({1.0f, static_cast<float>(zero.effective), top_segments + bottom_segments}),
                    gap_top = gap * top_segments / gap_segments,
                    gap_bottom = gap * bottom_segments / gap_segments;
        // A zero-height leaf can own an exterior reserved segment.
        // Keep it on that side instead of moving every gap between
        // the zero leaf and its sibling (which pushes the leaf out).
        descend(zero, {box.x, &zero == &a ? box.y + gap_top : box.y + other_height + gap - gap_bottom, box.w, height}, ratio,
                std::nullopt, false, inherited);
        descend(other, {box.x, &zero == &a ? box.y + height + gap : box.y, box.w, other_height}, ratio);
    } else if (plan) {
        const float stretch = item.effective > 0 ? static_cast<float>(layout_segments) / item.effective : 1,
                    factor = a.effective > 0 ? static_cast<float>(item.constraints.above) / a.effective : 1;
        // The stack has consumed eligible spare room as a whole. Do
        // not offer it again to its children for independent growth.
        const VerticalPlan upper{plan->unit * stretch * factor, a.effective, std::nullopt},
            lower{plan->unit * stretch, b.effective, std::nullopt};
        const float ha = RequiredHeight(a, upper.unit, a.effective),
                    hb = RequiredHeight(b, lower.unit, b.effective);
        const int base_a = item.op == Operation::VerticalHalf ? std::max(0, item.constraints.above - a.constraints.extra) : a.constraints.base_tree;
        const auto total_base = static_cast<std::int64_t>(base_a) + b.constraints.base_tree;
        const float ratio = total_base > 0 ? static_cast<float>(base_a) / total_base : .5f;
        descend(a, {box.x, box.y, box.w, ha}, ratio, upper);
        descend(b, {box.x, box.y + ha, box.w, hb}, 1 - ratio, lower);
    } else {
        const auto total = static_cast<std::int64_t>(item.constraints.above) + b.effective;
        const float split = total > 0 ? static_cast<float>(item.constraints.above) / total : .5f;
        descend(a, {box.x, box.y, box.w, box.h * split});
        descend(b, {box.x, box.y + box.h * split, box.w, box.h * (1 - split)});
    }
}

auto Jianzi::LayoutEngine::Evaluation::Fit(Item& leaf, bool preserve) -> void {
    if (leaf.source->glyph->fixed_outline) {
        leaf.placement.transform = {0, 0, 1, 1};
        leaf.placement.fitted_bounds = leaf.original.box;
        leaf.placement.weight = 1; leaf.placement.fitted = true;
        leaf.placement.drawable = true;
        return;
    }
    const auto& source = leaf.placement.capsule_adjusted ? leaf.placement.adjusted : leaf.source->glyph->strokes;
    const auto& capsule = leaf.placement.adjusted_capsule ? leaf.placement.adjusted_capsule : leaf.source->glyph->capsule;
    const Capsule* cap = capsule ? &*capsule : nullptr;
    const auto envelope = Envelope(source, cap);
    if (envelope.empty) return;
    const auto& raw = envelope.box;
    const auto& original = leaf.original.box;
    auto box = leaf.placement.allocation;
    const auto& range = leaf.source->glyph->range;
    const bool planned = !preserve && leaf.placement.vertical_slot.has_value();
    auto margin = root->op != Operation::Leaf && !preserve ? leaf.constraints.margins : Sides{};
    const bool nx = leaf.constraints.active_x && !preserve, ny = leaf.constraints.active_y && !preserve, zero = leaf.base == 0;
    if (zero) margin[T] = margin[B] = 0;
    if (nx) margin[L] = margin[R] = std::min(margin[L], margin[R]);
    if (ny && !zero) margin[T] = margin[B] = std::min(margin[T], margin[B]);
    auto target_margin = margin;
    if (leaf.topology.center_x && leaf.topology.center_margin && !preserve)
        target_margin[L] = target_margin[R] = *leaf.topology.center_margin;
    const auto remaining = [&](int side) { return std::max(0.0f, target_margin[side] - leaf.placement.exterior_credit[side]) - leaf.limits.exterior_release[side]; };
    auto normalization_frame = range;
    if (nx) {
        const float left = leaf.constraints.outer[L] && !leaf.constraints.inherited_outer[L] ? 0 : margin[L],
                    right = leaf.constraints.outer[R] && !leaf.constraints.inherited_outer[R] ? 0 : margin[R];
        if (range.w - left - right > Epsilon()) {
            normalization_frame.x += left;
            normalization_frame.w -= left + right;
        }
    }
    if (ny && !zero) {
        const float top = planned || leaf.constraints.inherited_outer[T] ? margin[T]
                          : leaf.constraints.outer[T]                    ? 0
                                                             : margin[T],
                    bottom = planned || leaf.constraints.inherited_outer[B] ? margin[B]
                             : leaf.constraints.outer[B]                    ? 0
                                                                : margin[B];
        if (range.h - top - bottom > Epsilon()) {
            normalization_frame.y += top;
            normalization_frame.h -= top + bottom;
        }
    }
    const auto& pad = leaf.placement.padding;
    const float unit = planned                       ? leaf.placement.vertical_slot->unit
                       : !zero && leaf.effective > 0 ? box.h / leaf.effective
                                                     : 0,
                ct = box.y + leaf.constraints.reserved[T] * unit +
                     (planned ? pad.top + std::max(0.0f, pad.distance_top - leaf.constraints.reserved[T] * unit) : 0),
                cb = box.y + box.h - leaf.constraints.reserved[B] * unit -
                     (planned ? pad.bottom + std::max(0.0f, pad.distance_bottom - leaf.constraints.reserved[B] * unit) : 0);
    const float x1 = preserve                  ? original.x
                     : leaf.constraints.inherited_outer[L] ? box.x + remaining(L)
                     : leaf.constraints.outer[L]           ? std::max(box.x, target_margin[L])
                                               : box.x,
                x2 = preserve                  ? original.x + original.w
                     : leaf.constraints.inherited_outer[R] ? box.x + box.w - remaining(R)
                     : leaf.constraints.outer[R]           ? std::min(box.x + box.w, 1 - target_margin[R])
                                               : box.x + box.w;
    float y1 = zero && !preserve      ? ct
               : preserve                ? original.y
               : planned                 ? ct
               : leaf.constraints.inherited_outer[T] ? ct + remaining(T)
               : leaf.constraints.outer[T]           ? std::max(ct, margin[T] - leaf.limits.exterior_release[T])
                                         : ct,
          y2 = zero && !preserve      ? cb
               : preserve                ? original.y + original.h
               : planned                 ? cb
               : leaf.constraints.inherited_outer[B] ? cb - remaining(B)
               : leaf.constraints.outer[B]           ? std::min(cb, 1 - margin[B] + leaf.limits.exterior_release[B])
                                         : cb;
    const float aw = std::max(0.0f, x2 - x1), ah = std::max(0.0f, y2 - y1);
    float sx = preserve ? 1 : box.w / normalization_frame.w, sy = preserve ? 1
                                                                  : ny && !zero
                                                                      ? (cb - ct) / normalization_frame.h
                                                                      : box.h / range.h;
    bool cx = false, cy = zero, ax = false, ay = false;
    const auto centered = [&](bool horizontal, float scale, float size, float low, float high) {
        const float anchor = horizontal ? box.x + box.w / 2 : (ct + cb) / 2, start = horizontal ? raw.x : raw.y,
                    center = horizontal ? range.x + range.w / 2 : range.y + range.h / 2;
        const float origin = anchor + (start - center) * scale;
        return horizontal && leaf.topology.center_x ? origin : std::max(low, std::min(origin, high - size));
    };
    const auto centered_scale = [&](float scale, float low, float high) {
        const float anchor = box.x + box.w / 2, center = range.x + range.w / 2,
                    left = center - raw.x, right = raw.x + raw.w - center;
        if (left > Epsilon()) scale = std::min(scale, std::max(0.0f, anchor - low) / left);
        if (right > Epsilon()) scale = std::min(scale, std::max(0.0f, high - anchor) / right);
        return scale;
    };
    if (raw.w * sx > aw + Epsilon() && raw.w > Epsilon()) {
        sx = aw / raw.w;
        cx = true;
    }
    if (!zero && raw.h * sy > ah + Epsilon() && raw.h > Epsilon()) {
        sy = ah / raw.h;
        cy = true;
    }
    if (planned && ny && !zero && raw.h > Epsilon() &&
        (leaf.topology.stacked_body || static_cast<bool>(leaf.constraints.outer[T]) != static_cast<bool>(leaf.constraints.outer[B])))
        sy = ah / raw.h;
    if (leaf.topology.center_x && !preserve) sx = centered_scale(sx, x1, x2);
    if (zero)
        sy = 1;
    else if (!subtree_aspect) {
        const float tx = original.w > Epsilon() ? sx * raw.w / original.w : sx,
                    ty = original.h > Epsilon() ? sy * raw.h / original.h : sy;
        if (tx > ty * config.aspect_limit) {
            sx *= ty * config.aspect_limit / tx;
            cx = ax = true;
        } else if (ty > tx * config.aspect_limit) {
            sy *= tx * config.aspect_limit / ty;
            cy = ay = true;
        }
    }
    const float nw = raw.w * sx;
    float nh = raw.h * sy;
    const float bx = box.x + box.w * (raw.x - normalization_frame.x) / normalization_frame.w,
                by = ny && !zero ? ct + (cb - ct) * (raw.y - normalization_frame.y) / normalization_frame.h
                                 : box.y + box.h * (raw.y - range.y) / range.h;
    float x = ax || leaf.topology.center_x ? centered(true, sx, nw, x1, x2)
              : cx               ? x1 + (aw - nw) / 2
                                 : std::max(x1, std::min(bx, x2 - nw));
    float y = ay   ? centered(false, sy, nh, y1, y2)
              : cy ? y1 + (ah - nh) / 2
                   : std::max(y1, std::min(by, y2 - nh));
    // Crop by the symmetric source minimum, but keep real exterior
    // whitespace absolute. Put unused body room toward the contact.
    if (planned && ny && !zero && !ay) {
        if (leaf.constraints.outer[T] && !leaf.constraints.outer[B]) y = y1;
        else if (leaf.constraints.outer[B] && !leaf.constraints.outer[T]) y = y2 - nh;
    }
    if (zero && !preserve) {
        const auto& padding = leaf.placement.zero_padding;
        y = ct + padding[T] + (cb - ct - padding[T] - padding[B]) / 2 - raw.h / 2;
    }
    float absorbed_top = 0, absorbed_bottom = 0;
    if (absorb_slack && planned && leaf.placement.slack_allocation && ny && !zero && raw.h > Epsilon()) {
        const auto& offer = *leaf.placement.slack_allocation;
        const float top_slack = std::max(0.0f, leaf.placement.allocation.y - offer.y),
                    bottom_slack = std::max(0.0f, offer.y + offer.h - leaf.placement.allocation.y - leaf.placement.allocation.h);
        if (leaf.placement.slack_anchor) {
            if (leaf.constraints.outer[T] && !leaf.constraints.outer[B])
                y = leaf.placement.slack_anchor->y;
            else if (leaf.constraints.outer[B] && !leaf.constraints.outer[T])
                y = leaf.placement.slack_anchor->y + leaf.placement.slack_anchor->h - nh;
        }
        const float top_limit = offer.y + leaf.constraints.reserved[T] * unit + pad.top,
                    bottom_limit = offer.y + offer.h - leaf.constraints.reserved[B] * unit - pad.bottom,
                    extra_top = !leaf.constraints.outer[T] && top_slack > SlackEpsilon()
                                    ? std::max(0.0f, y - top_limit) : 0,
                    extra_bottom = !leaf.constraints.outer[B] && bottom_slack > SlackEpsilon()
                                       ? std::max(0.0f, bottom_limit - y - nh) : 0,
                    total_extra = extra_top + extra_bottom;
        if (total_extra > Epsilon()) {
            const float maximum = !subtree_aspect && original.w > Epsilon() && original.h > Epsilon()
                                      ? nw / original.w * config.aspect_limit * original.h
                                      : std::numeric_limits<float>::infinity(),
                        fraction = std::min(1.0f, std::max(0.0f, maximum - nh) / total_extra);
            absorbed_top = extra_top * fraction;
            absorbed_bottom = extra_bottom * fraction;
            if (absorbed_top + absorbed_bottom > Epsilon()) {
                if (absorbed_top > Epsilon()) {
                    const float old_bottom = box.y + box.h;
                    box.y = offer.y;
                    box.h = old_bottom - box.y;
                    y1 = std::min(y1, top_limit + std::max(0.0f, pad.distance_top - leaf.constraints.reserved[T] * unit));
                }
                if (absorbed_bottom > Epsilon()) {
                    box.h = offer.y + offer.h - box.y;
                    y2 = std::max(y2, bottom_limit - std::max(0.0f, pad.distance_bottom - leaf.constraints.reserved[B] * unit));
                }
                y -= absorbed_top;
                nh += absorbed_top + absorbed_bottom;
                sy = nh / raw.h;
            }
        }
    }
    float weight = leaf.placement.reference_weight;
    if (reference_phase) {
        weight = 1;
        if (!preserve)
            for (float ratio : leaf.placement.ratios) weight *= Weight(ratio);
        float inherited = planned ? 1 : Area(leaf.placement.allocation);
        if (planned)
            for (float ratio : leaf.placement.ratios) inherited *= ratio;
        const float actual = std::max(0.0f, sx * sy);
        if (!zero && !preserve)
            weight *= Weight(inherited > Epsilon() ? actual / inherited : actual);
        else if (zero && !preserve && box.w > Epsilon())
            weight *= Weight(std::max(0.0f, sx / box.w));
        if (leaf.placement.capsule_adjusted && std::abs(leaf.placement.capsule_ratio - 1) > Epsilon())
            weight *= config.capsule_weight_area * std::sqrt(leaf.placement.capsule_ratio) + config.capsule_weight_base;
    }
    Sides requested{}, insets{};
    const Sides gaps = {std::max(0.0f, y - box.y), std::max(0.0f, box.y + box.h - y - nh),
                        std::max(0.0f, x - box.x), std::max(0.0f, box.x + box.w - x - nw)};
    for (int side = 0; side < 4; ++side) {
        requested[side] = leaf.constraints.coefficients[side] * DistanceWidth() * weight;
        insets[side] = requested[side] > 0 ? std::max(0.0f, requested[side] - gaps[side]) : requested[side];
    }
    const float rigid_y = y;
    float w = std::max(0.0f, nw - insets[L] - insets[R]), h = std::max(0.0f, nh - insets[T] - insets[B]);
    x += insets[L];
    y += insets[T];
    if (zero && !preserve) {
        // Zero-segment placement ignores source vertical whitespace.
        // Retreat may translate the skeleton, never flatten it.
        const float top = leaf.placement.segment_space[T] ? -std::numeric_limits<float>::infinity()
                                                : std::max(y1, box.y + std::max(0.0f, requested[T])),
                    bottom = leaf.placement.segment_space[B] ? std::numeric_limits<float>::infinity()
                                                   : std::min(y2, box.y + box.h - std::max(0.0f, requested[B]));
        h = nh;
        y = bottom - top >= h ? std::max(top, std::min(rigid_y, bottom - h)) : rigid_y;
    }
    if (leaf.topology.center_x && !preserve && raw.w > Epsilon()) {
        const float left = std::max(x1, box.x + std::max(0.0f, requested[L])) + std::min(0.0f, requested[L]),
                    right = std::min(x2, box.x + box.w - std::max(0.0f, requested[R])) - std::min(0.0f, requested[R]);
        w = raw.w * centered_scale(w / raw.w, left, right);
    }
    if (!subtree_aspect && !zero && original.w > Epsilon() && original.h > Epsilon()) {
        const float tx = w / original.w, ty = h / original.h;
        if (tx > ty * config.aspect_limit) {
            w = ty * config.aspect_limit * original.w;
            x = centered(true, raw.w > Epsilon() ? w / raw.w : sx, w,
                         std::max(x1, box.x + std::max(0.0f, requested[L])),
                         std::min(x2, box.x + box.w - std::max(0.0f, requested[R])));
        } else if (ty > tx * config.aspect_limit) {
            const float limited = tx * config.aspect_limit * original.h,
                        top = std::max(y1, box.y + std::max(0.0f, requested[T])),
                        bottom = std::min(y2, box.y + box.h - std::max(0.0f, requested[B]));
            float anchored = centered(false, raw.h > Epsilon() ? limited / raw.h : sy, limited, top, bottom);
            if (absorbed_top + absorbed_bottom > Epsilon()) {
                if (absorbed_top > Epsilon() && absorbed_bottom <= Epsilon())
                    anchored = y + h - limited;
                else if (absorbed_bottom > Epsilon() && absorbed_top <= Epsilon())
                    anchored = y;
                else
                    anchored = y + (h - limited) / 2;
            }
            y = std::max(top, std::min(anchored, bottom - limited));
            h = limited;
        }
    }
    if (leaf.topology.center_x && !preserve) {
        // Keep the transformed RANGE center on the column center.
        // Fit by reducing scale, never by shifting this center away.
        x = centered(true, raw.w > Epsilon() ? w / raw.w : sx, w, x1, x2);
    }
    const float fx = raw.w > Epsilon() ? w / raw.w : sx, fy = raw.h > Epsilon() ? h / raw.h : sy;
    leaf.placement.transform = {x - fx * raw.x, y - fy * raw.y, fx, fy};
    leaf.placement.weight = weight;
    leaf.placement.fitted_bounds = {x, y, w, h};
    leaf.placement.fitted = true;
    leaf.placement.drawable = !((raw.w > Epsilon() && w <= Epsilon()) || (raw.h > Epsilon() && h <= Epsilon()));
    leaf.placement.draw_transform = leaf.placement.transform;
}

auto Jianzi::LayoutEngine::Evaluation::FittedRange(const Item& item) const -> std::optional<BoundingBox> {
    if (item.op == Operation::Capsule) return FittedRange(*item.first);
    if (item.op == Operation::Leaf) {
        if (!item.placement.fitted) return std::nullopt;
        const auto& r = item.source->glyph->range;
        const auto start = item.placement.transform.Apply(Point2f{r.x, r.y});
        return BoundingBox{start.x, start.y, item.placement.transform.sx * r.w, item.placement.transform.sy * r.h};
    }
    const auto a = FittedRange(*item.first), b = FittedRange(*item.second);
    if (!a) return b;
    if (!b) return a;
    const float x = std::min(a->x, b->x), y = std::min(a->y, b->y);
    return BoundingBox{x, y, std::max(a->x + a->w, b->x + b->w) - x,
                            std::max(a->y + a->h, b->y + b->h) - y};
}

auto Jianzi::LayoutEngine::Evaluation::ShiftPlacedTree(Item& item, float dx) -> void {
    item.placement.allocation.x += dx;
    if (item.op != Operation::Leaf) {
        ShiftPlacedTree(*item.first, dx);
        ShiftPlacedTree(*item.second, dx);
    } else if (item.placement.fitted) {
        item.placement.transform.tx += dx;
        item.placement.fitted_bounds.x += dx;
    }
}

auto Jianzi::LayoutEngine::Evaluation::Place(Item& item) -> void {
    if (item.op == Operation::Leaf) {
        Fit(item);
        return;
    }
    if (item.op == Operation::Capsule) {
        auto& host = *item.first;
        Fit(host, &item == root && (!subtree_aspect || (scope_width == 1 && scope_height == 1)));
        const auto& cap = host.placement.adjusted_capsule ? *host.placement.adjusted_capsule : *host.source->glyph->capsule;
        if (host.placement.fitted) {
            const auto tl = host.placement.transform.Apply(cap.tl), br = host.placement.transform.Apply(cap.br);
            const BoundingBox box{tl.x, tl.y, std::max(0.0f, br.x - tl.x), std::max(0.0f, br.y - tl.y)};
            const float before = Area(item.second->placement.allocation);
            auto ratios = item.second->placement.ratios;
            ratios.push_back(before > Epsilon() ? Area(box) / before : 1);
            // Include host placement/centering whitespace, not just the
            // distance inside its transformed original range frame.
            const Sides edges{0, 1, 0, 1}, cap_edges{tl.y, br.y, tl.x, br.x};
            const auto exposed = CapsuleExposed(host);
            for (int side = 0; side < 4; ++side)
                if (host.constraints.outer[side] && exposed[side]) {
                    const float boundary = edges[side];
                    const float credit = std::max(
                        0.0f, side == T || side == L ? cap_edges[side] - boundary : boundary - cap_edges[side]);
                    for (auto* leaf : item.second->topology.faces[side]) {
                        leaf->placement.exterior_credit[side] = credit;
                    }
                }
            Distribute(*item.second, box, ratios);
            Place(*item.second);
        }
    } else {
        Place(*item.first);
        Place(*item.second);
        if (item.topology.center_group) {
            const auto range = FittedRange(item);
            if (!range) return;
            const float dx = item.placement.allocation.x + item.placement.allocation.w / 2 - range->x - range->w / 2;
            ShiftPlacedTree(*item.first, dx);
            ShiftPlacedTree(*item.second, dx);
            item.placement.center_shift = dx;
        }
    }
}

auto Jianzi::LayoutEngine::Evaluation::Emit(const Item& item, std::vector<float>& center_shifts) -> void {
    if (item.op != Operation::Leaf) {
        const auto shift = item.placement.center_shift;
        if (shift) center_shifts.push_back(*shift);
        Emit(*item.first, center_shifts);
        // Capsule content is only placed if the host's frame could be fitted.
        if (item.op != Operation::Capsule || item.first->placement.fitted)
            Emit(*item.second, center_shifts);
        if (shift) center_shifts.pop_back();
        return;
    }

    if (!item.placement.drawable) return;
    const auto& glyph = *item.source->glyph;
    if (glyph.fixed_outline) {
        output.outline.insert(output.outline.end(), glyph.outline.begin(), glyph.outline.end());
        return;
    }

    const auto& placed = item.placement;
    const auto& source = placed.capsule_adjusted ? placed.adjusted : glyph.strokes;
    for (auto stroke : source) {
        stroke.width *= placed.weight;
        for (auto& vertex : stroke.vertice) {
            vertex.pt = placed.draw_transform.Apply(vertex.pt);
            // Preserve the old rounding order: fit the point, then add each
            // enclosing column's shift from innermost to outermost.
            for (auto shift = center_shifts.rbegin(); shift != center_shifts.rend(); ++shift)
                vertex.pt.x += *shift;
        }
        output.strokes.push_back(std::move(stroke));
    }
}

}  // namespace qin
