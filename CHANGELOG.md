# Changelog

## 1.0.0

- Stream MIDI notes and CC to VST3 in real time and play audio in short blocks. Save WAV files through the export commands.
- Add `track_audit` for track pitch ranges and instrument response, plus an LLM audibility-check workflow.
- Add snapping and shortcuts for moving and duplicating clips, navigation, mute, solo, and quantization.

## Pre-release development history

### 2.1.0

- Prepared audio after opening a project and processed independent VST tracks in parallel.
- Kept playback running during mute, solo, and seek. Reduced interruptions and clicks at transitions, and warmed up VST instruments silently before sending the first MIDI note.
- Added piano roll zoom and height adjustment, along with note entry, movement, length, velocity, and deletion.
- Added VST insertion, reordering, and manual editing from the FX rack, plus MIDI reversal, audio reversal, quantization, and transposition.

### 2.0.0

- Renamed the app and executable to TBDA and the MCP server to `tbda`.
- Introduced the `.tbda` project format, which stores formatted JSON compressed with XPRESS Huffman, and support for opening legacy `.tessera` projects.
- Added per-track incremental caching, background export, VST3 shared memory, and persistent workers.
- Added headroom protection and failure handling to direct PCM24 export.
- Added private VST3 desktops, screenshots, coordinate-based controls, standard file selection, and GUI state capture.
- Added the piano roll, velocity and CC views, FX rack, plug-in performance display, and MCP JSON viewer.
- Added a built-in AI skill for preserving the source sound and applying processing only as needed.
