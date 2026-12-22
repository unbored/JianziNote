#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include "Jianzi.hpp"
#include "StrokeDescRenderer.hpp"

namespace qin {

Result<Jianzi::LayoutOutput> Jianzi::LayoutEngine::Run(const Node& source, const Layout& config, bool render,
                                                    const StrokeDescRenderer* renderer) {
    // All state belongs to this evaluation. Original nodes and the library remain immutable.
    struct Engine {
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
            char op = 0;
            Item *first = nullptr, *second = nullptr;
            std::array<std::vector<Item*>, 4> faces;
            Bounds original;
            BorderFlags flags;
            Sides reserved{}, coefficients{}, outer{}, margins{};
            Sides inherited_outer{}, exterior_credit{};
            Sides segment_space{}, zero_padding{};
            Sides exterior_release{};
            std::optional<Bounds> source_ink, placed_ink;
            bool source_ink_checked = false;
            bool active_x = false, active_y = false, center_x = false, center_group = false, stacked_body = false;
            std::optional<float> center_margin;
            int base = 0, effective = 0, base_tree = -1, extra = 0, above = 0;
            float max_width = 0;
            BoundingBox allocation, transform;
            BoundingBox fitted_bounds;
            std::optional<BoundingBox> slack_allocation, slack_anchor;
            std::optional<BoundingBox> stack_offer, stack_anchor;
            std::vector<float> ratios;
            std::vector<Stroke> adjusted;
            std::optional<Capsule> adjusted_capsule;
            float capsule_ratio = 1;
            bool capsule_adjusted = false, fitted = false;
            Padding padding;
            std::optional<VerticalPlan> vertical_slot;
            float reference_weight = 1, reference_entry_weight = 1, weight = 1;
            Item* aspect_owner = nullptr;
            float aspect_height = 1;
            std::optional<VerticalPlan> applied_plan;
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

        float DistanceWidth() const { return reference_phase ? 0 : config.border_width; }

        static float Epsilon() { return 1e-9f; }
        // Sub-ULP differences from float layout are not usable column slack.
        static float SlackEpsilon() { return 1e-7f; }
        // Layout coordinates are float; comparisons below this relative noise
        // floor can otherwise keep tightening an already satisfied constraint.
        static double AspectTolerance() { return 1e-6; }
        void Warn(std::string message) {
            if (std::find(output.diagnostics.begin(), output.diagnostics.end(), message) == output.diagnostics.end())
                output.diagnostics.push_back(std::move(message));
        }
        BoundingBox ScopeFrame() const {
            return {(1 - scope_width) / 2, (1 - scope_height) / 2, scope_width, scope_height};
        }
        void AssignAspectOwners(Item& item, Item* owner = nullptr) {
            if (item.op) {
                if (!owner && (Horizontal(item.op) || item.op == '*')) owner = &item;
                AssignAspectOwners(*item.first, owner);
                AssignAspectOwners(*item.second, owner);
            } else item.aspect_owner = owner ? owner : &item;
        }
        static float Area(const BoundingBox& box) { return std::max(0.0f, box.w) * std::max(0.0f, box.h); }
        static bool Horizontal(char op) { return op == '&' || op == '|' || op == '<'; }
        static bool Flag(const BorderFlags& f, int side) {
            return side == T ? f.t : side == B ? f.b : side == L ? f.l : f.r;
        }
        static void SetFlag(BorderFlags& f, int side, BottomAvoidance mode = BottomAvoidance::Segment) {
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
        static void Add(std::vector<Item*>& into, const std::vector<Item*>& from) {
            for (auto* leaf : from)
                if (std::find(into.begin(), into.end(), leaf) == into.end()) into.push_back(leaf);
        }
        static Bounds Envelope(const std::vector<Stroke>& strokes, const Capsule* cap,
                               const std::vector<PathData>* outline = nullptr) {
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
        float Weight(float ratio) const {
            return config.weight_area * std::sqrt(std::max(0.0f, ratio)) + config.weight_base;
        }
        static std::array<bool, 4> CapsuleExposed(const Item& host) {
            const auto& cap = *host.source->capsule;
            const auto& box = host.original.box;
            return {host.original.empty || cap.tl.y <= box.y + 1e-7f,
                    host.original.empty || cap.br.y >= box.y + box.h - 1e-7f,
                    host.original.empty || cap.tl.x <= box.x + 1e-7f,
                    host.original.empty || cap.br.x >= box.x + box.w - 1e-7f};
        }
        void InheritCapsuleExterior(Item& item) {
            if (!item.op) return;
            if (item.op == '*') {
                const auto exposed = CapsuleExposed(*item.first);
                for (int side = 0; side < 4; ++side)
                    if (item.first->outer[side] && exposed[side])
                        for (auto* leaf : item.second->faces[side]) {
                            leaf->outer[side] = 1;
                            leaf->inherited_outer[side] = 1;
                        }
            }
            InheritCapsuleExterior(*item.first);
            InheritCapsuleExterior(*item.second);
        }
        void MarkColumnCenters(Item& item, bool centered = false,
                               std::optional<float> shared_margin = std::nullopt) {
            if (!item.op) {
                item.center_x = centered;
                item.center_margin = shared_margin;
                return;
            }
            if (item.op == '*') {
                // The filled host is one external participant. Its contents
                // establish their own alignment inside the transformed capsule.
                item.first->center_x = centered;
                item.first->center_margin = shared_margin;
                MarkColumnCenters(*item.second);
                return;
            }
            if (Horizontal(item.op)) {
                // Center the complete row, without rewriting its internal spacing.
                item.center_group = centered;
                MarkColumnCenters(*item.first);
                MarkColumnCenters(*item.second);
                return;
            }
            const bool center = centered || item.op == '/';
            if (item.op == '/') {
                float minimum = shared_margin.value_or(std::numeric_limits<float>::infinity());
                for (int side : {L, R})
                    for (const auto* leaf : item.faces[side])
                        minimum = std::min(minimum, std::min(leaf->margins[L], leaf->margins[R]));
                if (std::isfinite(minimum)) shared_margin = minimum;
            }
            MarkColumnCenters(*item.first, center, shared_margin);
            MarkColumnCenters(*item.second, center, shared_margin);
        }
        void CollectVerticalAtoms(Item& item, std::vector<Item*>& atoms) {
            if (!item.op || item.op == '*') {
                atoms.push_back(item.op ? item.first : &item);
                return;
            }
            if (Horizontal(item.op)) return;
            CollectVerticalAtoms(*item.first, atoms);
            CollectVerticalAtoms(*item.second, atoms);
        }
        void MarkStackBodies(Item& item) {
            if (!item.op) return;
            if (item.op == '/' || item.op == '^') {
                std::vector<Item*> atoms;
                CollectVerticalAtoms(item, atoms);
                if (atoms.size() > 1)
                    for (auto* leaf : atoms) leaf->stacked_body = true;
            }
            MarkStackBodies(*item.first);
            MarkStackBodies(*item.second);
        }
        Item* Build(const Node& source) {
            items.push_back(std::make_unique<Item>());
            auto* item = items.back().get();
            item->source = &source;
            item->op = source.operation;
            if (!item->op) {
                item->flags = source.flags;
                item->original = Envelope(source.strokes, source.capsule.get(), source.fixed_outline ? &source.outline : nullptr);
                const auto& b = item->original.box;
                const auto& f = source.range;
                item->margins = {std::max(0.0f, b.y - f.y), std::max(0.0f, f.y + f.h - b.y - b.h),
                                 std::max(0.0f, b.x - f.x), std::max(0.0f, f.x + f.w - b.x - b.w)};
                item->base = item->effective = std::max(0, source.segments);
                item->base_tree = item->base;
                for (int side = 0; side < 4; ++side) item->faces[side] = {item};
                for (const auto& stroke : source.strokes) item->max_width = std::max(item->max_width, stroke.width);
                return item;
            }
            item->first = Build(*source.first);
            item->second = Build(*source.second);
            auto *a = item->first, *b = item->second;
            if (item->op == '*' && !a->source->capsule) item->op = '/';
            if (item->op == '*') {
                if (a->op) {
                    error = "Capsule host must be a single glyph.";
                    return item;
                }
                const auto& cap = *a->source->capsule;
                const auto exposed = CapsuleExposed(*a);
                for (int side = 0; side < 4; ++side) {
                    item->faces[side] = a->faces[side];
                    // The host represents the filled capsule in external relations.
                    if (exposed[side])
                        for (const auto* leaf : b->faces[side])
                            if (Flag(leaf->flags, side)) SetFlag(a->flags, side, leaf->flags.bottom_mode);
                    relations.push_back({item,
                                         side,
                                         side,
                                         {a},
                                         b->faces[side],
                                         true,
                                         false,
                                         Flag(cap.border_flags, side),
                                         cap.border_flags.bottom_mode});
                }
            } else {
                const bool horizontal = Horizontal(item->op);
                for (int side = 0; side < 4; ++side) {
                    const bool first = horizontal ? side == L : side == T, second = horizontal ? side == R : side == B;
                    if (!second) Add(item->faces[side], a->faces[side]);
                    if (!first) Add(item->faces[side], b->faces[side]);
                }
                const int sa = horizontal ? R : B, sb = horizontal ? L : T;
                relations.push_back({item, sa, sb, a->faces[sa], b->faces[sb], false, horizontal, false});
            }
            return item;
        }
        int SegmentCount(std::int64_t value) {
            if (value < 0 || value > std::numeric_limits<int>::max()) {
                error = "Composition segment count exceeds the supported range.";
                return 0;
            }
            return static_cast<int>(value);
        }
        int Measure(Item& item) {
            if (!item.op) {
                item.effective = SegmentCount(static_cast<std::int64_t>(item.base) +
                                              static_cast<int>(item.reserved[T] + item.reserved[B]));
                item.extra = item.effective - item.base;
                return item.effective;
            }
            auto& a = *item.first;
            auto& b = *item.second;
            const int ca = Measure(a), cb = Measure(b);
            if (Horizontal(item.op))
                item.effective = std::max(ca, cb);
            else if (item.op == '*' && a.source->fixed_outline)
                item.effective = ca;
            else if (item.op == '*')
                item.effective =
                    SegmentCount(static_cast<std::int64_t>(ca) + std::max(cb, a.source->capsule->v_segments) -
                                 a.source->capsule->v_segments);
            else {
                item.above = ca;
                if (item.op == '^' && a.base_tree > 0 && b.base_tree > 0)
                    item.above = SegmentCount(
                        static_cast<std::int64_t>(std::max(std::min(a.base_tree, b.base_tree),
                                                           static_cast<int>(std::round(b.base_tree * .3f)))) +
                        a.extra);
                item.effective = SegmentCount(static_cast<std::int64_t>(item.above) + cb);
            }
            if (item.base_tree < 0) item.base_tree = item.effective;
            item.extra = std::max(0, item.effective - item.base_tree);
            return item.effective;
        }
        void CollectAtoms(Item& item, std::vector<Item*>& atoms) {
            if (!item.op || item.op == '*') {
                atoms.push_back(item.op ? item.first : &item);
                return;
            }
            CollectAtoms(*item.first, atoms);
            CollectAtoms(*item.second, atoms);
        }
        float RequiredHeight(const Item& item, float unit, int segments, bool skip_self = false) const {
            if (subtree_aspect && !skip_self) unit *= item.aspect_height;
            if (!item.op || item.op == '*') {
                const auto& leaf = item.op ? *item.first : item;
                const auto& p = leaf.padding;
                const float reserved = leaf.reserved[T] + leaf.reserved[B];
                return (std::max(0.0f, segments - reserved) * p.body_ratio + reserved) * unit +
                       p.top + p.bottom + std::max(0.0f, p.distance_top - leaf.reserved[T] * unit) +
                       std::max(0.0f, p.distance_bottom - leaf.reserved[B] * unit);
            }
            const auto& a = *item.first;
            const auto& b = *item.second;
            if (Horizontal(item.op))
                return std::max(RequiredHeight(a, unit, segments), RequiredHeight(b, unit, segments));
            unit *= item.effective > 0 ? static_cast<float>(segments) / item.effective : 1;
            const float ratio = a.effective > 0 ? static_cast<float>(item.above) / a.effective : 1;
            return RequiredHeight(a, unit * ratio, a.effective) + RequiredHeight(b, unit, b.effective);
        }
        std::optional<VerticalPlan> MakeVerticalPlan(Item& item, const BoundingBox& box, bool allow_atom = false) {
            if (item.op == '*' && !allow_atom) return std::nullopt;
            std::vector<Item*> atoms;
            CollectAtoms(item, atoms);
            bool active = false;
            for (const auto* leaf : atoms) {
                if (!leaf->base) return std::nullopt;
                active |= leaf->active_y;
            }
            if (!active) return std::nullopt;
            for (auto* leaf : atoms) {
                const auto& m = leaf->margins;
                const float cropped = leaf->source->range.h - 2 * std::min(m[T], m[B]),
                            frame_height = cropped > Epsilon() ? cropped : leaf->source->range.h;
                const float body_ratio = leaf->stacked_body && leaf->active_y && leaf->original.box.h > Epsilon()
                                           ? leaf->original.box.h / frame_height : 1;
                leaf->padding = {
                    leaf->outer[T] ? std::max(0.0f, m[T] - leaf->exterior_credit[T]) - leaf->exterior_release[T] : 0,
                    leaf->outer[B] ? std::max(0.0f, m[B] - leaf->exterior_credit[B]) - leaf->exterior_release[B] : 0,
                    std::max(0.0f, leaf->coefficients[T] * DistanceWidth() * leaf->reference_weight),
                    std::max(0.0f, leaf->coefficients[B] * DistanceWidth() * leaf->reference_weight), body_ratio};
            }
            if (RequiredHeight(item, 0, item.effective, true) > box.h + Epsilon()) return std::nullopt;
            float low = 0, high = box.h / std::max(1, item.effective);
            for (int i = 0; i < 48 && RequiredHeight(item, high, item.effective, true) <= box.h; ++i) high *= 2;
            for (int i = 0; i < 48; ++i) {
                const float middle = (low + high) / 2;
                if (RequiredHeight(item, middle, item.effective, true) <= box.h)
                    low = middle;
                else
                    high = middle;
            }
            return VerticalPlan{low, item.effective, std::nullopt};
        }
        Sides ZeroPadding(const Item& item, float inherited) const {
            Sides padding{};
            if (!item.op) {
                for (int side : {T, B}) {
                    if (item.segment_space[side]) continue;
                    const float blank = item.outer[side]
                                            ? std::max(0.0f, (item.source->has_range ? item.margins[side]
                                                                                   : config.zero_segment_edge_width) -
                                                                 item.exterior_credit[side])
                                            : 0;
                    padding[side] = item.max_width * inherited + blank;
                }
                return padding;
            }
            if (item.op == '*') return ZeroPadding(*item.first, inherited);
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
        void Distribute(Item& item, BoundingBox box, const std::vector<float>& ratios = {}, bool provisional = false,
                        std::optional<VerticalPlan> plan = std::nullopt,
                        std::optional<float> zero_inherited = std::nullopt) {
            if (subtree_aspect && !provisional) {
                if (&item == aspect_scope && &item != root)
                    box = {box.x + box.w * (1 - scope_width) / 2, box.y + box.h * (1 - scope_height) / 2,
                           box.w * scope_width, box.h * scope_height};
                const float factor = &item == aspect_scope ? 1 : item.aspect_height;
                if (factor < 1) {
                    if (plan) plan->unit *= factor;
                    else { box.y += box.h * (1 - factor) / 2; box.h *= factor; }
                }
            }
            float entry_weight = 1;
            for (float ratio : ratios) entry_weight *= Weight(ratio);
            if (reference_phase) item.reference_entry_weight = entry_weight;
            else entry_weight = item.reference_entry_weight;
            if (!provisional && !plan && item.op) plan = MakeVerticalPlan(item, box);
            const int layout_segments = plan ? plan->segments : item.effective;
            const auto offered = item.aspect_height < 1 ? box : plan && plan->elastic_offer ? *plan->elastic_offer : box;
            if (plan) {
                const float height = RequiredHeight(item, plan->unit, layout_segments, true);
                const auto exterior = [&](int side) {
                    return std::all_of(item.faces[side].begin(), item.faces[side].end(),
                                       [side](const Item* leaf) { return leaf->outer[side] != 0; });
                };
                const bool top = exterior(T), bottom = exterior(B);
                const float spare = std::max(0.0f, box.h - height);
                box.y += top && !bottom ? 0 : bottom && !top ? spare : spare / 2;
                box.h = std::min(box.h, height);
            }
            item.stack_offer.reset();
            if (plan && (item.op == '/' || item.op == '^')) {
                const auto internal = [&](int side) {
                    return std::all_of(item.faces[side].begin(), item.faces[side].end(),
                                       [side](const Item* leaf) { return !leaf->outer[side]; });
                };
                const auto anchor = absorb_slack ? item.stack_anchor : std::nullopt;
                const float top = internal(T) ? std::min(box.y, offered.y) : anchor ? anchor->y : box.y,
                            bottom = internal(B) ? std::max(box.y + box.h, offered.y + offered.h)
                                     : anchor    ? anchor->y + anchor->h
                                                 : box.y + box.h;
                if (top < box.y - SlackEpsilon() || bottom > box.y + box.h + SlackEpsilon()) {
                    item.stack_offer = BoundingBox{box.x, top, box.w, bottom - top};
                    if (absorb_slack) {
                        // Expand a stacked subtree with one local segment unit,
                        // retaining margins, reserved segments and proportions.
                        float low = plan->unit,
                              high = std::max(low, item.stack_offer->h / std::max(1, layout_segments));
                        for (int i = 0; i < 48 && RequiredHeight(item, high, layout_segments) <= item.stack_offer->h; ++i)
                            high *= 2;
                        for (int i = 0; i < 48; ++i) {
                            const float middle = (low + high) / 2;
                            if (RequiredHeight(item, middle, layout_segments) <= item.stack_offer->h)
                                low = middle;
                            else
                                high = middle;
                        }
                        plan->unit = low;
                        box = *item.stack_offer;
                    }
                }
            }
            item.allocation = box;
            item.ratios = ratios;
            item.applied_plan = plan;
            if (!item.op) {
                if (item.base == 0) {
                    const float inherited = zero_inherited.value_or(entry_weight);
                    item.zero_padding = ZeroPadding(item, inherited);
                }
                item.vertical_slot = plan;
                item.slack_allocation = plan ? std::optional<BoundingBox>{{box.x, offered.y, box.w, offered.h}}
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
                const float split = item.op == '<' ? .33f : .5f;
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
            } else if (item.op == '*') {
                if (plan) {
                    a.allocation = box;
                    a.ratios = ratios;
                    a.vertical_slot = plan;
                    a.slack_allocation = BoundingBox{box.x, offered.y, box.w, offered.h};
                } else
                    Distribute(a, box, ratios, provisional);
                const auto& cap = *a.source->capsule;
                const float ratio =
                    !a.source->fixed_outline && a.effective > 0 && item.effective > 0 ? static_cast<float>(a.effective) / item.effective : 1;
                const auto& host = a.original.box;
                const float top = host.y, bottom = host.y + host.h;
                auto adjusted = cap;
                adjusted.tl.y = top + (cap.tl.y - top) * ratio;
                adjusted.br.y = bottom - (bottom - cap.br.y) * ratio;
                if (!provisional) {
                    a.capsule_ratio = ratio;
                    a.capsule_adjusted = true;
                    a.adjusted = a.source->strokes;
                    for (auto& stroke : a.adjusted) {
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
                    a.adjusted_capsule = adjusted;
                }
                const auto& f = a.source->range;
                const Point2f start = a.source->fixed_outline ? adjusted.tl : box * Point2f{(adjusted.tl.x - f.x) / f.w, (adjusted.tl.y - f.y) / f.h},
                              end = a.source->fixed_outline ? adjusted.br : box * Point2f{(adjusted.br.x - f.x) / f.w, (adjusted.br.y - f.y) / f.h};
                descend(b, {start.x, start.y, std::max(0.0f, end.x - start.x), std::max(0.0f, end.y - start.y)},
                        std::nullopt, std::nullopt, true);
            } else if (a.base_tree == 0 || b.base_tree == 0) {
                auto& zero = a.base_tree == 0 ? a : b;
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
                for (const auto* leaf : zero.faces[T]) top_segments = std::max(top_segments, leaf->reserved[T]);
                for (const auto* leaf : zero.faces[B]) bottom_segments = std::max(bottom_segments, leaf->reserved[B]);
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
                            factor = a.effective > 0 ? static_cast<float>(item.above) / a.effective : 1;
                // The stack has consumed eligible spare room as a whole. Do
                // not offer it again to its children for independent growth.
                const VerticalPlan upper{plan->unit * stretch * factor, a.effective, std::nullopt},
                    lower{plan->unit * stretch, b.effective, std::nullopt};
                const float ha = RequiredHeight(a, upper.unit, a.effective),
                            hb = RequiredHeight(b, lower.unit, b.effective);
                const int base_a = item.op == '^' ? std::max(0, item.above - a.extra) : a.base_tree;
                const auto total_base = static_cast<std::int64_t>(base_a) + b.base_tree;
                const float ratio = total_base > 0 ? static_cast<float>(base_a) / total_base : .5f;
                descend(a, {box.x, box.y, box.w, ha}, ratio, upper);
                descend(b, {box.x, box.y + ha, box.w, hb}, 1 - ratio, lower);
            } else {
                const auto total = static_cast<std::int64_t>(item.above) + b.effective;
                const float split = total > 0 ? static_cast<float>(item.above) / total : .5f;
                descend(a, {box.x, box.y, box.w, box.h * split});
                descend(b, {box.x, box.y + box.h * split, box.w, box.h * (1 - split)});
            }
        }
        bool Overlap(const Item& a, const Item& b, bool horizontal) {
            const auto& x = a.allocation;
            const auto& y = b.allocation;
            return horizontal ? std::min(x.y + x.h, y.y + y.h) - std::max(x.y, y.y) > Epsilon()
                              : std::min(x.x + x.w, y.x + y.w) - std::max(x.x, y.x) > Epsilon();
        }
        static bool NeedsSegmentConflict(const Item& a, const Item& b, const Relation& relation) {
            if (relation.capsule)
                return relation.side_b != B || relation.wall_mode != BottomAvoidance::Distance ||
                       b.flags.bottom_mode != BottomAvoidance::Distance;
            return relation.side_a != B || a.flags.bottom_mode != BottomAvoidance::Distance;
        }
        bool Resolve() {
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
                                    a.active_x = true;
                                else
                                    a.active_y = true;
                            }
                            if (x)
                                b.active_x = true;
                            else
                                b.active_y = true;
                            const bool fa = relation.capsule ? relation.wall : Flag(a.flags, relation.side_a),
                                       fb = Flag(b.flags, relation.side_b), conflict = fa && fb;
                            const bool segment_conflict = conflict && NeedsSegmentConflict(a, b, relation),
                                       distance_conflict = conflict && !segment_conflict;
                            if (segment_conflict && !relation.horizontal &&
                                (relation.side_b == T || relation.side_b == B)) {
                                auto& owner = relation.capsule || bs.size() > 1 ? b : a;
                                owner.reserved[&owner == &b ? relation.side_b : relation.side_a] = 1;
                                if (!relation.capsule) {
                                    a.segment_space[relation.side_a] = 1;
                                    b.segment_space[relation.side_b] = 1;
                                }
                            }
                            if (relation.capsule) {
                                const bool vertical = relation.side_b == T || relation.side_b == B;
                                const float coefficient =
                                    relation.wall ? (vertical ? (fb ? (distance_conflict ? 2.0f : 0.0f) : 1.0f)
                                                              : (fb ? 2.0f : 1.0f))
                                                  : 0;
                                b.coefficients[relation.side_b] = std::max(
                                    b.coefficients[relation.side_b], b.base == 0 && vertical ? 0.0f : coefficient);
                            } else {
                                const bool special = relation.node->op == '|';
                                const float coefficient = conflict   ? (relation.horizontal ? 1.0f : 0.0f)
                                                          : fa != fb ? .5f
                                                                     : .25f;
                                a.coefficients[relation.side_a] =
                                    std::max(a.coefficients[relation.side_a], distance_conflict ? 2.0f
                                                                              : special         ? (fa ? 2.0f : 1.0f)
                                                                                                : coefficient);
                                b.coefficients[relation.side_b] = std::max(b.coefficients[relation.side_b],
                                                                           special ? (fb ? 2.0f : 1.0f) : coefficient);
                            }
                        }
                    }
            }
            return true;
        }
        void Fit(Item& leaf, bool preserve = false) {
            if (leaf.source->fixed_outline) {
                leaf.transform = {0, 0, 1, 1};
                leaf.fitted_bounds = leaf.original.box;
                leaf.weight = 1; leaf.fitted = true;
                output.outline.insert(output.outline.end(), leaf.source->outline.begin(), leaf.source->outline.end());
                return;
            }
            const auto& source = leaf.capsule_adjusted ? leaf.adjusted : leaf.source->strokes;
            const Capsule* cap = leaf.adjusted_capsule ? &*leaf.adjusted_capsule : leaf.source->capsule.get();
            const auto envelope = Envelope(source, cap);
            if (envelope.empty) return;
            const auto& raw = envelope.box;
            const auto& original = leaf.original.box;
            auto box = leaf.allocation;
            const auto& range = leaf.source->range;
            const bool planned = !preserve && leaf.vertical_slot.has_value();
            auto margin = root->op && !preserve ? leaf.margins : Sides{};
            const bool nx = leaf.active_x && !preserve, ny = leaf.active_y && !preserve, zero = leaf.base == 0;
            if (zero) margin[T] = margin[B] = 0;
            if (nx) margin[L] = margin[R] = std::min(margin[L], margin[R]);
            if (ny && !zero) margin[T] = margin[B] = std::min(margin[T], margin[B]);
            auto target_margin = margin;
            if (leaf.center_x && leaf.center_margin && !preserve)
                target_margin[L] = target_margin[R] = *leaf.center_margin;
            const auto remaining = [&](int side) { return std::max(0.0f, target_margin[side] - leaf.exterior_credit[side]) - leaf.exterior_release[side]; };
            auto normalization_frame = range;
            if (nx) {
                const float left = leaf.outer[L] && !leaf.inherited_outer[L] ? 0 : margin[L],
                            right = leaf.outer[R] && !leaf.inherited_outer[R] ? 0 : margin[R];
                if (range.w - left - right > Epsilon()) {
                    normalization_frame.x += left;
                    normalization_frame.w -= left + right;
                }
            }
            if (ny && !zero) {
                const float top = planned || leaf.inherited_outer[T] ? margin[T]
                                  : leaf.outer[T]                    ? 0
                                                                     : margin[T],
                            bottom = planned || leaf.inherited_outer[B] ? margin[B]
                                     : leaf.outer[B]                    ? 0
                                                                        : margin[B];
                if (range.h - top - bottom > Epsilon()) {
                    normalization_frame.y += top;
                    normalization_frame.h -= top + bottom;
                }
            }
            const auto& pad = leaf.padding;
            const float unit = planned                       ? leaf.vertical_slot->unit
                               : !zero && leaf.effective > 0 ? box.h / leaf.effective
                                                             : 0,
                        ct = box.y + leaf.reserved[T] * unit +
                             (planned ? pad.top + std::max(0.0f, pad.distance_top - leaf.reserved[T] * unit) : 0),
                        cb = box.y + box.h - leaf.reserved[B] * unit -
                             (planned ? pad.bottom + std::max(0.0f, pad.distance_bottom - leaf.reserved[B] * unit) : 0);
            const float x1 = preserve                  ? original.x
                             : leaf.inherited_outer[L] ? box.x + remaining(L)
                             : leaf.outer[L]           ? std::max(box.x, target_margin[L])
                                                       : box.x,
                        x2 = preserve                  ? original.x + original.w
                             : leaf.inherited_outer[R] ? box.x + box.w - remaining(R)
                             : leaf.outer[R]           ? std::min(box.x + box.w, 1 - target_margin[R])
                                                       : box.x + box.w;
            float y1 = zero && !preserve      ? ct
                       : preserve                ? original.y
                       : planned                 ? ct
                       : leaf.inherited_outer[T] ? ct + remaining(T)
                       : leaf.outer[T]           ? std::max(ct, margin[T] - leaf.exterior_release[T])
                                                 : ct,
                  y2 = zero && !preserve      ? cb
                       : preserve                ? original.y + original.h
                       : planned                 ? cb
                       : leaf.inherited_outer[B] ? cb - remaining(B)
                       : leaf.outer[B]           ? std::min(cb, 1 - margin[B] + leaf.exterior_release[B])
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
                return horizontal && leaf.center_x ? origin : std::max(low, std::min(origin, high - size));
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
                (leaf.stacked_body || static_cast<bool>(leaf.outer[T]) != static_cast<bool>(leaf.outer[B])))
                sy = ah / raw.h;
            if (leaf.center_x && !preserve) sx = centered_scale(sx, x1, x2);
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
            float x = ax || leaf.center_x ? centered(true, sx, nw, x1, x2)
                      : cx               ? x1 + (aw - nw) / 2
                                         : std::max(x1, std::min(bx, x2 - nw));
            float y = ay   ? centered(false, sy, nh, y1, y2)
                      : cy ? y1 + (ah - nh) / 2
                           : std::max(y1, std::min(by, y2 - nh));
            // Crop by the symmetric source minimum, but keep real exterior
            // whitespace absolute. Put unused body room toward the contact.
            if (planned && ny && !zero && !ay) {
                if (leaf.outer[T] && !leaf.outer[B]) y = y1;
                else if (leaf.outer[B] && !leaf.outer[T]) y = y2 - nh;
            }
            if (zero && !preserve) {
                const auto& padding = leaf.zero_padding;
                y = ct + padding[T] + (cb - ct - padding[T] - padding[B]) / 2 - raw.h / 2;
            }
            float absorbed_top = 0, absorbed_bottom = 0;
            if (absorb_slack && planned && leaf.slack_allocation && ny && !zero && raw.h > Epsilon()) {
                const auto& offer = *leaf.slack_allocation;
                const float top_slack = std::max(0.0f, leaf.allocation.y - offer.y),
                            bottom_slack = std::max(0.0f, offer.y + offer.h - leaf.allocation.y - leaf.allocation.h);
                if (leaf.slack_anchor) {
                    if (leaf.outer[T] && !leaf.outer[B])
                        y = leaf.slack_anchor->y;
                    else if (leaf.outer[B] && !leaf.outer[T])
                        y = leaf.slack_anchor->y + leaf.slack_anchor->h - nh;
                }
                const float top_limit = offer.y + leaf.reserved[T] * unit + pad.top,
                            bottom_limit = offer.y + offer.h - leaf.reserved[B] * unit - pad.bottom,
                            extra_top = !leaf.outer[T] && top_slack > SlackEpsilon()
                                            ? std::max(0.0f, y - top_limit) : 0,
                            extra_bottom = !leaf.outer[B] && bottom_slack > SlackEpsilon()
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
                            y1 = std::min(y1, top_limit + std::max(0.0f, pad.distance_top - leaf.reserved[T] * unit));
                        }
                        if (absorbed_bottom > Epsilon()) {
                            box.h = offer.y + offer.h - box.y;
                            y2 = std::max(y2, bottom_limit - std::max(0.0f, pad.distance_bottom - leaf.reserved[B] * unit));
                        }
                        y -= absorbed_top;
                        nh += absorbed_top + absorbed_bottom;
                        sy = nh / raw.h;
                    }
                }
            }
            float weight = leaf.reference_weight;
            if (reference_phase) {
                weight = 1;
                if (!preserve)
                    for (float ratio : leaf.ratios) weight *= Weight(ratio);
                float inherited = planned ? 1 : Area(leaf.allocation);
                if (planned)
                    for (float ratio : leaf.ratios) inherited *= ratio;
                const float actual = std::max(0.0f, sx * sy);
                if (!zero && !preserve)
                    weight *= Weight(inherited > Epsilon() ? actual / inherited : actual);
                else if (zero && !preserve && box.w > Epsilon())
                    weight *= Weight(std::max(0.0f, sx / box.w));
                if (leaf.capsule_adjusted && std::abs(leaf.capsule_ratio - 1) > Epsilon())
                    weight *= config.capsule_weight_area * std::sqrt(leaf.capsule_ratio) + config.capsule_weight_base;
            }
            Sides requested{}, insets{};
            const Sides gaps = {std::max(0.0f, y - box.y), std::max(0.0f, box.y + box.h - y - nh),
                                std::max(0.0f, x - box.x), std::max(0.0f, box.x + box.w - x - nw)};
            for (int side = 0; side < 4; ++side) {
                requested[side] = leaf.coefficients[side] * DistanceWidth() * weight;
                insets[side] = requested[side] > 0 ? std::max(0.0f, requested[side] - gaps[side]) : requested[side];
            }
            const float rigid_y = y;
            float w = std::max(0.0f, nw - insets[L] - insets[R]), h = std::max(0.0f, nh - insets[T] - insets[B]);
            x += insets[L];
            y += insets[T];
            if (zero && !preserve) {
                // Zero-segment placement ignores source vertical whitespace.
                // Retreat may translate the skeleton, never flatten it.
                const float top = leaf.segment_space[T] ? -std::numeric_limits<float>::infinity()
                                                        : std::max(y1, box.y + std::max(0.0f, requested[T])),
                            bottom = leaf.segment_space[B] ? std::numeric_limits<float>::infinity()
                                                           : std::min(y2, box.y + box.h - std::max(0.0f, requested[B]));
                h = nh;
                y = bottom - top >= h ? std::max(top, std::min(rigid_y, bottom - h)) : rigid_y;
            }
            if (leaf.center_x && !preserve && raw.w > Epsilon()) {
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
            if (leaf.center_x && !preserve) {
                // Keep the transformed RANGE center on the column center.
                // Fit by reducing scale, never by shifting this center away.
                x = centered(true, raw.w > Epsilon() ? w / raw.w : sx, w, x1, x2);
            }
            const float fx = raw.w > Epsilon() ? w / raw.w : sx, fy = raw.h > Epsilon() ? h / raw.h : sy;
            leaf.transform = {x - fx * raw.x, y - fy * raw.y, fx, fy};
            leaf.weight = weight;
            leaf.fitted_bounds = {x, y, w, h};
            leaf.fitted = true;
            if ((raw.w > Epsilon() && w <= Epsilon()) || (raw.h > Epsilon() && h <= Epsilon())) return;
            for (auto stroke : source) {
                stroke.width *= weight;
                for (auto& vertex : stroke.vertice) vertex.pt = leaf.transform * vertex.pt;
                output.strokes.push_back(std::move(stroke));
            }
        }
        std::optional<BoundingBox> FittedRange(const Item& item) const {
            if (item.op == '*') return FittedRange(*item.first);
            if (!item.op) {
                if (!item.fitted) return std::nullopt;
                const auto& r = item.source->range;
                const auto start = item.transform * Point2f{r.x, r.y};
                return BoundingBox{start.x, start.y, item.transform.w * r.w, item.transform.h * r.h};
            }
            const auto a = FittedRange(*item.first), b = FittedRange(*item.second);
            if (!a) return b;
            if (!b) return a;
            const float x = std::min(a->x, b->x), y = std::min(a->y, b->y);
            return BoundingBox{x, y, std::max(a->x + a->w, b->x + b->w) - x,
                                    std::max(a->y + a->h, b->y + b->h) - y};
        }
        void ShiftPlacedTree(Item& item, float dx) {
            item.allocation.x += dx;
            if (item.op) {
                ShiftPlacedTree(*item.first, dx);
                ShiftPlacedTree(*item.second, dx);
            } else if (item.fitted) {
                item.transform.x += dx;
                item.fitted_bounds.x += dx;
            }
        }
        void Place(Item& item) {
            if (!item.op) {
                Fit(item);
                return;
            }
            if (item.op == '*') {
                auto& host = *item.first;
                Fit(host, &item == root && (!subtree_aspect || (scope_width == 1 && scope_height == 1)));
                const auto& cap = host.adjusted_capsule ? *host.adjusted_capsule : *host.source->capsule;
                if (host.fitted) {
                    const auto tl = host.transform * cap.tl, br = host.transform * cap.br;
                    const BoundingBox box{tl.x, tl.y, std::max(0.0f, br.x - tl.x), std::max(0.0f, br.y - tl.y)};
                    const float before = Area(item.second->allocation);
                    auto ratios = item.second->ratios;
                    ratios.push_back(before > Epsilon() ? Area(box) / before : 1);
                    // Include host placement/centering whitespace, not just the
                    // distance inside its transformed original range frame.
                    const Sides edges{0, 1, 0, 1}, cap_edges{tl.y, br.y, tl.x, br.x};
                    const auto exposed = CapsuleExposed(host);
                    for (int side = 0; side < 4; ++side)
                        if (host.outer[side] && exposed[side]) {
                            const float boundary = edges[side];
                            const float credit = std::max(
                                0.0f, side == T || side == L ? cap_edges[side] - boundary : boundary - cap_edges[side]);
                            for (auto* leaf : item.second->faces[side]) {
                                leaf->exterior_credit[side] = credit;
                            }
                        }
                    Distribute(*item.second, box, ratios);
                    Place(*item.second);
                }
            } else {
                const auto first_stroke = output.strokes.size();
                Place(*item.first);
                Place(*item.second);
                if (item.center_group) {
                    const auto range = FittedRange(item);
                    if (!range) return;
                    const float dx = item.allocation.x + item.allocation.w / 2 - range->x - range->w / 2;
                    ShiftPlacedTree(*item.first, dx);
                    ShiftPlacedTree(*item.second, dx);
                    for (size_t i = first_stroke; i < output.strokes.size(); ++i)
                        for (auto& vertex : output.strokes[i].vertice) vertex.pt.x += dx;
                }
            }
        }
        void Solve() {
            output.strokes.clear();
            output.outline.clear();
            output.diagnostics.clear();
            output.aspect_unresolved = false;
            for (auto& item : items) { item->fitted = false; item->placed_ink.reset(); }
            Distribute(*root, subtree_aspect && aspect_scope == root ? ScopeFrame() : BoundingBox{});
            Place(*root);
        }
        void EvaluatePhase() {
            absorb_slack = false;
            for (auto& item : items) {
                item->slack_anchor.reset();
                item->stack_anchor.reset();
            }
            Solve();
            bool has_slack = false;
            for (auto& item : items) {
                if (item->stack_offer) item->stack_anchor = item->allocation;
                has_slack |= item->stack_offer.has_value();
                if (item->fitted) item->slack_anchor = item->fitted_bounds;
                if (!item->vertical_slot || !item->active_y || item->base <= 0 || !item->slack_allocation) continue;
                const auto& offer = *item->slack_allocation;
                has_slack |= (!item->outer[T] && item->allocation.y > offer.y + SlackEpsilon()) ||
                             (!item->outer[B] && item->allocation.y + item->allocation.h < offer.y + offer.h - SlackEpsilon());
            }
            if (has_slack) {
                absorb_slack = true;
                Solve();
            }
        }
        const Bounds* InkBounds(Item& leaf, bool original = false) {
            if (!renderer || leaf.source->fixed_outline) return nullptr;
            auto& cached = original ? leaf.source_ink : leaf.placed_ink;
            if (cached || (original && leaf.source_ink_checked)) return cached ? &*cached : nullptr;
            if (original) leaf.source_ink_checked = true;
            auto strokes = original || !leaf.capsule_adjusted ? leaf.source->strokes : leaf.adjusted;
            for (auto& stroke : strokes) {
                if (!renderer->Contains(stroke.desc)) return nullptr;
                if (!original) {
                    stroke.width *= leaf.weight;
                    for (auto& vertex : stroke.vertice) vertex.pt = leaf.transform * vertex.pt;
                }
            }
            auto paths = renderer->Render(strokes);
            if (!paths) return nullptr; // An unusable trial cannot contribute whitespace.
            const auto bounds = Envelope({}, nullptr, paths.GetValue());
            if (!bounds.empty) cached = bounds;
            return cached ? &*cached : nullptr;
        }
        double FlatNeed() const {
            double needed = 1;
            for (const auto& entry : items) {
                const auto& leaf = *entry;
                if (leaf.op || !leaf.fitted || leaf.source->fixed_outline || !leaf.base) continue;
                const auto& original = leaf.original.box;
                const double sx = original.w > Epsilon() ? leaf.fitted_bounds.w / original.w : leaf.transform.w,
                             sy = original.h > Epsilon() ? leaf.fitted_bounds.h / original.h : leaf.transform.h;
                if (sy > Epsilon()) needed = std::max(needed, sx / sy / config.aspect_limit);
            }
            return needed;
        }
        bool ConsumeExteriorWhitespace() {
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
                if (leaf.op || !leaf.fitted || leaf.source->fixed_outline || !contained(InkBounds(leaf))) continue;
                guards.push_back(&leaf);
                if (leaf.base > 0 && contained(InkBounds(leaf, true))) eligible.push_back(&leaf);
            }
            const auto safe = [&]() {
                for (auto* leaf : guards) if (!contained(InkBounds(*leaf))) return false;
                for (const auto& entry : items) {
                    const auto& leaf = *entry;
                    if (leaf.op || !leaf.fitted || leaf.source->fixed_outline) continue;
                    if (leaf.fitted_bounds.w <= Epsilon() || (leaf.base > 0 && leaf.fitted_bounds.h <= Epsilon())) return false;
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
                        if (!leaf->outer[side] || leaf->inherited_outer[side]) continue;
                        const float gap = side == T ? ink->box.y - top : bottom - ink->box.y - ink->box.h;
                        if (gap > 1e-6f) directions.push_back({leaf, side, gap, leaf->exterior_release[side]});
                    }
                }
                if (directions.empty()) break;
                const auto test = [&](double factor) {
                    for (const auto& d : directions) d.leaf->exterior_release[d.side] = static_cast<float>(d.before + d.gap * factor);
                    EvaluatePhase();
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
                        if (test(middle) && FlatNeed() <= 1 + AspectTolerance() * .25) right = middle; else left = middle;
                    }
                    low = right;
                    test(low);
                }
                changed = true;
            }
            return changed;
        }
        void SolveAspectPhase() {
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
                    if (leaf.op || !leaf.fitted || leaf.source->fixed_outline || leaf.base == 0 || !leaf.aspect_owner)
                        continue;
                    const auto& original = leaf.original.box;
                    const double sx = original.w > Epsilon() ? leaf.fitted_bounds.w / original.w : leaf.transform.w,
                                 sy = original.h > Epsilon() ? leaf.fitted_bounds.h / original.h : leaf.transform.h;
                    if (sx <= Epsilon() || sy <= Epsilon()) { worst = std::numeric_limits<double>::infinity(); continue; }
                    const double ratio = sx / sy;
                    worst = std::max({worst, ratio / config.aspect_limit, 1 / (ratio * config.aspect_limit)});
                    if (ratio > config.aspect_limit * (1 + AspectTolerance()))
                        width = std::min(width, config.aspect_limit / ratio);
                    if (ratio * config.aspect_limit < 1 - AspectTolerance()) {
                        const auto found = std::find_if(heights.begin(), heights.end(),
                            [&](const auto& pair) { return pair.first == leaf.aspect_owner; });
                        if (found == heights.end()) heights.push_back({leaf.aspect_owner, ratio * config.aspect_limit});
                        else found->second = std::min(found->second, ratio * config.aspect_limit);
                    }
                }
                if (width < 1 && ConsumeExteriorWhitespace()) { best.reset(); continue; }
                if (!best || worst < best->worst) {
                    Candidate candidate{worst, scope_width, scope_height, {}, {}};
                    for (const auto& item : items) {
                        candidate.caps.push_back(item->aspect_height);
                        candidate.releases.push_back(item->exterior_release);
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
                    auto& value = owner == aspect_scope ? scope_height : owner->aspect_height;
                    const float next = static_cast<float>(std::max(.02, value * pair.second));
                    if (next < value - Epsilon()) { value = next; changed = true; }
                    compact |= owner != aspect_scope;
                }
                // Keep the current segment unit while removing released row
                // space; do not refill it by enlarging every other component.
                if (compact && aspect_scope->applied_plan) {
                    const auto& plan = *aspect_scope->applied_plan;
                    const float wanted = RequiredHeight(*aspect_scope, plan.unit, plan.segments, true),
                                current = aspect_scope->allocation.h;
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
                    items[i]->aspect_height = best->caps[i];
                    items[i]->exterior_release = best->releases[i];
                }
                EvaluatePhase();
            }
            // A tiny final residual can straddle the float/double stopping
            // threshold. Do not report numerical noise as an infeasible layout.
            if (!converged && best && best->worst <= 1 + 10 * AspectTolerance()) converged = true;
            if (!converged) {
                output.aspect_unresolved = true;
                Warn("Subtree aspect constraints cannot all be satisfied with the required retreat and rigid spacing; adjust the composition or aspect limit.");
            }
        }
        bool HasDegenerateGeometry() const {
            for (const auto& entry : items) {
                const auto& leaf = *entry;
                if (leaf.op || !leaf.fitted || leaf.source->fixed_outline || leaf.original.empty) continue;
                if ((leaf.original.box.w > Epsilon() && leaf.fitted_bounds.w <= Epsilon()) ||
                    (leaf.base > 0 && leaf.original.box.h > Epsilon() && leaf.fitted_bounds.h <= Epsilon())) return true;
            }
            return false;
        }
        bool CheckFixedRoot(const Node& node, bool allowed = true) {
            if (node.fixed_outline) return allowed && !node.outline.empty();
            if (!node.operation) return true;
            if (allowed && node.operation == '*' && node.first->fixed_outline)
                return node.first->capsule && CheckFixedRoot(*node.first) && CheckFixedRoot(*node.second, false);
            return CheckFixedRoot(*node.first, false) && CheckFixedRoot(*node.second, false);
        }
        Result<LayoutOutput> Run(const Node& source) {
            if (!CheckFixedRoot(source)) return Result<LayoutOutput>::Failure(
                {JianziErrorCode::InvalidFormula, "A fixed-outline glyph requires nonempty contours and may only be the final root host. Use an ordinary glyph for composition."});
            root = Build(source);
            if (!error.empty()) return Result<LayoutOutput>::Failure({JianziErrorCode::InvalidGeometry, error});
            aspect_scope = root->op == '*' && root->first->source->fixed_outline ? root->second : root;
            AssignAspectOwners(*aspect_scope);
            for (int side = 0; side < 4; ++side)
                for (auto* leaf : root->faces[side]) leaf->outer[side] = 1;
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
                for (auto* leaf : root->faces[side]) flags[side] = flags[side] || Flag(leaf->flags, side);
            output.flags = {flags[T], flags[B], flags[L], flags[R]};
            if (flags[B]) {
                output.flags.bottom_mode = BottomAvoidance::Distance;
                for (const auto* leaf : root->faces[B])
                    if (leaf->flags.b && leaf->flags.bottom_mode == BottomAvoidance::Segment)
                        output.flags.bottom_mode = BottomAvoidance::Segment;
            }
            if (render) {
                if (root->op) {
                    // Distance-free reference layout defines widths exactly once.
                    SolveAspectPhase();
                    for (auto& item : items) item->reference_weight = item->weight;
                    reference_phase = false;
                    SolveAspectPhase();
                } else {
                    output.strokes = source.strokes;
                    output.outline = source.outline;
                }
            }
            if (render && subtree_aspect && root->op && HasDegenerateGeometry()) {
                Engine fallback{config, render, renderer};
                fallback.subtree_aspect = false;
                auto safe = fallback.Run(source);
                if (safe) {
                    safe.GetValue()->aspect_fallback = true;
                    safe.GetValue()->diagnostics.push_back(
                        "Subtree layout has insufficient retreat space; local aspect protection was restored to preserve drawable strokes. Adjust the composition or retreat parameters.");
                }
                return safe;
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
    };
    Engine engine{config, render, renderer};
    return engine.Run(source);
}
}  // namespace qin
