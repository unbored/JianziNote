#include "JianziLayoutEngine.hpp"
#include <cstring>

namespace qin {

auto Jianzi::LayoutEngine::Evaluation::Solve() -> void {
    output.diagnostics.clear();
    output.aspect_unresolved = false;
    for (auto& item : items) {
        item->placement.fitted = item->placement.drawable = false;
        item->placement.center_shift.reset();
        item->ink.placed_ink.reset();
        item->ink.placed_ink_checked = false;
    }
    Distribute(*root, subtree_aspect && aspect_scope == root ? ScopeFrame() : BoundingBox{});
    Place(*root);
}

auto Jianzi::LayoutEngine::Evaluation::EvaluatePhase() -> void {
    absorb_slack = false;
    for (auto& item : items) {
        item->placement.slack_anchor.reset();
        item->placement.stack_anchor.reset();
    }
    Solve();
    bool has_slack = false;
    for (auto& item : items) {
        if (item->placement.stack_offer) item->placement.stack_anchor = item->placement.allocation;
        has_slack |= item->placement.stack_offer.has_value();
        if (item->placement.fitted) item->placement.slack_anchor = item->placement.fitted_bounds;
        if (!item->placement.vertical_slot || !item->constraints.active_y || item->base <= 0 || !item->placement.slack_allocation) continue;
        const auto& offer = *item->placement.slack_allocation;
        has_slack |= (!item->constraints.outer[T] && item->placement.allocation.y > offer.y + SlackEpsilon()) ||
                     (!item->constraints.outer[B] && item->placement.allocation.y + item->placement.allocation.h < offer.y + offer.h - SlackEpsilon());
    }
    if (has_slack) {
        absorb_slack = true;
        Solve();
    }
}

auto Jianzi::LayoutEngine::Evaluation::InkBounds(Item& leaf, bool original) -> const Bounds* {
    if (!renderer || leaf.source->glyph->fixed_outline) return nullptr;
    auto& cached = original ? leaf.ink.source_ink : leaf.ink.placed_ink;
    auto& checked = original ? leaf.ink.source_ink_checked : leaf.ink.placed_ink_checked;
    if (checked) return cached ? &*cached : nullptr;
    checked = true;
    const auto& transform = leaf.placement.transform;
    const std::array<float, 5> key{transform.tx, transform.ty, transform.sx, transform.sy, leaf.placement.weight};
    // Per-leaf samples use the actual float transform; adjusted skeleton
    // changes clear the history before it can be reused.
    auto& samples = leaf.ink.samples;
    constexpr std::size_t SampleLimit = 32;
    if (!original) {
        auto index = samples.size() < SampleLimit ? samples.size() : leaf.ink.next_sample;
        for (std::size_t i = 0; i < samples.size(); ++i) {
            index = index == 0 ? samples.size() - 1 : index - 1;
            if (std::memcmp(key.data(), samples[index].key.data(), key.size() * sizeof(float)) == 0) {
                cached = samples[index].bounds;
                return cached ? &*cached : nullptr;
            }
        }
    }
    const auto& strokes = original || !leaf.placement.capsule_adjusted ?
                          leaf.source->glyph->strokes : leaf.placement.adjusted;
    const auto bounds = renderer->Measure(strokes, measure_scratch, original ? nullptr : &transform,
                                          leaf.placement.weight);
    // An unusable trial cannot contribute whitespace.
    if (bounds && *bounds.GetValue()) cached = Bounds{**bounds.GetValue(), false};
    if (!original) {
        if (samples.size() < SampleLimit)
            samples.push_back({key, cached});
        else {
            samples[leaf.ink.next_sample] = {key, cached};
            leaf.ink.next_sample = (leaf.ink.next_sample + 1) % SampleLimit;
        }
    }
    return cached ? &*cached : nullptr;
}

auto Jianzi::LayoutEngine::Evaluation::FlatNeed() const -> double {
    double needed = 1;
    for (const auto& entry : items) {
        const auto& leaf = *entry;
        if (leaf.op != Operation::Leaf || !leaf.placement.fitted || leaf.source->glyph->fixed_outline || !leaf.base) continue;
        const auto& original = leaf.original.box;
        const double sx = original.w > Epsilon() ? leaf.placement.fitted_bounds.w / original.w : leaf.placement.transform.sx,
                     sy = original.h > Epsilon() ? leaf.placement.fitted_bounds.h / original.h : leaf.placement.transform.sy;
        if (sy > Epsilon()) needed = std::max(needed, sx / sy / config.aspect_limit);
    }
    return needed;
}

auto Jianzi::LayoutEngine::Evaluation::ConsumeExteriorWhitespace() -> bool {
    if (!renderer || config.normalization_scale <= 0) return false;
    const float top = config.normalization_ty, bottom = top + config.normalization_scale;
    const auto contained = [&](const Bounds* bounds) {
        if (!bounds) return false;
        const auto& b = bounds->box;
        return std::isfinite(b.y) && std::isfinite(b.h) && b.y >= top - 1e-6f && b.y + b.h <= bottom + 1e-6f;
    };
    std::vector<Item*> guards, eligible;
    for (const auto& entry : items) {
        auto& leaf = *entry;
        if (leaf.op != Operation::Leaf || !leaf.placement.fitted || leaf.source->glyph->fixed_outline || !contained(InkBounds(leaf))) continue;
        guards.push_back(&leaf);
        if (leaf.base > 0 && contained(InkBounds(leaf, true))) eligible.push_back(&leaf);
    }
    Item* previous_violation = nullptr;
    const auto safe = [&]() {
        for (const auto& entry : items) {
            const auto& leaf = *entry;
            if (leaf.op != Operation::Leaf || !leaf.placement.fitted || leaf.source->glyph->fixed_outline) continue;
            if (leaf.placement.fitted_bounds.w <= Epsilon() || (leaf.base > 0 && leaf.placement.fitted_bounds.h <= Epsilon())) return false;
        }
        if (previous_violation && !contained(InkBounds(*previous_violation))) return false;
        for (auto* leaf : guards) {
            if (leaf == previous_violation) continue;
            if (!contained(InkBounds(*leaf))) {
                previous_violation = leaf;
                return false;
            }
        }
        return true;
    };
    struct Direction { Item* leaf; int side; float gap, before; };
    bool changed = false;
    for (int round = 0; round < 4; ++round) {
        const double before_need = FlatNeed();
        if (before_need <= 1 + AspectTolerance()) break;
        std::vector<Direction> directions;
        for (auto* leaf : eligible) {
            const auto* ink = InkBounds(*leaf);
            if (!ink) continue;
            for (int side : {T, B}) {
                if (!leaf->constraints.outer[side] || leaf->constraints.inherited_outer[side]) continue;
                const float gap = side == T ? ink->box.y - top : bottom - ink->box.y - ink->box.h;
                if (gap > 1e-6f) directions.push_back({leaf, side, gap, leaf->limits.exterior_release[side]});
            }
        }
        if (directions.empty()) break;
        const auto evaluate = [&](double factor) {
            for (const auto& d : directions) d.leaf->limits.exterior_release[d.side] = static_cast<float>(d.before + d.gap * factor);
            EvaluatePhase();
        };
        const auto test = [&](double factor) {
            evaluate(factor);
            return safe();
        };
        double low = 0, high = 2;
        if (test(high)) {
            low = high;
            while (high < 16 && FlatNeed() > 1 + AspectTolerance()) {
                high *= 2;
                if (!test(high)) break;
                low = high;
            }
        }
        if (low != high) for (int i = 0; i < 20; ++i) {
            const double middle = (low + high) / 2;
            if (test(middle)) low = middle; else high = middle;
        }
        test(low);
        const double after_need = FlatNeed();
        if (low < 1e-6 || after_need >= before_need - 1e-6) { test(0); break; }
        if (after_need <= 1 + AspectTolerance() * .25) {
            double left = 0, right = low;
            for (int i = 0; i < 20; ++i) {
                const double middle = (left + right) / 2;
                evaluate(middle);
                if (FlatNeed() <= 1 + AspectTolerance() * .25 && safe()) right = middle; else left = middle;
            }
            low = right;
            test(low);
        }
        changed = true;
    }
    return changed;
}

auto Jianzi::LayoutEngine::Evaluation::SolveAspectPhase() -> void {
    if (!subtree_aspect) { EvaluatePhase(); return; }
    struct Candidate {
        double worst = std::numeric_limits<double>::infinity();
        float width = 1, height = 1;
        std::vector<float> caps;
        std::vector<Sides> releases;
    };
    std::optional<Candidate> best;
    bool converged = false;
    for (int attempt = 0; attempt < 48; ++attempt) {
        EvaluatePhase();
        double width = 1, worst = 1;
        std::vector<std::pair<Item*, double>> heights;
        for (const auto& entry : items) {
            auto& leaf = *entry;
            if (leaf.op != Operation::Leaf || !leaf.placement.fitted || leaf.source->glyph->fixed_outline || leaf.base == 0 || !leaf.topology.aspect_owner)
                continue;
            const auto& original = leaf.original.box;
            const double sx = original.w > Epsilon() ? leaf.placement.fitted_bounds.w / original.w : leaf.placement.transform.sx,
                         sy = original.h > Epsilon() ? leaf.placement.fitted_bounds.h / original.h : leaf.placement.transform.sy;
            if (sx <= Epsilon() || sy <= Epsilon()) { worst = std::numeric_limits<double>::infinity(); continue; }
            const double ratio = sx / sy;
            worst = std::max({worst, ratio / config.aspect_limit, 1 / (ratio * config.aspect_limit)});
            if (ratio > config.aspect_limit * (1 + AspectTolerance()))
                width = std::min(width, config.aspect_limit / ratio);
            if (ratio * config.aspect_limit < 1 - AspectTolerance()) {
                const auto found = std::find_if(heights.begin(), heights.end(),
                    [&](const auto& pair) { return pair.first == leaf.topology.aspect_owner; });
                if (found == heights.end()) heights.push_back({leaf.topology.aspect_owner, ratio * config.aspect_limit});
                else found->second = std::min(found->second, ratio * config.aspect_limit);
            }
        }
        if (width < 1 && ConsumeExteriorWhitespace()) { best.reset(); continue; }
        if (!best || worst < best->worst) {
            Candidate candidate{worst, scope_width, scope_height, {}, {}};
            for (const auto& item : items) {
                candidate.caps.push_back(item->limits.aspect_height);
                candidate.releases.push_back(item->limits.exterior_release);
            }
            best = std::move(candidate);
        }
        if (width == 1 && heights.empty() && std::isfinite(worst)) { converged = true; break; }
        if (attempt == 47) break;
        bool changed = false;
        if (width < 1) {
            const float next = static_cast<float>(std::max(.02, scope_width * width));
            if (next < scope_width - Epsilon()) { scope_width = next; changed = true; }
        }
        bool compact = false;
        for (const auto& pair : heights) {
            auto* owner = pair.first;
            auto& value = owner == aspect_scope ? scope_height : owner->limits.aspect_height;
            const float next = static_cast<float>(std::max(.02, value * pair.second));
            if (next < value - Epsilon()) { value = next; changed = true; }
            compact |= owner != aspect_scope;
        }
        // Keep the current segment unit while removing released row
        // space; do not refill it by enlarging every other component.
        if (compact && aspect_scope->placement.applied_plan) {
            const auto& plan = *aspect_scope->placement.applied_plan;
            const float wanted = RequiredHeight(*aspect_scope, plan.unit, plan.segments, true),
                        current = aspect_scope->placement.allocation.h;
            if (current > Epsilon() && wanted < current - Epsilon()) {
                const float next = std::max(.02f, scope_height * wanted / current);
                changed |= next < scope_height - Epsilon();
                scope_height = next;
            }
        }
        if (!changed) break;
    }
    if (!converged && best) {
        scope_width = best->width;
        scope_height = best->height;
        for (size_t i = 0; i < items.size(); ++i) {
            items[i]->limits.aspect_height = best->caps[i];
            items[i]->limits.exterior_release = best->releases[i];
        }
        EvaluatePhase();
    }
    // A tiny final residual can straddle the float/double stopping
    // threshold. Do not report numerical noise as an infeasible layout.
    if (!converged && best && best->worst <= 1 + 10 * AspectTolerance()) converged = true;
    if (!converged) {
        output.aspect_unresolved = true;
        Warn(LayoutDiagnosticCode::AspectUnresolved, "Subtree aspect constraints cannot all be satisfied with the required retreat and rigid spacing; adjust the composition or aspect limit.");
    }
}

auto Jianzi::LayoutEngine::Evaluation::HasDegenerateGeometry() const -> bool {
    for (const auto& entry : items) {
        const auto& leaf = *entry;
        if (leaf.op != Operation::Leaf || !leaf.placement.fitted || leaf.source->glyph->fixed_outline || leaf.original.empty) continue;
        if ((leaf.original.box.w > Epsilon() && leaf.placement.fitted_bounds.w <= Epsilon()) ||
            (leaf.base > 0 && leaf.original.box.h > Epsilon() && leaf.placement.fitted_bounds.h <= Epsilon())) return true;
    }
    return false;
}

}  // namespace qin
