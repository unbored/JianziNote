// Copyright (c) 2024 King
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#include "JianziContext.hpp"
#include "JianziParseInput.hpp"
#include "Utf8.hpp"
#include <tuple>

namespace qin {

Result<std::string> JianziLibrary::ParseNatural(const char* u8_str) const {
    ParseState state;
    return ParseNaturalImpl(u8_str, state);
}

Result<std::string> JianziLibrary::ParseNaturalImpl(const char* u8_str, ParseState& state) const {
    // 初始化输入
    auto decoded_input = utf8::Decode(u8_str ? std::string_view(u8_str) : std::string_view{});
    if (!decoded_input) return Result<std::string>::Failure(*decoded_input.GetError());
    auto input = std::move(*decoded_input.GetValue());
    RemoveAsciiSpaces(input);
    size_t input_length = input.length();

    if (input_length == 0) {
        // 无字符
        return Result<std::string>::Success(std::string{});
    } else if (input.front() == U'(' && input.back() == U')') {
        // 内容为公式，原样返回
        return utf8::Encode(input);
    }

    // Compare complete segmentations rather than committing to a longest
    // name at each position. Unknown codepoints dominate token count; when
    // both tie, leaving a grace prefix separate preserves the complete action.
    struct Candidate {
        const JianziInfo* info;
        std::u32string text;
    };
    std::vector<Candidate> candidates;
    for (const auto& info : m_context->m_naturalList) {
        auto decoded = utf8::Decode(info.name);
        if (!decoded) return Result<std::string>::Failure(*decoded.GetError());
        candidates.push_back({&info, std::move(*decoded.GetValue())});
    }
    struct Segmentation {
        size_t unknown = 0;
        size_t tokens = 0;
        size_t non_grace = 0;
        size_t next = 0;
        const JianziInfo* info = nullptr;
        bool reachable = false;
    };
    std::vector<Segmentation> best(input_length + 1);
    best[input_length].reachable = true;
    for (size_t position = input_length; position-- > 0;) {
        auto consider = [&](const JianziInfo* info, size_t length) {
            const auto& suffix = best[position + length];
            if (!suffix.reachable) return;
            Segmentation proposed = suffix;
            proposed.unknown += info ? 0 : 1;
            proposed.tokens += 1;
            proposed.non_grace += info &&
                (info->type == "GraceAbove" || info->type == "GraceSide") ? 0 : 1;
            proposed.next = position + length;
            proposed.info = info;
            auto& current = best[position];
            if (!current.reachable ||
                std::tie(proposed.unknown, proposed.tokens, proposed.non_grace) <
                std::tie(current.unknown, current.tokens, current.non_grace)) {
                current = proposed;
                current.reachable = true;
            }
        };
        // Candidates keep the existing longest-name order as a deterministic
        // final tie-breaker. Same-name glyphs already shadow aliases at load.
        for (const auto& candidate : candidates) {
            if (input.compare(position, candidate.text.size(), candidate.text) == 0)
                consider(candidate.info, candidate.text.size());
        }
        consider(nullptr, 1);
    }
    std::vector<JianziInfo> info_list;
    for (size_t position = 0; position < input_length; position = best[position].next) {
        if (best[position].info) {
            info_list.push_back(*best[position].info);
        } else {
            auto encoded = utf8::Encode(input.substr(position, 1));
            if (!encoded) return Result<std::string>::Failure(*encoded.GetError());
            info_list.push_back({std::move(*encoded.GetValue()), "Other", 1});
        }
    }

    // 开始根据规则进行运算符号拼装
    std::string ret;

    // 处理连串数字。左闭右开区间
    auto ProcessNumbers = [&](size_t start_pos, size_t end_pos) {
        size_t p = start_pos;
        ret += "(" + info_list[p++].name;
        while (p < end_pos) {
            if (info_list[p].type != "Number") {
                // 后方已不是数字，终止
                break;
            }
            ret += "/" + info_list[p++].name;
        }
        ret += ")";

        return p;
    };

    size_t pos = 0;
    std::string prev_type;
    while (pos < info_list.size()) {
        if (pos > 0) {
            // 跟着前面的指法，加一个运算符
            if (prev_type == "Left" || prev_type == "LeftAlone") {
                ret += "^";
            }
            // else if (prev_type == "GraceAbove")
            // {
            //     ret += "^";
            // }
            else if (prev_type == "GraceSide") {
                ret += "<";
            } else {
                ret += "/";
            }
        }
        prev_type = info_list[pos].type;  // 为下一个字做准备

        const auto current_name = info_list[pos].name;
        const auto group_start = ret.size();
        ret += info_list[pos++].name;

        // Capsule placement takes precedence over ordinary natural-input types.
        // Keep the specialized MainComplex/MainShu grouping rules below.
        if (pos < info_list.size() && prev_type != "MainComplex" && prev_type != "MainShu") {
            const auto current = ParseImpl(current_name.c_str(), state);
            if (!current && (current.GetError()->code == JianziErrorCode::AliasCycle ||
                             state.expansions > ParseState::ExpansionLimit))
                return Result<std::string>::Failure(*current.GetError());
            if (current && current.GetValue()->m_node && current.GetValue()->m_node->glyph &&
                current.GetValue()->m_node->glyph->capsule) {
                ret += "*";
                if (info_list[pos].type == "Number") {
                    pos = ProcessNumbers(pos, info_list.size());
                    continue;
                }
                std::string remaining;
                for (size_t i = pos; i < info_list.size(); ++i) remaining += info_list[i].name;
                auto content = ParseNaturalImpl(remaining.c_str(), state);
                if (!content) return content;
                ret += "(" + *content.GetValue() + ")";
                return Result<std::string>::Success(std::move(ret));
            }
        }

        // 修饰动作作用于后续完整动作组，而不是仅与下一个减字拼接。
        // 显式加括号限定其作用域，不改变公式优先级及左手组后的 ^。
        if ((prev_type == "GraceSide" || prev_type == "GraceAbove") && pos < info_list.size()) {
            std::string remaining;
            for (size_t i = pos; i < info_list.size(); ++i) remaining += info_list[i].name;
            auto content = ParseNaturalImpl(remaining.c_str(), state);
            if (!content) return content;
            ret.insert(group_start, "(");
            ret += (prev_type == "GraceSide" ? "<(" : "/(");
            ret += *content.GetValue() + "))";
            return Result<std::string>::Success(std::move(ret));
        }

        // 左手指法
        if (prev_type == "Left") {
            // 后续是数字，处理数字
            if (pos < info_list.size() && info_list[pos].type == "Number") {
                ret += "&";
                pos = ProcessNumbers(pos, info_list.size());
            }
        }

        // 主字
        else if (prev_type == "Main") {
            if (pos < info_list.size() && info_list[pos].type == "Number") {
                // 后续跟的是数字，全部放入
                ret += "*";
                pos = ProcessNumbers(pos, info_list.size());
            }
        }

        // 复杂减字
        else if (prev_type == "MainComplex" || prev_type == "MainShu") {
            // 后续还有内容
            if (pos < info_list.size()) {
                // 确定运算符
                std::string op = "&";
                if (prev_type == "MainShu") {
                    op = "|";
                }

                // 后续跟的是数字，为弦号
                if (info_list[pos].type == "Number") {
                    // 对于有竖笔的减字，单个数字应当放在下方。因此需要先计算数字个数
                    size_t number_count = 0;
                    size_t n = pos;
                    while (n < info_list.size()) {
                        if (info_list[n++].type == "Number") {
                            ++number_count;
                        } else {
                            break;
                        }
                    }
                    if (number_count == 1 && prev_type == "MainShu") {
                        ret += "/(" + info_list[pos++].name;
                    } else {
                        ret += "*(" + info_list[pos++].name;
                    }
                    // 后续继续跟的是数字，再取一个
                    if (pos < info_list.size() && info_list[pos].type == "Number") {
                        ret += op + info_list[pos++].name;
                    }
                    ret += ")";
                }
                // 后续跟的是左手指法
                else if (info_list[pos].type == "Left" || info_list[pos].type == "LeftAlone") {
                    // 多加一个括号便于处理
                    ret += "*((" + info_list[pos++].name;
                    // 后续为左手指法，先统计指法后的数字个数，应当留出一个数字作为弦
                    size_t number_count = 0;
                    size_t n = pos;
                    while (n < info_list.size()) {
                        if (info_list[n++].type == "Number") {
                            ++number_count;
                        } else {
                            break;
                        }
                    }
                    if (number_count > 1) {
                        ret += "&";
                        // 留下最后一个数字
                        pos = ProcessNumbers(pos, pos + number_count - 1);
                        ret += "/" + info_list[pos++].name;
                    } else if (number_count == 1) {
                        ret += "/" + info_list[pos++].name;
                    }
                    ret += ")";

                    // 后续再接一个左手指法
                    if (pos < info_list.size() &&
                        (info_list[pos].type == "Left" || info_list[pos].type == "LeftAlone")) {
                        ret += op + "(" + info_list[pos++].name;
                        // 再来一次：后续为左手指法，先统计指法后的数字个数，应当留出一个数字作为弦
                        size_t number_count = 0;
                        size_t n = pos;
                        while (n < info_list.size()) {
                            if (info_list[n++].type == "Number") {
                                ++number_count;
                            } else {
                                break;
                            }
                        }
                        if (number_count > 1) {
                            ret += "&";
                            // 留下最后一个数字
                            pos = ProcessNumbers(pos, pos + number_count - 1);
                            ret += "/" + info_list[pos++].name;
                        } else if (number_count == 1) {
                            ret += "/" + info_list[pos++].name;
                        }
                        ret += ")";
                    }
                    // 把括号对上
                    ret += ")";
                }
            }
        }
    }

    return Result<std::string>::Success(std::move(ret));
}

}  // namespace qin
