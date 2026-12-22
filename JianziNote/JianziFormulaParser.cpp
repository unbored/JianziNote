// Copyright (c) 2024 King
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#include "JianziContext.hpp"
#include "JianziParseInput.hpp"
#include "Utf8.hpp"
#include <functional>
#include <map>
#include <stack>

namespace qin {

namespace {
struct JianziOperator {
    std::function<Result<Jianzi>(const Jianzi&, const Jianzi&)> op;
    size_t priority;
};

const std::map<char32_t, JianziOperator> c_jianzi_operators = {
    {U'(', {{}, 0}},
    {U')', {{}, 0}},
    {U'\'', {{}, 0}},

    {U'^', {[](const Jianzi& j1, const Jianzi& j2) { return j1 ^ j2; }, 1}},

    {U'|', {[](const Jianzi& j1, const Jianzi& j2) { return j1 | j2; }, 2}},

    {U'&', {[](const Jianzi& j1, const Jianzi& j2) { return j1 & j2; }, 4}},
    {U'<', {[](const Jianzi& j1, const Jianzi& j2) { return j1 < j2; }, 3}},
    {U'/', {[](const Jianzi& j1, const Jianzi& j2) { return j1 / j2; }, 3}},

    {U'*', {[](const Jianzi& j1, const Jianzi& j2) { return j1 * j2; }, 5}},
};
}  // namespace

Result<Jianzi> JianziLibrary::Parse(const char* u8_str) const {
    ParseState state;
    return ParseImpl(u8_str, state);
}

Result<Jianzi> JianziLibrary::ParseImpl(const char* u8_str, ParseState& state) const {
    struct RestoreAliasPath {
        ParseState& state;
        size_t depth;
        ~RestoreAliasPath() { state.active_aliases.resize(depth); }
    } restore{state, state.active_aliases.size()};
    // An expansion owns its injected parenthesized prefix, not the original suffix.
    std::vector<size_t> alias_suffix_sizes;
    Jianzi result(*m_context);

    auto decoded_input = utf8::Decode(u8_str ? std::string_view(u8_str) : std::string_view{});
    if (!decoded_input) return Result<Jianzi>::Failure(*decoded_input.GetError());
    auto str = std::move(*decoded_input.GetValue());

    RemoveAsciiSpaces(str);

    if (str.empty()) return Result<Jianzi>::Success(std::move(result));

    // 前后添加括号，有利于后续处理
    str = U"(" + str + U")";

    std::stack<Jianzi> values;
    std::stack<char32_t> operators;

    // 定义使用运算符op进行运算的函数
    auto Calc = [&values](char32_t op) -> Result<void> {
        if (values.size() < 2) {
            return Result<void>::Failure(
                {JianziErrorCode::InvalidFormula, "Jianzi operator is missing an operand."});
        }

        auto v2 = values.top();
        values.pop();
        auto v1 = values.top();
        values.pop();

        const auto operation = c_jianzi_operators.find(op);
        if (operation == c_jianzi_operators.end() || !operation->second.op) {
            return Result<void>::Failure(
                {JianziErrorCode::InvalidFormula, "Jianzi formula contains an invalid operator."});
        }
        auto calculated = operation->second.op(v1, v2);
        if (!calculated) return Result<void>::Failure(*calculated.GetError());
        values.push(std::move(*calculated.GetValue()));
        return Result<void>::Success();
    };

    while (str.length() > 0) {
        while (!alias_suffix_sizes.empty() && str.size() <= alias_suffix_sizes.back()) {
            alias_suffix_sizes.pop_back();
            state.active_aliases.pop_back();
        }
        // 寻找运算符的位置，获得运算及优先级
        auto sub_pos = std::find_if(str.begin(), str.end(),
                                    [](char32_t c) { return c_jianzi_operators.find(c) != c_jianzi_operators.end(); });
        if (sub_pos != str.end()) {
            // 找到一个运算符，开始处理
            if (sub_pos != str.begin()) {
                // 不在字符串开头，先处理值
                const auto sub = str.substr(0, sub_pos - str.begin());

                auto encoded_name = utf8::Encode(sub);
                if (!encoded_name) return Result<Jianzi>::Failure(*encoded_name.GetError());
                const auto& name = *encoded_name.GetValue();
                if (m_context->m_library.glyphs.find(name) != m_context->m_library.glyphs.end()) {
                    values.push(Jianzi(*m_context, name.c_str()));
                } else {
                    const auto alias = m_context->m_library.aliases.find(name);
                    if (alias == m_context->m_library.aliases.end()) {
                        values.push(Jianzi(*m_context, name.c_str()));
                    } else {
                        if (std::find(state.active_aliases.begin(), state.active_aliases.end(), name) != state.active_aliases.end()) {
                            return Result<Jianzi>::Failure(
                                {JianziErrorCode::AliasCycle, "Recursive alias expansion: " + name});
                        }
                        if (++state.expansions > ParseState::ExpansionLimit) {
                            return Result<Jianzi>::Failure(
                                {JianziErrorCode::InvalidFormula, "Alias expansion limit exceeded."});
                        }
                        state.active_aliases.push_back(name);
                        alias_suffix_sizes.push_back(str.end() - sub_pos);
                        auto decoded_alias = utf8::Decode(alias->second);
                        if (!decoded_alias) return Result<Jianzi>::Failure(*decoded_alias.GetError());
                        str = U"(" + *decoded_alias.GetValue() + U")" + str.substr(sub_pos - str.begin());
                        continue;
                    }
                }
            }

            // 处理运算符
            char32_t c = *sub_pos;  // 当前字符

            if (c == U'(') {
                // 左括号，直接入栈
                operators.push(c);
            } else if (c == U')') {
                // 右括号，直到遇到左括号为止，进行计算
                char32_t op = 0;
                while (!operators.empty()) {
                    op = operators.top();
                    operators.pop();
                    if (op == U'(') {
                        // 遇到左括号停止
                        break;
                    } else {
                        // 进行运算
                        auto calculated = Calc(op);
                        if (!calculated) return Result<Jianzi>::Failure(*calculated.GetError());
                    }
                }
                if (op != U'(') {
                    return Result<Jianzi>::Failure(
                        {JianziErrorCode::InvalidFormula, "Jianzi formula has unmatched parentheses."});
                }
            } else if (c == U'\'') {
                // 引用，寻找配对引用并置换
                size_t curr_quote = sub_pos - str.begin();
                size_t next_quote = str.find(U'\'', curr_quote + 1);
                if (next_quote == str.npos) {
                    return Result<Jianzi>::Failure(
                        {JianziErrorCode::InvalidFormula, "Jianzi formula has an unmatched quote."});
                }
                // 生成算式
                const auto sub = str.substr(curr_quote + 1, next_quote - curr_quote - 1);
                auto sub_utf8 = utf8::Encode(sub);
                if (!sub_utf8) return Result<Jianzi>::Failure(*sub_utf8.GetError());
                auto natural = ParseNaturalImpl(sub_utf8.GetValue()->c_str(), state);
                if (!natural) return Result<Jianzi>::Failure(*natural.GetError());
                auto rep = utf8::Decode(*natural.GetValue());
                if (!rep) return Result<Jianzi>::Failure(*rep.GetError());
                // 替换内容
                str = U"(" + *rep.GetValue() + U")" + str.substr(next_quote + 1);
                continue;
            } else {
                // 普通算符

                const auto current = c_jianzi_operators.find(c);
                if (current == c_jianzi_operators.end()) {
                    return Result<Jianzi>::Failure(
                        {JianziErrorCode::InvalidFormula, "Jianzi formula contains an invalid operator."});
                }
                while (!operators.empty() && operators.top() != U'(') {
                    const auto previous = c_jianzi_operators.find(operators.top());
                    if (previous == c_jianzi_operators.end() ||
                        previous->second.priority < current->second.priority) break;
                    const char32_t op = operators.top();
                    operators.pop();
                    auto calculated = Calc(op);
                    if (!calculated) return Result<Jianzi>::Failure(*calculated.GetError());
                }
                operators.push(c);
            }
            // 仅保留找到的运算符之后的字符串
            str = str.substr(sub_pos - str.begin() + 1);
        } else {
            break;
        }
    }
    if (str.length() > 0) {
        // 已经没有运算符，剩下的是值
        auto name = utf8::Encode(str);
        if (!name) return Result<Jianzi>::Failure(*name.GetError());
        values.push(Jianzi(*m_context, name.GetValue()->c_str()));
    }

    // 将剩下的运算符算完
    while (!operators.empty()) {
        char32_t op = operators.top();
        operators.pop();
        if (op == U'(' || op == U')') {
            return Result<Jianzi>::Failure(
                {JianziErrorCode::InvalidFormula, "Jianzi formula has unmatched parentheses."});
        }
        // 进行运算
        auto calculated = Calc(op);
        if (!calculated) return Result<Jianzi>::Failure(*calculated.GetError());
    }

    if (values.empty()) return Result<Jianzi>::Success(std::move(result));
    if (values.size() != 1) {
        return Result<Jianzi>::Failure(
            {JianziErrorCode::InvalidFormula, "Jianzi formula is missing an operator."});
    }
    result = values.top();
    if (result.m_node) {
        const auto checked = Jianzi::LayoutEngine::Run(*result.m_node, m_context->m_layout, false);
        if (!checked) return Result<Jianzi>::Failure(*checked.GetError());
    }
    return Result<Jianzi>::Success(std::move(result));
}

}  // namespace qin
