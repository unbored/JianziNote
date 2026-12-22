#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include "JianziGlyph.hpp"
#include "Transform.hpp"
#include "StrokeDescRenderer.hpp"

namespace qin {

struct Jianzi::LayoutEngine::Evaluation {
    enum Side { T, B, L, R };
    using Sides = std::array<float, 4>;
    struct Bounds {
        BoundingBox box;
        bool empty = true;
    };
    struct Padding {
        float top = 0, bottom = 0, distance_top = 0, distance_bottom = 0;
        float body_ratio = 1;
    };
    struct VerticalPlan {
        float unit = 0;
        int segments = 0;
        std::optional<BoundingBox> elastic_offer;
    };
    struct Item {
        const Node* source = nullptr;
        Operation op = Operation::Leaf;
        Item *first = nullptr, *second = nullptr;
        Bounds original;
        BorderFlags flags;
        int base = 0, effective = 0;
        float max_width = 0;
        struct Topology {
            std::array<std::vector<Item*>, 4> faces;
            bool center_x = false, center_group = false, stacked_body = false;
            std::optional<float> center_margin;
            Item* aspect_owner = nullptr;
        } topology;
        struct Constraints {
            Sides reserved{}, coefficients{}, outer{}, margins{};
            Sides inherited_outer{};
            bool active_x = false, active_y = false;
            int base_tree = -1, extra = 0, above = 0;
        } constraints;
        struct Limits {
            Sides exterior_release{};
            float aspect_height = 1;
        } limits;
        struct Ink {
            std::optional<Bounds> source_ink, placed_ink;
            bool source_ink_checked = false;
            bool placed_ink_checked = false;
            struct Sample {
                std::array<float, 5> key;
                std::optional<Bounds> bounds;
            };
            std::vector<Sample> samples;
            std::size_t next_sample = 0;

            void InvalidatePlaced() {
                placed_ink.reset();
                placed_ink_checked = false;
                samples.clear();
                next_sample = 0;
            }
        } ink;
        struct Placement {
            BoundingBox allocation;
            Transform transform, draw_transform;
            bool drawable = false;
            std::optional<float> center_shift;
            bool fitted = false;
            Padding padding;
            std::vector<float> ratios;
            float reference_weight = 1, weight = 1;
            Sides exterior_credit{};
            Sides segment_space{}, zero_padding{};
            BoundingBox fitted_bounds;
            std::optional<BoundingBox> slack_allocation, slack_anchor;
            std::optional<BoundingBox> stack_offer, stack_anchor;
            std::vector<Stroke> adjusted;
            std::optional<Capsule> adjusted_capsule;
            float capsule_ratio = 1;
            bool capsule_adjusted = false;
            std::optional<VerticalPlan> vertical_slot;
            float reference_entry_weight = 1;
            std::optional<VerticalPlan> applied_plan;
        } placement;
    };
    struct Relation {
        Item* node;
        int side_a, side_b;
        std::vector<Item*> first, second;
        bool capsule = false, horizontal = false, wall = false;
        BottomAvoidance wall_mode = BottomAvoidance::Segment;
    };
    const Layout& config;
    bool render;
    const StrokeDescRenderer* renderer;
    std::vector<std::unique_ptr<Item>> items;
    std::vector<Relation> relations;
    LayoutOutput output;
    std::string error;
    Item* root = nullptr;
    bool absorb_slack = false;
    bool reference_phase = true;
    bool subtree_aspect = true;
    Item* aspect_scope = nullptr;
    float scope_width = 1, scope_height = 1;
    StrokeDescRenderer::MeasureScratch measure_scratch;

    float DistanceWidth() const { return reference_phase ? 0 : config.border_width; }
    static float Epsilon() { return 1e-9f; }
    static float SlackEpsilon() { return 1e-7f; }
    // Aspect comparisons use a separate tolerance from geometry.
    static double AspectTolerance() { return 1e-6; }
    static float Area(const BoundingBox& box) { return std::max(0.0f, box.w) * std::max(0.0f, box.h); }
    static bool Horizontal(Operation op) { return op == Operation::Horizontal || op == Operation::HorizontalGap || op == Operation::Side; }

    void Warn(LayoutDiagnosticCode code, std::string message);
    BoundingBox ScopeFrame() const;
    void AssignAspectOwners(Item& item, Item* owner = nullptr);
    static bool Flag(const BorderFlags& f, int side);
    static void SetFlag(BorderFlags& f, int side, BottomAvoidance mode = BottomAvoidance::Segment);
    static void Add(std::vector<Item*>& into, const std::vector<Item*>& from);
    static Bounds Envelope(const std::vector<Stroke>& strokes, const Capsule* cap,
                           const std::vector<PathData>* outline = nullptr);
    float Weight(float ratio) const;
    static std::array<bool, 4> CapsuleExposed(const Item& host);
    void InheritCapsuleExterior(Item& item);
    void MarkColumnCenters(Item& item, bool centered = false,
                           std::optional<float> shared_margin = std::nullopt);
    void CollectVerticalAtoms(Item& item, std::vector<Item*>& atoms);
    void MarkStackBodies(Item& item);
    Item* Build(const Node& source);
    int SegmentCount(std::int64_t value);
    int Measure(Item& item);
    void CollectAtoms(Item& item, std::vector<Item*>& atoms);
    float RequiredHeight(const Item& item, float unit, int segments, bool skip_self = false) const;
    std::optional<VerticalPlan> MakeVerticalPlan(Item& item, const BoundingBox& box, bool allow_atom = false);
    Sides ZeroPadding(const Item& item, float inherited) const;
    void Distribute(Item& item, BoundingBox box, const std::vector<float>& ratios = {}, bool provisional = false,
                    std::optional<VerticalPlan> plan = std::nullopt,
                    std::optional<float> zero_inherited = std::nullopt);
    bool Overlap(const Item& a, const Item& b, bool horizontal);
    static bool NeedsSegmentConflict(const Item& a, const Item& b, const Relation& relation);
    bool Resolve();
    void Fit(Item& leaf, bool preserve = false);
    std::optional<BoundingBox> FittedRange(const Item& item) const;
    void ShiftPlacedTree(Item& item, float dx);
    void Place(Item& item);
    void Emit(const Item& item, std::vector<float>& center_shifts);
    void Solve();
    void EvaluatePhase();
    const Bounds* InkBounds(Item& leaf, bool original = false);
    double FlatNeed() const;
    bool ConsumeExteriorWhitespace();
    void SolveAspectPhase();
    bool HasDegenerateGeometry() const;
    bool CheckFixedRoot(const Node& node, bool allowed = true);
    Result<LayoutOutput> Run(const Node& source);
};

}  // namespace qin
