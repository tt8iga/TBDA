# TBDA — The Best DAW for AI

*Built for AI. Heard by humans.*

Built with OpenAI GPT-6.2 Sol. 

TBDA is a native Windows DAW for creating background music with AI and editing arrangements in Studio. It supports Windows 10 and 11 x64. Download the Windows x64 bundle, extract it, and run **TBDA.exe**. [Download TBDA 1.0.0](release/TBDA-1.0.0-Windows-x64.zip)

## Listen to a demo

**Refraction at Dawn** was produced and exported in TBDA. The finished mix runs 1:23 at 48 kHz in 24-bit stereo.

- [Listen to or download Refraction at Dawn.wav](examples/Refraction%20at%20Dawn.wav)

The WAV is provided as a listening sample. TBDA's MIT license covers the software and its documentation. The track uses Miroslav Philharmonik 2, MODO BASS 2, MODO DRUM, and TBDA's built-in synth. [IK Multimedia License Agreement](https://ikmultimedia.com/en-us/pages/license-agreement)

## First launch

TBDA starts in **English** with the dark theme and an empty project. To try the 16-bar demo, choose **File → Open demo session**. Press **Space** in Studio to play or stop. Click the timeline or piano roll ruler, or drag the playhead to seek during playback or while stopped. Mute and solo keep playback running. TBDA sends MIDI notes and control changes along the timeline and plays audio from its built-in synth and VST3 instruments. Playback waits for plug-in initialization on first load. Instances stay loaded when playback stops.

Use **Settings** to change the language or theme. Preferences are saved in `%LOCALAPPDATA%\TBDA\settings.json`. Press **Ctrl+Tab** to switch between **Studio** and **CLI & Log**. Select a history row to inspect its JSON.

## Connect an MCP client

Set `command` to the absolute path to the executable.

    {
      "mcpServers": {
        "tbda": {
          "command": "C:\\Tools\\TBDA\\TBDA.exe",
          "args": ["--mcp"]
        }
      }
    }

TBDA requires no specific AI model or API key. Studio, MCP, and the standalone CLI share a local engine. From a shell, use `TBDA.exe --cli TOOL JSON`. In the CLI tab, run `session_status {}` to inspect the session or `tools` to list commands. [MCP reference](docs/MCP.md)

## Shortcuts and snapping

Press **F1** for the shortcut list. Use **M** and **S** to mute or solo the selected track, **[** and **]** to move between bars, **Home** and **End** to go to the start or end, **Ctrl+D** to duplicate a clip, and **Q** to quantize the selected clip.

The arrangement's **Snap** menu offers quarter, eighth, sixteenth, and thirty-second notes, plus triplet divisions. The grid applies to clip dragging, piano roll note entry and editing, and ruler seeking. Press **G** to toggle snapping or hold **Alt** while dragging to bypass it temporarily. The choice is saved in `settings.json`.

## MIDI editing and the FX rack

- Select a MIDI clip and use **−** or **+** to zoom the piano roll from 1× to 16×. Drag the top handle to resize the panel.
- Double-click the grid to add a note. Drag the note to change its pitch or position, drag its right edge to change its length, or click the velocity lane to change its velocity. Press **Delete** to remove the selected note.
- Use **Process** to reverse MIDI or audio, quantize to the selected grid, or transpose by an octave. Audio reversal runs before insert effects and requires a clip that does not overlap another clip on the same track.
- Use the mixer's **FX rack** to add, reorder, bypass, or remove VST3 effects. Select **Open** to display the native editor and **Apply** to save the edited plug-in state to the project.

## Projects and export

- **.tbda** projects contain compressed, formatted UTF-8 JSON with a checksum for corruption detection. Saving an opened legacy **.tessera** project creates a **.tbda** file beside it.
- WAV export converts offline floating-point PCM directly to 48 kHz, 24-bit stereo.
- Headroom protection applies a fixed gain reduction when needed. Stem exports use the same gain across all stems. Export adds no effects or dither.
- By default, a VST3 crash causes export to fail and preserves any existing mix WAV. Jobs started from **Export** run in the background and show their status in Studio.
- Splitting or duplicating a MIDI clip preserves its source. Autosave uses compressed recovery snapshots. The running engine keeps up to 24 undo or redo steps.

## VST3

VST3 plug-ins run in separate processes and exchange audio via shared memory. Real-time playback keeps active plug-in instances loaded. Offline exports and diagnostics use up to 4, 6, or 8 workers depending on available memory, and the offline per-track cache is capped at 96 MiB.

MCP can open an editor on a worker's private virtual desktop and use screenshots and coordinates to access settings unavailable through standard VST3 APIs. When a standard Windows file dialog is open, MCP can specify an existing file. Use `plugin_gui_commit` to save editor changes to the project.

To resolve an unfamiliar keyswitch, TBDA checks VST3 metadata and can look up an official manufacturer PDF. Manufacturer lookup needs an internet connection, and OCR needs the appropriate Windows language pack. Commercial plug-in authorization follows the vendor's requirements.

## LLM-assisted audibility checks

At startup, MCP advertises `tbda://skills/track-audibility`. Use `track_audit` to inspect MIDI note positions, transposed pitch ranges, channels, mute and solo settings, and routing. Specify an instrument track with `probe=true` to measure its dry response in memory. For keyswitches, unmapped percussion notes, or the final sound after processing, consult the official manual and render the relevant bars.

## Build

Use the pinned MinGW-w64 GCC 15.2.0 toolchain for x64 with UCRT, MCF, SEH, and runtime v13 rev0. Put `g++.exe` and `windres.exe` on `PATH` and run the following in Windows PowerShell or PowerShell. Tests require Python 3.10 or later.

    .\build.ps1
    .\build.ps1 -Tests

The build shows progress as it checks the toolchain, compiles sources, links the executable, and runs any requested tests. CI and redirected output show the same steps as text.

Enable optional tests with `TBDA_TEST_AUDIO=1` for Windows audio, `TBDA_TEST_GUI=1` for the virtual desktop and plug-in editor, `TBDA_TEST_OCR=1` for Windows OCR, and `TBDA_TEST_ONLINE=1` for official PDF retrieval. Use `TBDA_TEST_STALL=1` to test isolation of an unresponsive VST3 plug-in.

[Architecture](docs/ARCHITECTURE.md) · [Changelog](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) · [Third-party licenses and versions](THIRD-PARTY.md)

### Supported scope

Main plug-in audio buses support 32-bit floating-point mono or stereo. Offline rendering is limited to 300 seconds from the start of a project. Sidechains and real-time recording are outside the current scope. VST3 workers isolate crashes and GUI operations from the host. Installed plug-ins retain the running user's file permissions. Vendor-specific dialogs, GPU-only editors, and workflows that depend on global cursor coordinates may have limited compatibility.
