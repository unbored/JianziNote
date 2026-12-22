// Copyright (c) 2024 King
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#pragma once
#include <algorithm>
#include <string>
#include "Jianzi.hpp"

namespace qin {
struct JianziLibrary::ParseState {
    static constexpr std::size_t ExpansionLimit = 1024;
    std::vector<std::string> active_aliases;
    std::size_t expansions = 0;
};

inline void RemoveAsciiSpaces(std::u32string& value) {
    value.erase(std::remove(value.begin(), value.end(), U' '), value.end());
}
}  // namespace qin
