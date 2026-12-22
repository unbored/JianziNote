// Copyright (c) 2024 King
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#include "JianziContext.hpp"
#include "StrokeDescRenderer.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include "Cbor.hpp"
#include "Utf8.hpp"

namespace qin {

namespace {

bool FitsFloat(double value) {
    return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
}

const nlohmann::json* Member(const nlohmann::json& object, const char* name) {
    if (!object.is_object()) return nullptr;
    const auto found = object.find(name);
    return found == object.end() ? nullptr : &*found;
}

template <typename T>
Result<T> LibraryError(std::string message) {
    return Result<T>::Failure({JianziErrorCode::InvalidLibrary, std::move(message)});
}

bool OptionalString(const nlohmann::json& object, const char* name, std::string& output) {
    const auto value = Member(object, name);
    if (!value) return true;
    if (!value->is_string()) return false;
    output = value->get<std::string>();
    return true;
}

bool OptionalFloat(const nlohmann::json& object, const char* name, float& output) {
    const auto value = Member(object, name);
    if (!value) return true;
    if (!value->is_number()) return false;
    const auto number = value->get<double>();
    if (!std::isfinite(number) || number < -std::numeric_limits<float>::max() ||
        number > std::numeric_limits<float>::max()) return false;
    output = static_cast<float>(number);
    return true;
}

bool RequiredInt(const nlohmann::json& object, const char* name, int& output) {
    const auto value = Member(object, name);
    if (!value || !value->is_number_integer()) return false;
    const auto number = value->get<std::int64_t>();
    if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) return false;
    output = static_cast<int>(number);
    return true;
}

bool Flag(const nlohmann::json& flags, const char* long_name, const char* short_name, bool& output) {
    const auto value = Member(flags, long_name) ? Member(flags, long_name) : Member(flags, short_name);
    if (!value) {
        output = false;
        return true;
    }
    if (!value->is_boolean()) return false;
    output = value->get<bool>();
    return true;
}

bool ReadFlags(const nlohmann::json& flags, Jianzi::BorderFlags& output) {
    if (!flags.is_object() || !Flag(flags, "top", "t", output.t) ||
        !Flag(flags, "left", "l", output.l) || !Flag(flags, "right", "r", output.r)) return false;
    const auto bottom = Member(flags, "bottom") ? Member(flags, "bottom") : Member(flags, "b");
    output.bottom_mode = Jianzi::BottomAvoidance::Segment;
    if (!bottom) { output.b = false; return true; }
    if (bottom->is_boolean()) { output.b = bottom->get<bool>(); return true; }
    if (bottom->is_string() && bottom->get<std::string>() == "distance") {
        output.b = true;
        output.bottom_mode = Jianzi::BottomAvoidance::Distance;
        return true;
    }
    return false;
}

bool ReadPoint(const nlohmann::json& source, Point2f& output) {
    if (!source.is_array() || source.size() != 2 || !source[0].is_number() || !source[1].is_number()) {
        return false;
    }
    const auto x = source[0].get<double>();
    const auto y = source[1].get<double>();
    if (!FitsFloat(x) || !FitsFloat(y)) return false;
    output = {static_cast<float>(x), static_cast<float>(y)};
    return std::isfinite(output.x) && std::isfinite(output.y);
}

VertexRegion ParseVertexRegion(const std::string& region) {
    if (region == "Medium") return VertexRegion::Medium;
    if (region == "Bottom") return VertexRegion::Bottom;
    return VertexRegion::Top;
}

}  // namespace

Result<JianziLibrary> JianziLibrary::Load(const std::uint8_t* data, std::size_t size) {
    auto document = cbor::Read(data, size);
    if (!document) return Result<JianziLibrary>::Failure(*document.GetError());
    auto context = JianziContext::Create(*document.GetValue());
    if (!context) return Result<JianziLibrary>::Failure(*context.GetError());
    return Result<JianziLibrary>::Success(JianziLibrary(std::move(*context.GetValue())));
}

Result<std::unique_ptr<JianziContext>> JianziContext::Create(const nlohmann::json& library) {
    const auto format = Member(library, "format");
    const auto version = Member(library, "format_version");
    const auto glyphs = Member(library, "glyphs");
    const auto stroke_descs = Member(library, "stroke_descs");
    if (!format || !format->is_string() || format->get<std::string>() != "jianzinote-stroke-library" ||
        !version || !version->is_number_integer() || version->get<std::int64_t>() != 2 || !glyphs ||
        !glyphs->is_object() || !stroke_descs) {
        return LibraryError<std::unique_ptr<JianziContext>>(
            "Jianzi requires a StrokeDesc v2 CBOR library.");
    }
    auto renderer_result = StrokeDescRenderer::Create(*stroke_descs);
    if (!renderer_result) {
        return Result<std::unique_ptr<JianziContext>>::Failure(*renderer_result.GetError());
    }
    auto renderer = std::move(*renderer_result.GetValue());

    Jianzi::Layout layout;
    if (const auto found = Member(library, "layout")) {
        if (!found->is_object() || !OptionalFloat(*found, "units_per_em", layout.units_per_em) ||
            !OptionalFloat(*found, "baseline_y", layout.baseline_y)) {
            return LibraryError<std::unique_ptr<JianziContext>>("Library layout contains invalid metrics.");
        }
        if (const auto normalization = Member(*found, "glyph_normalization")) {
            if (!normalization->is_object() ||
                !OptionalFloat(*normalization, "scale", layout.normalization_scale) ||
                !OptionalFloat(*normalization, "translate_x", layout.normalization_tx) ||
                !OptionalFloat(*normalization, "translate_y", layout.normalization_ty)) {
                return LibraryError<std::unique_ptr<JianziContext>>(
                    "Library glyph normalization contains invalid values.");
            }
        }
        if (const auto composition = Member(*found, "composition")) {
            if (!composition->is_object() || !OptionalFloat(*composition, "weight_area", layout.weight_area) ||
                !OptionalFloat(*composition, "weight_base", layout.weight_base) ||
                !OptionalFloat(*composition, "border_width", layout.border_width) ||
                !OptionalFloat(*composition, "zero_segment_edge_width", layout.zero_segment_edge_width) ||
                !OptionalFloat(*composition, "capsule_weight_area", layout.capsule_weight_area) ||
                !OptionalFloat(*composition, "capsule_weight_base", layout.capsule_weight_base) ||
                !OptionalFloat(*composition, "aspect_limit", layout.aspect_limit)) {
                return LibraryError<std::unique_ptr<JianziContext>>(
                    "Library composition contains invalid values.");
            }
        }
    }
    if (!std::isfinite(layout.normalization_scale) || std::abs(layout.normalization_scale) < 1e-9f) {
        return LibraryError<std::unique_ptr<JianziContext>>(
            "layout.glyph_normalization.scale must be finite and non-zero.");
    }
    if (!std::isfinite(layout.normalization_tx) || !std::isfinite(layout.normalization_ty) ||
        !std::isfinite(layout.units_per_em) || layout.units_per_em <= 0 || !std::isfinite(layout.baseline_y)) {
        return LibraryError<std::unique_ptr<JianziContext>>("Library layout contains invalid metrics.");
    }
    const auto nonnegative = [](float value) {
        return std::isfinite(value) && value >= 0;
    };
    if (!nonnegative(layout.weight_area) || !nonnegative(layout.weight_base) ||
        !nonnegative(layout.zero_segment_edge_width) || !nonnegative(layout.capsule_weight_area) ||
        !nonnegative(layout.capsule_weight_base) || !std::isfinite(layout.border_width) ||
        !std::isfinite(layout.aspect_limit) || layout.aspect_limit < 1) {
        return LibraryError<std::unique_ptr<JianziContext>>("Library composition contains invalid metrics.");
    }

    auto context = std::make_unique<JianziContext>();
    for (auto source = glyphs->begin(); source != glyphs->end(); ++source) {
        if (!source.value().is_object()) {
            return LibraryError<std::unique_ptr<JianziContext>>("Glyph must be an object: " + source.key());
        }
        const auto decoded_name = utf8::Decode(source.key());
        if (!decoded_name || decoded_name.GetValue()->empty()) {
            return LibraryError<std::unique_ptr<JianziContext>>("Glyph name is not valid UTF-8.");
        }
        Jianzi::Glyph glyph;
        if (!OptionalString(source.value(), "type", glyph.type)) {
            return LibraryError<std::unique_ptr<JianziContext>>("Glyph type must be a string: " + source.key());
        }
        const auto flags = Member(source.value(), "border_flags");
        if (!flags || !ReadFlags(*flags, glyph.border_flags) ||
            !RequiredInt(source.value(), "vertical_segments", glyph.vertical_segments)) {
            return LibraryError<std::unique_ptr<JianziContext>>("Glyph metadata is invalid: " + source.key());
        }
        if (const auto range = Member(source.value(), "range_box")) {
            Point2f tl, br;
            const auto top_left = Member(*range, "top_left"), bottom_right = Member(*range, "bottom_right");
            if (!range->is_object() || !top_left || !bottom_right ||
                !ReadPoint(*top_left, tl) || !ReadPoint(*bottom_right, br) ||
                br.x <= tl.x || br.y <= tl.y || !std::isfinite(br.x-tl.x) || !std::isfinite(br.y-tl.y)) {
                return LibraryError<std::unique_ptr<JianziContext>>("Glyph range_box is invalid: " + source.key());
            }
            glyph.range = {tl.x, tl.y, br.x-tl.x, br.y-tl.y};
            glyph.has_range = true;
        }
        if (const auto capsule = Member(source.value(), "capsule")) {
            if (!capsule->is_object()) {
                return LibraryError<std::unique_ptr<JianziContext>>("Glyph capsule is invalid: " + source.key());
            }
            Jianzi::Capsule compiled;
            const auto capsule_flags = Member(*capsule, "border_flags");
            const auto top_left = Member(*capsule, "top_left");
            const auto bottom_right = Member(*capsule, "bottom_right");
            if (!capsule_flags || !ReadFlags(*capsule_flags, compiled.border_flags) ||
                !RequiredInt(*capsule, "vertical_segments", compiled.v_segments) || !top_left ||
                !ReadPoint(*top_left, compiled.tl) || !bottom_right || !ReadPoint(*bottom_right, compiled.br)) {
                return LibraryError<std::unique_ptr<JianziContext>>("Glyph capsule is invalid: " + source.key());
            }
            compiled.v_segments = std::max(0, compiled.v_segments);
            glyph.capsule = compiled;
        }
        std::string geometry = "skeleton";
        if (!OptionalString(source.value(), "geometry", geometry) ||
            (geometry != "skeleton" && geometry != "fixed-outline"))
            return LibraryError<std::unique_ptr<JianziContext>>("Unknown glyph geometry: " + source.key());
        glyph.fixed_outline = geometry == "fixed-outline";
        if (glyph.fixed_outline) {
            const auto outline = Member(source.value(), "outline");
            if (!outline || !outline->is_array())
                return LibraryError<std::unique_ptr<JianziContext>>("Fixed glyph requires outline contours: " + source.key());
            for (const auto& contour : *outline) {
                if (!contour.is_array() || contour.size() < 3)
                    return LibraryError<std::unique_ptr<JianziContext>>("Invalid fixed contour: " + source.key());
                for (size_t i = 0; i < contour.size(); ++i) {
                    const auto& command = contour[i];
                    const auto type = Member(command, "type");
                    if (!type || !type->is_string())
                        return LibraryError<std::unique_ptr<JianziContext>>("Invalid outline command: " + source.key());
                    const auto key = type->get<std::string>();
                    if ((i == 0 && key != "M") || (i != 0 && key == "M") ||
                        (i + 1 == contour.size() && key != "Z") || (i + 1 != contour.size() && key == "Z"))
                        return LibraryError<std::unique_ptr<JianziContext>>("Outline contours must be closed: " + source.key());
                    PathData compiled;
                    if (key == "M") compiled.key = PathKey::MoveTo;
                    else if (key == "L") compiled.key = PathKey::LineTo;
                    else if (key == "Q") compiled.key = PathKey::QuadTo;
                    else if (key == "C") compiled.key = PathKey::CubicTo;
                    else if (key == "Z") compiled.key = PathKey::Close;
                    else return LibraryError<std::unique_ptr<JianziContext>>("Unknown outline command: " + source.key());
                    const auto add_point = [&](const char* x, const char* y) {
                        const auto px = Member(command, x), py = Member(command, y);
                        if (!px || !py || !px->is_number() || !py->is_number()) return false;
                        const auto a = px->get<double>(), b = py->get<double>();
                        if (!FitsFloat(a) || !FitsFloat(b)) return false;
                        compiled.pts.push_back({static_cast<float>(a), static_cast<float>(b)});
                        return true;
                    };
                    if (((key == "Q" || key == "C") && !add_point("x1", "y1")) ||
                        (key == "C" && !add_point("x2", "y2")) ||
                        (key != "Z" && !add_point("x", "y")))
                        return LibraryError<std::unique_ptr<JianziContext>>("Invalid outline coordinates: " + source.key());
                    glyph.outline.push_back(std::move(compiled));
                }
            }
        }
        const auto strokes = Member(source.value(), "strokes");
        if (!strokes || !strokes->is_array()) {
            return LibraryError<std::unique_ptr<JianziContext>>("Glyph strokes must be an array: " + source.key());
        }
        if (glyph.fixed_outline && !strokes->empty())
            return LibraryError<std::unique_ptr<JianziContext>>("Fixed glyph cannot contain skeleton strokes: " + source.key());
        for (const auto& stroke_source : *strokes) {
            Stroke stroke;
            const auto desc = Member(stroke_source, "desc");
            const auto width = Member(stroke_source, "width");
            const auto nodes = Member(stroke_source, "nodes");
            if (!desc || !desc->is_string() || !width || !width->is_number() || !nodes || !nodes->is_array()) {
                return LibraryError<std::unique_ptr<JianziContext>>("Glyph stroke is invalid: " + source.key());
            }
            stroke.desc = desc->get<std::string>();
            if (!renderer->Contains(stroke.desc)) {
                return LibraryError<std::unique_ptr<JianziContext>>(
                    "Glyph " + source.key() + " references unknown StrokeDesc " + stroke.desc + ".");
            }
            const auto stroke_width = width->get<double>();
            if (!FitsFloat(stroke_width)) {
                return LibraryError<std::unique_ptr<JianziContext>>("Glyph stroke width is invalid: " + source.key());
            }
            stroke.width = static_cast<float>(stroke_width);
            for (const auto& vertex : *nodes) {
                const auto x = Member(vertex, "x");
                const auto y = Member(vertex, "y");
                if (!x || !x->is_number() || !y || !y->is_number()) {
                    return LibraryError<std::unique_ptr<JianziContext>>("Glyph stroke node is invalid: " + source.key());
                }
                const auto px = x->get<double>();
                const auto py = y->get<double>();
                std::string region = "Top";
                if (!FitsFloat(px) || !FitsFloat(py) || !OptionalString(vertex, "region", region)) {
                    return LibraryError<std::unique_ptr<JianziContext>>("Glyph stroke node is invalid: " + source.key());
                }
                stroke.vertice.push_back({{static_cast<float>(px), static_cast<float>(py)},
                                          ParseVertexRegion(region)});
            }
            glyph.strokes.push_back(std::move(stroke));
        }
        if (!context->m_library.glyphs.emplace(source.key(), std::move(glyph)).second) {
            return LibraryError<std::unique_ptr<JianziContext>>("Duplicate glyph name: " + source.key());
        }
    }

    const auto add_natural = [&](const std::string& name, const std::string& type, std::u32string decoded) {
        const auto first = decoded.front(); // Glyph and alias names were validated nonempty above.
        context->m_natural_candidates[first].push_back({{name, type}, std::move(decoded)});
    };
    for (const auto& [name, glyph] : context->m_library.glyphs) {
        auto decoded = utf8::Decode(name);
        add_natural(name, glyph.type, std::move(*decoded.GetValue()));
    }
    const auto aliases = Member(library, "aliases");
    if (aliases && !aliases->is_array()) {
        return LibraryError<std::unique_ptr<JianziContext>>("Library aliases must be an array.");
    }
    std::set<std::string> alias_names;
    if (aliases) for (const auto& alias : *aliases) {
        const auto name_source = Member(alias, "alias");
        const auto target_source = Member(alias, "glyph");
        if (!name_source || !name_source->is_string() || !target_source || !target_source->is_string()) {
            return LibraryError<std::unique_ptr<JianziContext>>("Alias names and targets must be strings.");
        }
        const auto name = name_source->get<std::string>();
        const auto raw_target = target_source->get<std::string>();
        auto target = raw_target;
        target.erase(std::remove(target.begin(), target.end(), ' '), target.end());
        auto decoded = utf8::Decode(name);
        const auto target_decoded = utf8::Decode(target);
        // Match the web's default category for a direct glyph alias.
        // Formula and fallback targets still default to Other.
        const auto target_glyph = context->m_library.glyphs.find(target);
        std::string type = target_glyph != context->m_library.glyphs.end() ? target_glyph->second.type : "Other";
        const auto natural = Member(alias, "natural");
        if (natural && !natural->is_boolean())
            return LibraryError<std::unique_ptr<JianziContext>>("Alias natural must be a boolean.");
        const bool natural_annotation = natural && natural->get<bool>();
        if (!decoded || decoded.GetValue()->empty() || !target_decoded ||
            !OptionalString(alias, "type", type) || !alias_names.insert(name).second) {
            return LibraryError<std::unique_ptr<JianziContext>>(
                "Alias names and targets must be non-empty valid UTF-8 and names must be unique.");
        }
        // Annotation-only names constrain track boundaries, not single-glyph
        // natural parsing. Registering them here would create a self-reference.
        if (natural_annotation) {
            if (!raw_target.empty())
                return LibraryError<std::unique_ptr<JianziContext>>("Natural annotation alias target must be empty.");
            continue;
        }
        if (target.empty())
            return LibraryError<std::unique_ptr<JianziContext>>("Alias target must not be empty; enable natural explicitly.");
        context->m_library.aliases.emplace(name, target);
        // A glyph shadows an identically named alias, including its category.
        if (context->m_library.glyphs.find(name) == context->m_library.glyphs.end())
            add_natural(name, type, std::move(*decoded.GetValue()));
    }
    const auto compare = [](const NaturalCandidate& a, const NaturalCandidate& b) {
        return a.name.size() != b.name.size() ? a.name.size() > b.name.size() : a.info.name > b.info.name;
    };
    for (auto& entry : context->m_natural_candidates)
        std::sort(entry.second.begin(), entry.second.end(), compare);
    context->m_renderer = std::move(renderer);
    context->m_layout = layout;
    return Result<std::unique_ptr<JianziContext>>::Success(std::move(context));
}

JianziLibrary::JianziLibrary(std::unique_ptr<JianziContext> context) : m_context(std::move(context)) {}

JianziLibrary::~JianziLibrary() = default;

JianziLibrary::JianziLibrary(JianziLibrary&& other) noexcept = default;

JianziLibrary& JianziLibrary::operator=(JianziLibrary&& other) noexcept = default;

JianziLibrary::LayoutMetrics JianziLibrary::GetLayoutMetrics() const {
    return {m_context->m_layout.units_per_em, m_context->m_layout.baseline_y};
}

}  // namespace qin
