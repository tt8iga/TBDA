# Contributing

Set up the pinned Windows x64 toolchain from the [README](README.md) and run `./build.ps1 -Tests` in PowerShell. Add or update tests for the change and check the relevant MCP, CLI, and Studio workflows.

For audio changes, check PCM sample positions, levels, reproducibility, VST3 crash handling, and range rendering. For UI changes, test English and Japanese, dark and light themes, and keyboard controls.

Use `tests/vst_fixture.cpp` for plug-in integration tests. Keep commercial VST3 files, product manuals, and private projects out of the repository. When updating a dependency, update its pinned version, source reference, and license notice.
