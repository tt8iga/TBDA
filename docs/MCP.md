# MCP reference

Run `TBDA.exe --mcp` to exchange one UTF-8 JSON-RPC message per line over standard input and output. TBDA supports `server/discover` and request metadata for 2026-07-28, plus `initialize` for 2025-11-25, 2025-06-18, 2025-03-26, and 2024-11-05. MCP can access the local engine with Studio closed. Studio, the CLI, and MCP from the same TBDA version series share a session when they use the same `TBDA_HOME`. The `snapEnabled` and `snapGrid` settings apply to UI editing. MCP tick arguments are used as supplied.

Use `tools/list` for each tool's `inputSchema`, `description`, and `required` properties. Successful calls return text in `content` and `structuredContent` with supported protocol versions. Errors set `isError` and include details. When `audio_preview` has no `path`, it returns IMA ADPCM as `audio/wav` content. Connections using 2024-11-05 receive Base64 in the JSON text instead.

## Tools

| Area | Tools |
|---|---|
| Session | `session_status`, `session_get`, `session_new`, `session_open`, `session_save`, `session_undo`, `session_redo`, `session_batch`, `session_history`, `session_audit_get`, `session_shutdown` |
| Settings | `settings_get`, `settings_set` |
| Arrangement | `timeline_tempo`, `timeline_meter`, `track_add`, `track_remove`, `track_mix`, `track_audit`, `source_create`, `source_fork`, `clip_place`, `clip_edit`, `clip_duplicate`, `clip_remove`, `clip_split_bars`, `automation_set` |
| MIDI | `midi_import`, `midi_export`, `midi_original`, `clip_midi_get`, `clip_midi_edit`, `clip_transform` |
| Synthesis | `synth_schema`, `synth_get`, `synth_set`, `sfx_place` |
| VST3 | `plugin_scan`, `plugin_probe`, `plugin_add`, `plugin_remove`, `plugin_move`, `plugin_bypass`, `plugin_parameters`, `plugin_set`, `plugin_preset_load`, `plugin_preset_save`, `plugin_performance`, `plugin_gui_open`, `plugin_gui_manual_open`, `plugin_gui_screenshot`, `plugin_gui_action`, `plugin_gui_file`, `plugin_gui_commit`, `plugin_gui_close`, `keyswitch_resolve`, `keyswitch_place` |
| Playback and export | `transport_play`, `transport_stop`, `transport_seek`, `audio_render`, `audio_render_start`, `audio_render_status`, `audio_render_cancel`, `audio_analyze`, `audio_preview` |

## Production workflow

The required built-in production skill is included in the server instructions returned by both `initialize` and `server/discover`. Clients can also read the same text from `tbda://skills/audio-production` with `resources/read`. Read it before composing or editing. It sets the rhythm and groove checks, the 960 PPQ timing grid, C4 = MIDI 60, channel and velocity ranges, and CC conventions.


1. Call `session_status` for settings and playback position, and `session_get` for track and source IDs.
2. Create an `instrument` or `bus` track with `track_add`. `synth_set` fills omitted settings with defaults to create a complete patch. `synth_schema` describes synthesis modes, envelopes, LFOs, and the modulation matrix.
3. Import MIDI with `midi_import` using `path` or `base64`. To author notes directly, use `source_create` with `notes` and `cc`. Use `sfx_place` to place a sound effect by pitch, duration, and velocity.
4. Assign source material to a track and time position with `clip_place`. Clips that share a source can have independent positions, offsets, lengths, transpose values, and velocity multipliers.
5. Use `audio_analyze` and `audio_preview` to check selected bars. Adjust the mix with `track_mix` and `automation_set`.
6. Use `session_save` and `audio_render` to save a project and WAV. Supply `stemsDir` to write individual track and bus WAVs.

Minimal source example

    {
      "name": "Pulse",
      "length": 3840,
      "notes": [
        {"tick": 0, "length": 900, "key": 60, "velocity": 93, "channel": 0},
        {"tick": 960, "length": 850, "key": 67, "velocity": 85, "channel": 0}
      ],
      "cc": [{"tick": 0, "cc": 1, "value": 40, "channel": 0}]
    }

Time uses 960 ticks per quarter note and one-based bar numbers. Supply either `tick` or `bar` for a position. Bar length follows the time signature at that position. MIDI channels are 0–15, and note and CC numbers are 0–127. Mixer gain ranges from −100 to +12 dB, and pan ranges from −1 to +1. Each element in `sends` specifies `bus`, `gain`, and `pre`. Routing is a directed acyclic graph. Set `track_mix`'s `toggle` to `mute` or `solo` to flip the current value.

`source_fork` preserves the original source ID and assigns a new ID to the edited source. To point an existing clip to the new source, set `values.source` in `clip_edit`. `session_batch` accepts an `operations` array of `{name, arguments}` objects and applies a valid batch as one undo step. Supply a unique `id` to `track_add`, `source_create`, or `clip_place` so later operations in the same batch can refer to it.

`automation_set` takes `points` as a series of `{tick, value}` objects in ascending tick order. Supported targets are `gain`, `pan`, `cutoff`, and `plugin:<instance ID>:<parameter ID>`. VST3 parameters use normalized values from 0 to 1. `plugin_parameters` reports IDs, display names, defaults, current values, and display strings.

`clip_midi_get` returns the source note array, CC events, and project revision for a clip. `clip_midi_edit` supports `add`, `update`, and `remove`. For `update` and `remove`, `index` is the zero-based position in the array. `note.tick` is relative to the source. Supply both `expectedSource` and `revision` when edits may overlap. Editing creates an independent source for the edited clip.

`clip_transform` supports `reverse_midi`, `reverse_audio`, `quantize`, and `transpose`. `reverse_audio` reverses the synthesized clip region before insert effects and requires that it not overlap another clip on the same track.

## Track audibility and pitch range

Read `tbda://skills/track-audibility` with `resources/read`, or request `track-audibility` with `prompts/get`. The MCP startup instructions also point to this workflow.

    track_audit {}
    track_audit {"track":"TRACK_ID","probe":true,"maxProbes":12}
    track_audit {"track":"TRACK_ID","probeKeys":[28,35,40],"channel":0,"velocity":96,"minKey":36,"maxKey":84}

`firstBar` and `bars` set the range to audit. Probes using `probeKeys` or `probe` require one instrument track. Results include counts by transposed pitch and the peak, RMS, and background level for each tested key, classified as `response`, `no_response`, or `inconclusive`. Probes send MIDI to the dry instrument. Use `keyswitch_resolve`, `audio_analyze`, and `audio_preview` to check articulations in context and the final output after effects.

## Keyswitches

Read `tbda://skills/vst-keyswitch` with `resources/read` or request `vst-keyswitch` with `prompts/get`.

    keyswitch_resolve {"track":"TRACK_ID","instrument":"Exact library and patch","articulation":"Legato"}
    keyswitch_place {"track":"TRACK_ID","articulation":"Legato","tick":900,"length":45,"channel":0}

`keyswitch_resolve` prioritizes matches from the VST3 `IKeyswitchController` for the requested bus and channel. When that information is unavailable and the vendor domain can be verified, TBDA checks known PDFs, searches that domain, and looks for PDF links on official pages. Supply a verified official PDF as `pdfUrl`, adjust OCR coverage with `firstPage` and `pages`, or set `refresh` to fetch again.

When the plug-in identifies a single key, `keyswitch_place` adds a short MIDI trigger to the track. PDF results include page numbers and excerpts. Confirm a PDF-derived result by supplying the numeric MIDI note as `key`. Key names and octave labels vary across products. Search availability, PDF access, authorization, OCR language, and page quality can affect results.

## Audio output and analysis

WAV exports use 48 kHz stereo PCM24. `audio_preview` uses stereo IMA ADPCM WAV at the same sample rate, with a 35-second limit for inline responses. `audio_analyze` uses `featureFrames` to divide the output into 1–128 evenly spaced analysis intervals. Short audio may yield fewer frames. Chroma bins are ordered C, C#, D, D#, E, F, F#, G, G#, A, A#, B. Peak refers to sample peak. Integrated LUFS uses 48 kHz K-weighting and absolute and relative gates. It returns `null` when the analyzed range is shorter than 400 ms or no block passes the gates.

- [Model Context Protocol 2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28)
- [Model Context Protocol 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25)
- [Steinberg IKeyswitchController](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/classSteinberg_1_1Vst_1_1IKeyswitchController.html)

## VST3 editors

Use `plugin_parameters`, `plugin_set`, and `plugin_preset_load` for settings exposed by the standard API.

1. Pass the instance ID to `plugin_gui_open`.
2. Call `plugin_gui_screenshot` for an `image/png` and find its width, height, and `imageId` in `structuredContent`.
3. Pass `imageId` and `action` to `plugin_gui_action`. Actions `click`, `double_click`, `move`, and `scroll` take image-relative `x` and `y`. `drag` also takes `toX` and `toY`. Use `text` for text input and `key` for keys. Take a new screenshot after a dialog opens or the editor resizes.
4. When the standard Windows file dialog opens, pass the absolute path to an existing file to `plugin_gui_file`.
5. Call `plugin_gui_commit` to save changes and `plugin_gui_close` to close the editor.

Screenshot metadata includes the capture method (print-window, native-child, or window-dc). TBDA tries native child views and the window device context when the initial capture is blank. If no method returns usable editor pixels, the tool reports an error. Try again after the editor loads or use plug-in parameters or the manual editor.

`plugin_gui_manual_open` opens a normal desktop window for human interaction. Use `plugin_gui_commit` when editing is complete. `plugin_move` uses a zero-based `position` in the track or master FX rack.

`plugin_performance` returns recent DSP time, total time, the real-time processing ratio, and worker memory information.

## Background export and history

`transport_play` returns while the instrument initializes. Its signal path is `realtime-blocks`. In `session_status`, `transport.playing` reports whether playback is requested, `buffering` indicates that output is pending, and `previewPending` indicates that instruments are still being prepared. Use `renderedBlocks`, `underruns`, and `latencySamples` to inspect real-time processing. `transport_seek` works during playback and while stopped. Changing `mute` or `solo` through `track_mix` keeps playback running.

`audio_render` waits for completion. `audio_render_start` returns a `job` ID. Use `audio_render_status` to check for `queued`, `rendering`, `writing`, `complete`, `failed`, or `cancelled`. `audio_render_cancel` requests cancellation and waits for any active VST3 call to return. The job captures its render range and project revision at startup.

`protectHeadroom` is enabled by default. Results include `appliedGainDb`, `cacheHits`, and `tracksRendered`. `allowPluginFallback` lets TBDA bypass a failed effect or silence a failed instrument. `softenEnd` applies a 4 ms fade at the end. It defaults to off for explicit bar-range exports.

Pass a history `entry` from `session_history` to `session_audit_get` to inspect MCP or CLI requests and responses. Large payloads are represented by their byte count.

Read `tbda://skills/audio-production` for the built-in production skill. It favors source-preserving processing, standard VST3 APIs, and official manuals.
