#include "Jianzi.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
using namespace qin;
using Json=nlohmann::json;
int main(int argc, char** argv) {
    if (argc!=4) return 1;
    std::ifstream libFile(argv[1],std::ios::binary), inputFile(argv[2],std::ios::binary);
    std::ofstream dump(argv[3],std::ios::binary);
    std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(libFile), {}};
    auto lib=JianziLibrary::Load(bytes.data(),bytes.size());
    auto score=Json::parse(inputFile,nullptr,false);
    if (!lib || !score.is_array() || score.size()!=11 || !dump) return 2;
    size_t count=0, commands=0;
    std::array<size_t,4> status{};
    auto error=[&](const JianziError& e) {std::cerr<<"input "<<count<<": "<<e.message<<'\n';return 3; };
    for (const auto& section:score) for (const auto& entry:section) {
        const auto text=entry[1].get<std::string>();
        ++count;
        auto natural=lib.GetValue()->ParseNatural(text.c_str());
        if (!natural) return error(*natural.GetError());
        auto glyph=lib.GetValue()->Parse(natural.GetValue()->c_str());
        if (!glyph) return error(*glyph.GetError());
        auto& value=*glyph.GetValue();
        auto kind=value.GetStatus();
        ++status.at(static_cast<size_t>(kind));
        auto row=Json::array({entry,*natural.GetValue(),value.GetName(),static_cast<int>(kind),
            value.GetFallbackName(),value.GetMissingNames()});
        dump<<row.dump()<<'\n';
        if (kind!=JianziStatus::Renderable) continue;
        auto paths=value.RenderPath();
        if (!paths) return error(*paths.GetError());
        commands+=paths.GetValue()->size();
        dump<<paths.GetValue()->size()<<'\n';
        for (const auto& path:*paths.GetValue()) {
            dump<<static_cast<int>(path.key)<<' '<<path.pts.size();
            for (const auto& p:path.pts) for (const float coordinate:{p.x,p.y}) {
                uint32_t bits;
                static_assert(sizeof(bits)==sizeof(coordinate));
                std::memcpy(&bits,&coordinate,sizeof(bits));
                dump<<' '<<std::hex<<std::setw(8)<<std::setfill('0')<<bits<<std::dec
                    <<' '<<std::fixed<<std::setprecision(4)<<coordinate;
            }
            dump<<'\n';
        }
    }
    std::cout<<count<<" inputs; "<<commands<<" commands; "
      <<status[1]<<" renderable; "<<status[2]<<" fallback; "
      <<status[3]<<" missing; "<<status[0]<<" empty\n";
    return !(dump && count==940 && commands==77506 && status==std::array<size_t,4>{0,699,241,0});
}
