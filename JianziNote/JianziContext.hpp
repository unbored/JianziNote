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
    size_t codepoint_count = 0;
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
    std::vector<JianziInfo> m_naturalList;
};

}  // namespace qin
