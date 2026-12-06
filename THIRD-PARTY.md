# 依存バージョンとライセンス

| 対象 | 固定バージョン | ライセンス |
|---|---|---|
| nlohmann/json | 3.12.0 | MIT |
| Steinberg VST3 pluginterfaces | SDK 3.8.1、4f547e8e102b47de4a8b8aaf343c73b700786372 | MIT |
| MinGW-w64 toolchain | x64、GCC 15.2.0、UCRT、MCF、SEH、rev0、MinGW-w64 runtime v13 | 各コンポーネントのライセンス |
| OSの標準API | Windows 10/11 x64 | Windowsの利用条件 |

入力ヘッダーのSHA-256

    nlohmann/json.hpp
    AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63

Steinbergの依存はリポジトリの固定コミットのソースをvendor/pluginterfaces、nlohmann/jsonの単一ヘッダーをvendor/json.hppに同梱しています。EXEにはJSONパーサー、C/C++ランタイム、スレッドサポートの必要部分が静的に含まれます。GCCのランタイムにはGCC Runtime Library Exceptionが適用されます。個別の通知文は licenses/ を参照してください。VSTはSteinberg Media Technologies GmbHの商標です。VST3プラグインやマニュアルは、各提供元のライセンスに従います。

- [nlohmann/json 3.12.0](https://github.com/nlohmann/json/releases/tag/v3.12.0)
- [Steinberg VST3 pluginterfaces](https://github.com/steinbergmedia/vst3_pluginterfaces/tree/4f547e8e102b47de4a8b8aaf343c73b700786372)
- [MinGW-w64 GCC 15.2.0配布](https://github.com/niXman/mingw-builds-binaries/releases/tag/15.2.0-rt_v13-rev0)
- [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html)
