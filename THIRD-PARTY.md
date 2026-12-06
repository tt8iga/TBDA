# Dependency versions and licenses

| Dependency | Pinned version | License |
|---|---|---|
| nlohmann/json | 3.12.0 | MIT |
| Steinberg VST3 pluginterfaces | SDK 3.8.1, commit `4f547e8e102b47de4a8b8aaf343c73b700786372` | MIT |
| MinGW-w64 toolchain | x64, GCC 15.2.0, UCRT, MCF, SEH, rev0, MinGW-w64 runtime v13 | Component-specific licenses |
| Windows APIs | Windows 10/11 x64 | Windows terms of use |

Vendored header SHA-256

    nlohmann/json.hpp
    AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63

The pinned Steinberg sources are under `vendor/pluginterfaces`, and the nlohmann/json single header is at `vendor/json.hpp`. The executable statically links the JSON parser and the required portions of the C/C++ runtime and threading support. The GCC Runtime Library Exception applies to the GCC runtime. See [licenses/](licenses/) for individual notices. VST is a trademark of Steinberg Media Technologies GmbH. VST3 plug-ins and manuals are subject to their vendors' licenses.

- [nlohmann/json 3.12.0](https://github.com/nlohmann/json/releases/tag/v3.12.0)
- [Steinberg VST3 pluginterfaces](https://github.com/steinbergmedia/vst3_pluginterfaces/tree/4f547e8e102b47de4a8b8aaf343c73b700786372)
- [MinGW-w64 GCC 15.2.0 release](https://github.com/niXman/mingw-builds-binaries/releases/tag/15.2.0-rt_v13-rev0)
- [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html)
