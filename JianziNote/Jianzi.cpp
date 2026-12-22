// Copyright (c) 2024 King
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#include "JianziContext.hpp"
#include "StrokeDescRenderer.hpp"
#include "Transform.hpp"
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
    m_node->name = m_name;
    m_node->glyph = &glyph;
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

Jianzi Jianzi::MakeMissingCombination(const Jianzi& other, Operation operation) const {
    Jianzi result(m_context);
    result.m_name = "(" + m_name + SymbolFromOperation(operation) + other.m_name + ")";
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

Jianzi::Operation Jianzi::OperationFromSymbol(char32_t symbol) {
    switch (symbol) {
        case U'&': return Operation::Horizontal;
        case U'|': return Operation::HorizontalGap;
        case U'<': return Operation::Side;
        case U'/': return Operation::Vertical;
        case U'^': return Operation::VerticalHalf;
        case U'*': return Operation::Capsule;
        default: return Operation::Leaf;
    }
}

char Jianzi::SymbolFromOperation(Operation operation) {
    switch (operation) {
        case Operation::Horizontal: return '&';
        case Operation::HorizontalGap: return '|';
        case Operation::Side: return '<';
        case Operation::Vertical: return '/';
        case Operation::VerticalHalf: return '^';
        case Operation::Capsule: return '*';
        case Operation::Leaf: return '\0';
    }
    return '\0';
}

Result<Jianzi> Jianzi::Combine(const Jianzi& other, Operation operation) const {
    if (!HasSameContext(other)) return Result<Jianzi>::Failure(
        {JianziErrorCode::ContextMismatch, "Cannot combine Jianzi objects from different libraries."});
    if (m_status == JianziStatus::Empty || other.m_status == JianziStatus::Empty)
        return Result<Jianzi>::Failure({JianziErrorCode::InvalidFormula, "Cannot combine an empty Jianzi."});
    if (m_status != JianziStatus::Renderable || other.m_status != JianziStatus::Renderable)
        return Result<Jianzi>::Success(MakeMissingCombination(other, operation));
    Jianzi result(m_context);
    result.m_name = "(" + m_name + SymbolFromOperation(operation) + other.m_name + ")";
    result.m_status = JianziStatus::Renderable;
    result.m_node = std::make_unique<Node>();
    result.m_node->operation = operation;
    result.m_node->name = result.m_name;
    result.m_node->first = std::make_unique<Node>(*m_node);
    result.m_node->second = std::make_unique<Node>(*other.m_node);
    const auto fixed_root = [](const Node& node) {
        return (node.glyph && node.glyph->fixed_outline) ||
               (node.operation == Operation::Capsule && node.first && node.first->glyph &&
                node.first->glyph->fixed_outline);
    };
    if (fixed_root(*m_node) || fixed_root(*other.m_node)) {
        const auto checked = LayoutEngine::Run(*result.m_node, m_context.m_layout, false);
        if (!checked) return Result<Jianzi>::Failure(*checked.GetError());
    }
    return Result<Jianzi>::Success(std::move(result));
}

Result<Jianzi> Jianzi::operator&(const Jianzi& right) const { return Combine(right, Operation::Horizontal); }
Result<Jianzi> Jianzi::operator|(const Jianzi& right) const { return Combine(right, Operation::HorizontalGap); }
Result<Jianzi> Jianzi::operator<(const Jianzi& right) const { return Combine(right, Operation::Side); }
Result<Jianzi> Jianzi::operator/(const Jianzi& below) const { return Combine(below, Operation::Vertical); }
Result<Jianzi> Jianzi::operator^(const Jianzi& below) const { return Combine(below, Operation::VerticalHalf); }
Result<Jianzi> Jianzi::operator*(const Jianzi& content) const { return Combine(content, Operation::Capsule); }

Result<Jianzi::LayoutResult> Jianzi::GetLayout() const {
    LayoutResult result(m_context);
    if (m_node) {
        auto layout = LayoutEngine::Run(*m_node, m_context.m_layout, true, m_context.m_renderer.get());
        if (!layout) return Result<LayoutResult>::Failure(*layout.GetError());
        auto& output = *layout.GetValue();
        result.m_segments = output.segments;
        result.m_flags = output.flags;
        result.m_diagnostics = std::move(output.diagnostics);
        result.m_strokes = std::move(output.strokes);
        result.m_outline = std::move(output.outline);
    } else {
        result.m_segments = m_v_segments;
        result.m_flags = m_border_flags;
    }
    return Result<LayoutResult>::Success(std::move(result));
}

Result<std::vector<PathData>> Jianzi::RenderPath() const {
    const auto layout = GetLayout();
    if (!layout) return Result<std::vector<PathData>>::Failure(*layout.GetError());
    return layout.GetValue()->RenderPath();
}

Result<std::vector<PathData>> Jianzi::LayoutResult::RenderPath() const {
    auto paths = m_context->m_renderer->Render(m_strokes);
    if (!paths) return Result<std::vector<PathData>>::Failure(*paths.GetError());
    paths.GetValue()->insert(paths.GetValue()->begin(), m_outline.begin(), m_outline.end());
    const auto& config = m_context->m_layout;
    const Transform normalization{config.normalization_tx, config.normalization_ty,
                                  config.normalization_scale, config.normalization_scale};
    for (auto& command : *paths.GetValue()) {
        for (auto& point : command.pts) {
            const auto output_point = normalization.ApplyInverse(point);
            if (!output_point || !std::isfinite(output_point->x) || !std::isfinite(output_point->y))
                return Result<std::vector<PathData>>::Failure(
                    {JianziErrorCode::InvalidGeometry, "Output normalization produced invalid coordinates."});
            point = *output_point;
        }
    }
    return paths;
}

Result<std::vector<std::string>> Jianzi::GetLayoutDiagnostics() const {
    if (!m_node) return Result<std::vector<std::string>>::Success({});
    auto layout = LayoutEngine::Run(*m_node, m_context.m_layout, true, m_context.m_renderer.get());
    if (!layout) return Result<std::vector<std::string>>::Failure(*layout.GetError());
    std::vector<std::string> messages;
    for (auto& diagnostic : layout.GetValue()->diagnostics) messages.push_back(std::move(diagnostic.message));
    return Result<std::vector<std::string>>::Success(std::move(messages));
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
    : operation(other.operation), name(other.name), glyph(other.glyph) {
    if (other.first) first = std::make_unique<Node>(*other.first);
    if (other.second) second = std::make_unique<Node>(*other.second);
}

Jianzi::Node& Jianzi::Node::operator=(const Node& other) {
    if (this != &other) { Node copy(other); *this = std::move(copy); }
    return *this;
}

}  // namespace qin
