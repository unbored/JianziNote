# 《白雪》原生 C++ 性能基线 · v3 d87cea9

Windows x64，AMD Ryzen AI 7 H 350，MSVC 19.38.33145，Release /O2 /MD，C++17，无异常，单线程。Typst 0.14.2 仅用于提取输入。两次独立进程，每项各预热 3 轮、记录 31 轮；合并 62 轮取中位数、最近秩 P95，不剔除离群值。原始计时、各字统计和输入文件哈希见 [d87cea9.json](d87cea9.json)。

| 项目 | 每轮输入 | 中位数 ms | P95 ms |
|---|---:|---:|---:|
| 内存 CBOR 加载（不含文件读取和销毁） | 1 个字库 | 19.119 | 23.646 |
| 整谱，字库已加载，保留重复 | 940 | 179.081 | 198.341 |
| 仅主字，不含句号、注释和行内标注 | 411 | 172.421 | 174.963 |
| 全谱按输入原文去重，保留首次出现顺序 | 233 | 125.174 | 126.373 |

整谱两次中位数为 179.371 / 178.104 ms；第二次有明显长尾，单轮最高 331.975 ms。后续对比优先参考同机多轮中位数，保留 P95 观察波动。去重组是单独的工作负载，不代表开启了缓存。

## 口径

- 使用 typst/jianpu/scores/白雪.typ 的十段和收音。调用 typst-jianzi 的 parse-track，按原项目的 kai 名称表拆分组与注释，忽略占位，按段在轨道后追加旋律里的显式行内标注。不是旧版 jianpu-ly 文本，也不模拟 Typst 的缓存或排版调用顺序。
- 主字 411、句号 53、注释 473、行内标注 3。每轮 699 次可渲染，共 77,506 条路径命令；241 次 Fallback（24 种，主字中仅“上”一次），Missing 和 Empty 均为 0。Fallback 只计状态判定，不生成外部字体轮廓。去重后 209 次可渲染，33,031 条路径命令。
- 计时从 ParseNatural 到 Parse，Renderable 再执行 RenderPath，含临时对象销毁。无 SVG 编码、WASM 调用、Typst 排版及文件 I/O。解析或渲染报错会终止程序。
- 另做两组各预热 1 次、计时 15 次的分阶段测试，合并中位数：自然输入 4.438 ms、公式解析与验证 2.939 ms、GetLayout 144.016 ms、布局快照 RenderPath 26.546 ms。布局约占四阶段合计的 81%，含求解器内部的实际轮廓测量。分阶段计时含探针开销、未覆盖全部销毁，与整谱计时不可直接相加比较。
- 按各进程的单字总耗时中位数取均值，乘出现次数，贡献较高的是“大五六绰抹七”2 × 17.00 ms、“大七六抹挑五”2 × 7.67 ms、“大六半抹勾六”1 × 15.10 ms、“大七六抹七”2 × 7.23 ms、“名十虚罨七”1 × 10.86 ms。合计约 89.77 ms，是估算值，不是独立计时。

## 复测

在仓库根目录、VS x64 开发环境（PowerShell 7，UTF-8）运行。假定已配置现有 build 和 vcpkg，外部目录结构同本机。用同一份字库和谱，先核对 JSON 中的 SHA-256、计数与命令数，再比较时间。

```powershell
cmake --build build --config Release --target JianziNote
cl /nologo /std:c++17 /O2 /DNDEBUG /utf-8 /MD /EHs-c- /D_HAS_EXCEPTIONS=0 /DJSON_NOEXCEPTION /IJianziNote /Ibuild\vcpkg_installed\x64-windows\include /Fo:build\baixue.obj /Fe:build\baixue.exe benchmarks\baixue\baseline.cpp build\JianziNote\Release\JianziNote.lib
& D:/tools/typst/typst.exe query --root E:/projects benchmarks/baixue/extract.typ '<workload>' --one --field value | build/baixue.exe ../../typst/typst-jianzi/assets/libraries/kai.cbor
```

最后一条命令输出一次进程的 JSON，运行两次即可复现采样流程。若改变谱面语法或文件路径，请相应调整 extract.typ。
