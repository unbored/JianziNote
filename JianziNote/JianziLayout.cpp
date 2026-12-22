#include "JianziLayoutEngine.hpp"

namespace qin {

auto Jianzi::LayoutEngine::Evaluation::Run(const Node& source) -> Result<LayoutOutput> {
    if (!CheckFixedRoot(source)) return Result<LayoutOutput>::Failure(
        {JianziErrorCode::InvalidFormula, "A fixed-outline glyph requires nonempty contours and may only be the final root host. Use an ordinary glyph for composition."});
    root = Build(source);
    if (!error.empty()) return Result<LayoutOutput>::Failure({JianziErrorCode::InvalidGeometry, error});
    aspect_scope = root->op == Operation::Capsule && root->first->source->glyph->fixed_outline ? root->second : root;
    AssignAspectOwners(*aspect_scope);
    for (int side = 0; side < 4; ++side)
        for (auto* leaf : root->topology.faces[side]) leaf->constraints.outer[side] = 1;
    InheritCapsuleExterior(*root);
    MarkColumnCenters(*root);
    MarkStackBodies(*root);
    Measure(*root);
    if (!error.empty()) return Result<LayoutOutput>::Failure({JianziErrorCode::InvalidGeometry, error});
    Distribute(*root, {}, {}, true);
    if (!Resolve()) return Result<LayoutOutput>::Failure({JianziErrorCode::InvalidGeometry, error});
    Measure(*root);
    if (!error.empty()) return Result<LayoutOutput>::Failure({JianziErrorCode::InvalidGeometry, error});
    output.segments = root->effective;
    std::array<bool, 4> flags{};
    for (int side = 0; side < 4; ++side)
        for (auto* leaf : root->topology.faces[side]) flags[side] = flags[side] || Flag(leaf->flags, side);
    output.flags = {flags[T], flags[B], flags[L], flags[R]};
    if (flags[B]) {
        output.flags.bottom_mode = BottomAvoidance::Distance;
        for (const auto* leaf : root->topology.faces[B])
            if (leaf->flags.b && leaf->flags.bottom_mode == BottomAvoidance::Segment)
                output.flags.bottom_mode = BottomAvoidance::Segment;
    }
    if (render) {
        if (root->op != Operation::Leaf) {
            // Distance-free reference layout defines widths exactly once.
            SolveAspectPhase();
            for (auto& item : items) item->placement.reference_weight = item->placement.weight;
            reference_phase = false;
            SolveAspectPhase();
        } else {
            output.strokes = source.glyph->strokes;
            output.outline = source.glyph->outline;
        }
    }
    if (render && subtree_aspect && root->op != Operation::Leaf && HasDegenerateGeometry()) {
        Evaluation fallback{config, render, renderer};
        fallback.subtree_aspect = false;
        auto safe = fallback.Run(source);
        if (safe) {
            safe.GetValue()->aspect_fallback = true;
            safe.GetValue()->diagnostics.push_back({LayoutDiagnosticCode::AspectFallback,
                "Subtree layout has insufficient retreat space; local aspect protection was restored to preserve drawable strokes. Adjust the composition or retreat parameters."});
        }
        return safe;
    }
    if (render && root->op != Operation::Leaf) {
        std::vector<float> center_shifts;
        Emit(*root, center_shifts);
    }
    for (const auto& stroke : output.strokes) {
        if (!std::isfinite(stroke.width))
            return Result<LayoutOutput>::Failure(
                {JianziErrorCode::InvalidGeometry, "Layout produced an invalid width."});
        for (const auto& vertex : stroke.vertice)
            if (!std::isfinite(vertex.pt.x) || !std::isfinite(vertex.pt.y))
                return Result<LayoutOutput>::Failure(
                    {JianziErrorCode::InvalidGeometry, "Layout produced invalid coordinates."});
    }
    return Result<LayoutOutput>::Success(std::move(output));
}

Result<Jianzi::LayoutOutput> Jianzi::LayoutEngine::Run(const Node& source, const Layout& config, bool render,
                                                    const StrokeDescRenderer* renderer) {
    Evaluation evaluation{config, render, renderer};
    return evaluation.Run(source);
}

}  // namespace qin
