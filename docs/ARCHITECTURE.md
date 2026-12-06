# Architecture

| Modules | Responsibilities |
|---|---|
| `project`, `midi`, `demo`, `snap` | Project model, timeline, reference and range validation, Standard MIDI Files, demo project |
| `storage` | .tbda header, checksum, compression, and legacy .tessera migration |
| `synth`, `render`, `realtime`, `wave`, `player`, `analysis` | Synthesis, track and bus processing, incremental caching, offline WAV, playback, and audio features |
| `vst`, `vst_worker`, `vst_editor` | VST3 ABI, main buses, isolated workers, and private desktops and editors |
| `keyswitch` | VST3 keyswitches, official manual retrieval, and Windows OCR |
| `engine`, `preview`, `track_audit`, `catalog`, `transport` | Transactions, history, autosave, export jobs, MCP, and local IPC |
| `ui`, `ui_detail`, `piano`, `rack`, `shortcuts` | Studio, piano roll, FX rack, CLI, and MCP JSON viewer |

## Processes and rendering

Studio uses a native Win32 window. The local engine accepts multiple named-pipe connections under the same user account. Mixdown, waveform analysis, and playback preparation take a project snapshot and release the edit lock before processing. Export and analysis run one job at a time, with up to three independent instrument tracks processed in parallel per job. Real-time playback uses dedicated VST instances independently of WAV export. Reverse-audio regions are prepared in memory.

The engine mixes stereo floating-point audio at 48 kHz and routes processed tracks through sends, buses, and the master. Cache keys include sample count, tempo and meter, clip ranges, source material, synth settings, plug-in settings and modification time, and relevant automation. Fader, pan, and send settings are applied after the cache stage. A track edit recomputes the affected stage and remixes downstream buses. The cache is capped at 96 MiB and holds only entries up to 48 MiB. Render ranges with an offset are calculated from the start of the project and then sliced.

WAV export converts float audio to PCM24 in small blocks, flushes a temporary file, and atomically replaces the destination. Playback triggers MIDI and CC in blocks of up to 1024 frames and processes tracks, inserts, sends, buses, and the master before sending audio to Windows waveOut. Independent VSTs receive processing requests in parallel. Short fades smooth mute, solo, and seek transitions. At routing joins, latency compensation aligns branches. Seeking releases previous notes and resends held notes and CC state at the destination. Headroom protection detects peaks above full scale and applies a common fixed gain when enabled. VST3 failures abort export by default. Stem exports replace each WAV independently.

## VST3

Each x64 worker instance runs inside a Windows Job Object. The offline pool holds up to 4, 6, or 8 workers based on available RAM. It preserves open editors and evicts the oldest idle workers when space is needed. Each render ends its processing session while keeping the plug-in instance and preset loaded. Audio and progress use shared memory. Real-time workers process in `kRealtime` and synchronize each block request and response with events. The host isolates workers that miss their deadline, and a watchdog terminates workers that stop reporting progress. Control messages use events and small JSON files.

VST instruments warm up with silence before receiving MIDI. The renderer compensates for reported latency by advancing the output and flushing the tail with zeros. It rejects output if latency changes during processing. Plug-in metrics include DSP call time relative to audio duration and private memory usage.

AI operations use a private Win32 desktop. Selecting **Open** in Studio uses the same worker isolation and opens the editor on the normal Windows desktop for manual interaction. The host maps image coordinates to the editor or dialog in the same process. Job Objects and private desktops isolate crashes and GUI operations. Plug-ins run with the current user's permissions.

## File format

The container starts with eight bytes for `TBDA CR LF SUB LF`, followed by a four-byte version number (1), an eight-byte uncompressed length, a 64-byte lowercase hexadecimal SHA-256 checksum, and an XPRESS Huffman payload. Integers use little-endian encoding. The payload expands to UTF-8 JSON with two-space indentation and a final line feed. It contains `format=tbda.session` and `version=2`. Use `session_get` to inspect the document through the public API.

When a legacy JSON file with `format=tessera.session` and `version=1` is opened, TBDA validates and migrates the model in memory. The migrated project saves as `.tbda`. Recovery, undo, and redo use compressed snapshots.

## Automated verification

Standard tests cover MIDI round trips, legacy migration, compressed-file corruption detection, incremental caching, audio analysis, PCM24, ADPCM, MCP, background export, VST3 reuse, plug-in crashes, and sample-accurate latency. Optional audio tests check real-time VST output, note chasing on seek, and latency. The [README](../README.md) lists the environment variables for private desktop, OCR, and online PDF tests.
