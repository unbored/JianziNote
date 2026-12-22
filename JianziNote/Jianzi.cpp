// Copyright (c) 2024 King
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#include "JianziContext.hpp"
#include "StrokeDescRenderer.hpp"
#include "Utf8.hpp"
#include <algorithm>
#include <cmath>

namespace qin {

Jianzi::Jianzi(const JianziContext& context) : m_context(context) {}

Jianzi::Jianzi(const JianziContext& context, const char* name) : m_context(context), m_name(name) {
    if (m_name.empty()) return;
    const auto found = m_context.m_library.glyphs.find(m_name);
    if (found == m_context.m_library.glyphs.end()) {
        const auto decoded = utf8::Decode(m_name);
        if (decoded && decoded.GetValue()->size() == 1) {
            m_status = JianziStatus::Fallback;
        } else {
            m_status = JianziStatus::Missing;
            m_missing_names.push_back(m_name);
        }
        return;
    }
    const auto& glyph = found->second;
    m_border_flags = glyph.border_flags;
    m_v_segments = glyph.vertical_segments;
    m_node = std::make_unique<Node>();
    m_node->strokes = glyph.strokes;
    m_node->name = m_name;
    m_node->range = glyph.range;
    m_node->has_range = glyph.has_range;
    m_node->fixed_outline = glyph.fixed_outline;
    m_node->outline = glyph.outline;
    m_node->flags = glyph.border_flags;
    m_node->segments = std::max(0, glyph.vertical_segments);
    if (glyph.capsule) m_node->capsule = std::make_unique<Capsule>(*glyph.capsule);
    m_status = JianziStatus::Renderable;
}

Jianzi::Jianzi(const Jianzi& other) : m_context(other.m_context) { CopyData(other); }

Jianzi::Jianzi(Jianzi&& other) noexcept : m_context(other.m_context) { MoveData(std::move(other)); }

Jianzi& Jianzi::operator=(const Jianzi& other) noexcept {
    if (this == &other) {
        return *this;
    }
    if (!HasSameContext(other)) return *this;
    CopyData(other);
    return *this;
}

Jianzi& Jianzi::operator=(Jianzi&& other) noexcept {
    if (this == &other) return *this;
    if (!HasSameContext(other)) return *this;
    MoveData(std::move(other));
    return *this;
}

Result<void> Jianzi::TryAssign(const Jianzi& other) {
    if (!HasSameContext(other))
        return Result<void>::Failure({JianziErrorCode::ContextMismatch, "Cannot assign Jianzi objects from different libraries."});
    if (this != &other) CopyData(other);
    return Result<void>::Success();
}

bool Jianzi::HasSameContext(const Jianzi& other) const noexcept {
    return std::addressof(m_context) == std::addressof(other.m_context);
}

Jianzi Jianzi::MakeMissingCombination(const Jianzi& other, char operation) const {
    Jianzi result(m_context);
    result.m_name = "(" + m_name + operation + other.m_name + ")";
    result.m_status = JianziStatus::Missing;
    const auto append = [&result](const Jianzi& value) {
        const auto add = [&result](const std::string& name) {
            if (std::find(result.m_missing_names.begin(), result.m_missing_names.end(), name) ==
                result.m_missing_names.end()) {
                result.m_missing_names.push_back(name);
            }
        };
        if (value.m_status == JianziStatus::Fallback) {
            add(value.m_name);
        } else if (value.m_status == JianziStatus::Missing) {
            for (const auto& name : value.m_missing_names) add(name);
        }
    };
    append(*this);
    append(other);
    return result;
}

void Jianzi::CopyData(const Jianzi& other) {
    m_name = other.m_name;
    m_status = other.m_status;
    m_missing_names = other.m_missing_names;
    if (other.m_node) {
        m_node = std::make_unique<Node>(*other.m_node);
    } else {
        m_node.reset();
    }
    m_border_flags = other.m_border_flags;
    m_v_segments = other.m_v_segments;
}

void Jianzi::MoveData(Jianzi&& other) {
    m_name = std::move(other.m_name);
    m_status = other.m_status;
    m_missing_names = std::move(other.m_missing_names);
    m_node = std::move(other.m_node);
    m_border_flags = other.m_border_flags;
    m_v_segments = other.m_v_segments;
    other.m_status = JianziStatus::Empty;
}

Result<Jianzi> Jianzi::Combine(const Jianzi& other, char operation) const {
    if (!HasSameContext(other)) return Result<Jianzi>::Failure(
        {JianziErrorCode::ContextMismatch, "Cannot combine Jianzi objects from different libraries."});
    if (m_status == JianziStatus::Empty || other.m_status == JianziStatus::Empty)
        return Result<Jianzi>::Failure({JianziErrorCode::InvalidFormula, "Cannot combine an empty Jianzi."});
    if (m_status != JianziStatus::Renderable || other.m_status != JianziStatus::Renderable)
        return Result<Jianzi>::Success(MakeMissingCombination(other, operation));
    Jianzi result(m_context);
    result.m_name = "(" + m_name + operation + other.m_name + ")";
    result.m_status = JianziStatus::Renderable;
    result.m_node = std::make_unique<Node>();
    result.m_node->operation = operation;
    result.m_node->name = result.m_name;
    result.m_node->first = std::make_unique<Node>(*m_node);
    result.m_node->second = std::make_unique<Node>(*other.m_node);
    const auto fixed_root = [](const Node& node) {
        return node.fixed_outline || (node.operation == '*' && node.first && node.first->fixed_outline);
    };
    if (fixed_root(*m_node) || fixed_root(*other.m_node)) {
        const auto checked = LayoutEngine::Run(*result.m_node, m_context.m_layout, false);
        if (!checked) return Result<Jianzi>::Failure(*checked.GetError());
    }
    return Result<Jianzi>::Success(std::move(result));
}

Result<Jianzi> Jianzi::operator&(const Jianzi& right) const { return Combine(right, '&'); }
Result<Jianzi> Jianzi::operator|(const Jianzi& right) const { return Combine(right, '|'); }
Result<Jianzi> Jianzi::operator<(const Jianzi& right) const { return Combine(right, '<'); }
Result<Jianzi> Jianzi::operator/(const Jianzi& below) const { return Combine(below, '/'); }
Result<Jianzi> Jianzi::operator^(const Jianzi& below) const { return Combine(below, '^'); }
Result<Jianzi> Jianzi::operator*(const Jianzi& content) const { return Combine(content, '*'); }

Result<std::vector<PathData>> qin::Jianzi::RenderPath() const {
    if (!m_node) return Result<std::vector<PathData>>::Success({});
    auto layout = LayoutEngine::Run(*m_node, m_context.m_layout, true, m_context.m_renderer.get());
    if (!layout) return Result<std::vector<PathData>>::Failure(*layout.GetError());
    auto paths = m_context.m_renderer->Render(layout.GetValue()->strokes);
    if (!paths) return Result<std::vector<PathData>>::Failure(*paths.GetError());
    paths.GetValue()->insert(paths.GetValue()->begin(), layout.GetValue()->outline.begin(), layout.GetValue()->outline.end());
    for (auto& command : *paths.GetValue()) {
        for (auto& point : command.pts) {
            point.x = (point.x - m_context.m_layout.normalization_tx) /
                      m_context.m_layout.normalization_scale;
            point.y = (point.y - m_context.m_layout.normalization_ty) /
                      m_context.m_layout.normalization_scale;
            if (!std::isfinite(point.x) || !std::isfinite(point.y))
                return Result<std::vector<PathData>>::Failure(
                    {JianziErrorCode::InvalidGeometry, "Output normalization produced invalid coordinates."});
        }
    }
    return paths;
}

Result<std::vector<std::string>> Jianzi::GetLayoutDiagnostics() const {
    if (!m_node) return Result<std::vector<std::string>>::Success({});
    auto layout = LayoutEngine::Run(*m_node, m_context.m_layout, true, m_context.m_renderer.get());
    if (!layout) return Result<std::vector<std::string>>::Failure(*layout.GetError());
    return Result<std::vector<std::string>>::Success(std::move(layout.GetValue()->diagnostics));
}

const char* Jianzi::GetName() const { return m_name.c_str(); }

JianziStatus Jianzi::GetStatus() const noexcept { return m_status; }

std::string_view Jianzi::GetFallbackName() const noexcept {
    return m_status == JianziStatus::Fallback ? std::string_view(m_name) : std::string_view{};
}

const std::vector<std::string>& Jianzi::GetMissingNames() const noexcept { return m_missing_names; }

Jianzi::BorderFlags Jianzi::GetBorderFlags() const {
    if (!m_node) return m_border_flags;
    const auto layout = LayoutEngine::Run(*m_node, m_context.m_layout, false);
    return layout ? layout.GetValue()->flags : BorderFlags{};
}

int Jianzi::GetSegments() const {
    if (!m_node) return m_v_segments;
    const auto layout = LayoutEngine::Run(*m_node, m_context.m_layout, false);
    return layout ? layout.GetValue()->segments : 0;
}

Jianzi::Node::Node(const Node& other)
    : operation(other.operation), name(other.name), range(other.range), has_range(other.has_range),
      fixed_outline(other.fixed_outline), outline(other.outline), flags(other.flags),
      segments(other.segments), strokes(other.strokes) {
    if (other.capsule) capsule = std::make_unique<Capsule>(*other.capsule);
    if (other.first) first = std::make_unique<Node>(*other.first);
    if (other.second) second = std::make_unique<Node>(*other.second);
}

Jianzi::Node& Jianzi::Node::operator=(const Node& other) {
    if (this != &other) { Node copy(other); *this = std::move(copy); }
    return *this;
}

}  // namespace qin
