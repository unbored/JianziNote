// Native single-thread benchmark. Run from the repository root, see README.
#include "Jianzi.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>

using namespace qin;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using Samples = std::vector<double>;
using Inputs = std::vector<std::string>;

double ms(Clock::time_point start, Clock::time_point end = Clock::now()) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}
template<class T> T take(Result<T> result, const std::string& input) {
    if (!result) {
        std::cerr << input << ": " << result.GetError()->message << '\n';
        std::exit(2);
    }
    return std::move(*result.GetValue());
}
double percentile(Samples values, double q) {
    std::sort(values.begin(), values.end());
    return values.at(static_cast<size_t>(std::ceil(values.size() * q)) - 1);
}
Json stats(const Samples& values) {
    return {{"median",percentile(values,.5)},{"p95",percentile(values,.95)},
            {"min",percentile(values,.001)},{"runs",values}};
}

struct Totals {
    size_t paths = 0, rendered = 0, fallback = 0, missing = 0, empty = 0;
    bool operator==(const Totals& b) const {
        return paths==b.paths && rendered==b.rendered && fallback==b.fallback &&
               missing==b.missing && empty==b.empty;
    }
};
Totals play(const JianziLibrary& lib, const Inputs& inputs) {
    Totals sum;
    for (const auto& input: inputs) {
        const auto formula = take(lib.ParseNatural(input.c_str()), input);
        const auto glyph = take(lib.Parse(formula.c_str()), input);
        switch (glyph.GetStatus()) {
        case JianziStatus::Renderable:
            sum.paths += take(glyph.RenderPath(), input).size();
            ++sum.rendered; break;
        case JianziStatus::Fallback: ++sum.fallback; break;
        case JianziStatus::Missing: ++sum.missing; break;
        case JianziStatus::Empty: ++sum.empty; break;
        }
    }
    return sum;
}
Json measure(const JianziLibrary& lib, const Inputs& inputs) {
    const auto expected = play(lib, inputs);
    Samples times;
    for (int i=-2; i<31; ++i) {
        const auto begin = Clock::now();
        auto result = play(lib, inputs);
        const auto elapsed = ms(begin);
        if (!(result==expected)) std::exit(3);
        if (i>=0) times.push_back(elapsed);
    }
    return {{"count", inputs.size()}, {"renderable", expected.rendered},
            {"fallback", expected.fallback}, {"missing", expected.missing},
            {"empty", expected.empty}, {"commands", expected.paths}, {"ms", stats(times)}};
}

int main(int argc, char** argv) {
    if (argc!=2) return 1;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(f),{}};
    const auto score = Json::parse(std::cin, nullptr, false);
    if (bytes.empty() || !score.is_array() || score.size()!=11) return 1;
    Json out;
    Inputs inputs, unique, main;
    std::map<std::string,int> counts, roles;
    for (const auto& section: score) {
        out["sections"].push_back(section.size());
        for (const auto& entry: section) {
            const auto role = entry[0].get<std::string>();
            const auto text = entry[1].get<std::string>();
            ++roles[role];
            inputs.push_back(text);
            if (!counts[text]++) unique.push_back(text);
            if (role=="main" && text!=u8"。") main.push_back(text);
        }
    }
    if (inputs.empty() || main.empty()) return 1;
    out["roles"]=roles;
    out["compiler"]=_MSC_FULL_VER;
    Samples load;
    for (int i=-3;i<31;++i) {
        const auto start=Clock::now();
        auto result=JianziLibrary::Load(bytes.data(),bytes.size());
        const auto elapsed=ms(start);
        if (!result) { std::cerr << result.GetError()->message; return 2; }
        if (i>=0) load.push_back(elapsed);
    }
    out["load_ms"]=stats(load);
    auto lib=take(JianziLibrary::Load(bytes.data(),bytes.size()), "library");
    out["all"]=measure(lib,inputs);
    out["unique"]=measure(lib,unique);
    out["main"]=measure(lib,main);

    // Separate instrumented passes; never mix clock probes into headline totals.
    std::array<Samples,4> stages;
    std::map<std::string,Samples> by_input;
    std::map<std::string,int> fallback, missing;
    for (int i=-1;i<15;++i) {
        std::array<double,4> sums{};
        size_t commands=0;
        for (const auto& input: inputs) {
            const auto a=Clock::now();
            auto formula=take(lib.ParseNatural(input.c_str()),input);
            const auto b=Clock::now();
            auto glyph=take(lib.Parse(formula.c_str()),input);
            const auto c=Clock::now();
            sums[0]+=ms(a,b);
            sums[1]+=ms(b,c);
            if (glyph.GetStatus()!=JianziStatus::Renderable) {
                if (i==0 && glyph.GetStatus()==JianziStatus::Fallback) ++fallback[input];
                if (i==0 && glyph.GetStatus()==JianziStatus::Missing) ++missing[input];
                continue;
            }
            auto layout=take(glyph.GetLayout(),input);
            const auto d=Clock::now();
            auto path=take(layout.RenderPath(),input);
            const auto e=Clock::now();
            commands+=path.size();
            sums[2]+=ms(c,d);
            sums[3]+=ms(d,e);
            if (i>=0) by_input[input].push_back(ms(a,e)*1000);
        }
        if (commands!=out["all"]["commands"].get<size_t>()) return 4;
        if (i>=0) for (int j=0;j<4;++j) stages[j].push_back(sums[j]);
    }
    out["fallback"]=fallback;
    out["missing"]=missing;
    const char* names[]={"natural","parse","layout","render"};
    for (int j=0;j<4;++j) out["stage_ms"][names[j]]=stats(stages[j]);
    for (const auto& [name,times]:by_input)
        out["glyph_us"][name]={{"count",counts[name]},{"median",percentile(times,.5)}};
    std::cout << out.dump(2, ' ', true) << '\n';
}
