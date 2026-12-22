// Copyright (c) 2024 King
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#pragma once
#include <optional>
#include <unordered_map>
#include <nlohmann/json_fwd.hpp>
#include "JianziGlyph.hpp"

namespace qin {

struct JianziInfo {
    std::string name;
    std::string type = "Other";
};

struct Jianzi::LibraryData {
    std::unordered_map<std::string, Glyph> glyphs;
    std::unordered_map<std::string, std::string> aliases;
};

struct JianziContext {
    static Result<std::unique_ptr<JianziContext>> Create(const nlohmann::json& library);

    Jianzi::LibraryData m_library;
    std::unique_ptr<StrokeDescRenderer> m_renderer;
    Jianzi::Layout m_layout;
    struct NaturalCandidate {
        JianziInfo info;
        std::u32string name;
    };
    std::unordered_map<char32_t, std::vector<NaturalCandidate>> m_natural_candidates;
};

}  // namespace qin
