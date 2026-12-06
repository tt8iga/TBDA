#include "engine.hpp"
namespace te {
J tools() {
    J r=arr();
    auto tool=[&](const char* key,const char* doc,std::initializer_list<std::pair<const char*,const char*>> params={},
        std::initializer_list<const char*> required={}) {
        J p=obj();
        for(auto [name,type]:params) {
            J t={{"type",type}};
            if(t=="array")t["items"]=obj();
            p[name]=t;
        }
        r.push_back({{"name",key},{"description",doc},{"inputSchema",{{"type","object"},{"properties",p},{"required",required},{"additionalProperties",false}}}});
    };
    tool("session_status","Current project summary, settings, transport, and session path.");
    tool("session_get","Read the full project and stable IDs. includeOriginals defaults to false.",{{"includeOriginals","boolean"}});
    tool("session_new","Create a blank session. Pass demo=true for the bundled composition.",{{"title","string"},{"demo","boolean"}});
    tool("session_open","Open and validate a .tbda project.",{{"path","string"}},{"path"});
    tool("session_save","Save a versioned .tbda project. Omit path after the first save.",{{"path","string"}});
    tool("session_undo","Undo the last edit or atomic batch.");
    tool("session_redo","Redo the last undone edit or batch.");
    tool("session_batch","Apply edits as one undo step. operations is [{name,arguments}]. On any failure the project stays unchanged.",
        {{"operations","array"}},{"operations"});
    tool("session_history","Read recent UI, CLI and MCP command history.",{{"limit","integer"}});
    tool("session_audit_get","Read one recent MCP or CLI request and response by its history entry number.",{{"entry","integer"}},{"entry"});
    tool("settings_get","Read user settings.");
    tool("settings_set","Set theme, language, snapEnabled, or snapGrid (960/480/320/240/160/120 ticks). Persists to settings.json.",
        {{"theme","string"},{"language","string"},{"snapEnabled","boolean"},{"snapGrid","integer"}});
    tool("session_shutdown","Stop playback and exit the local engine after autosaving.");
    tool("timeline_tempo","Insert or replace a tempo change at a tick. 960 ticks per quarter.",
        {{"tick","integer"},{"bpm","number"}},{"bpm"});
    tool("timeline_meter","Insert or replace a time signature at a one-based bar.",
        {{"bar","integer"},{"beats","integer"},{"unit","integer"}},{"beats","unit"});
    tool("track_add","Add an instrument or bus track. Provide an ID to reference it in the same batch.",{{"id","string"},{"name","string"},{"kind","string"},{"color","integer"}},{"name"});
    tool("track_remove","Remove a track and its clips. Bus inputs return to master and sends to the bus are removed.",{{"track","string"}},{"track"});
    tool("track_audit","Inspect arranged MIDI pitches and routing. Optionally probe dry instrument response in memory on one track. Does not edit.",
        {{"track","string"},{"firstBar","integer"},{"bars","integer"},{"probe","boolean"},{"probeKeys","array"},
         {"maxProbes","integer"},{"minKey","integer"},{"maxKey","integer"},{"channel","integer"},{"velocity","integer"}});
    tool("track_mix","Set track or master values, or atomically toggle mute/solo. Gain is dB, pan is -1 to +1, sends=[{bus,gain,pre}].",
        {{"track","string"},{"values","object"},{"toggle","string"}},{"track"});
    tool("synth_get","Read the normalized built-in synth patch.",{{"track","string"}},{"track"});
    tool("synth_set","Replace a built-in patch from JSON. Query synth_schema for fields.",
        {{"track","string"},{"patch","object"}},{"track","patch"});
    tool("synth_schema","Read built-in synth fields, ranges, modulation routes and defaults.");
    tool("sfx_place","Place a timed SFX trigger without a MIDI file. Uses the track patch. Optional frequencyHz defaults to 261.63.",{{"track","string"},{"tick","integer"},{"bar","integer"},{"length","integer"},{"name","string"},{"frequencyHz","number"},{"velocity","integer"}},{"track","length"});
    tool("source_create","Create immutable musical material. notes=[{tick,length,key,velocity,channel}], cc=[{tick,cc,value,channel}]. Provide an ID for same-batch references.",
        {{"id","string"},{"name","string"},{"length","integer"},{"notes","array"},{"cc","array"}},{"length"});
    tool("source_fork","Create an independent source version with selected fields replaced. Original and existing clips remain available.",
        {{"source","string"},{"values","object"}},{"source","values"});
    tool("clip_place","Create a non-destructive region referring to a source. offset and length select its source window.",
        {{"id","string"},{"source","string"},{"track","string"},{"tick","integer"},{"bar","integer"},{"offset","integer"},{"length","integer"},{"name","string"},{"transpose","integer"},{"velocity","number"}},{"source","track"});
    tool("clip_edit","Move, trim, rename, transpose or relink a clip. values supports source,track,tick,bar,offset,length,name,transpose,velocity.",
        {{"clip","string"},{"values","object"}},{"clip","values"});
    tool("clip_duplicate","Duplicate a clip reference. Defaults to the original clip's end position.",{{"clip","string"},{"track","string"},{"tick","integer"},{"bar","integer"}},{"clip"});
    tool("clip_remove","Remove a clip reference.",{{"clip","string"}},{"clip"});
    tool("clip_split_bars","Split a clip on each internal bar line. Preserves source offsets.",{{"clip","string"}},{"clip"});
    tool("clip_midi_get","Read the exact MIDI notes and CC for a clip's source. The note array index identifies an editable note.",{{"clip","string"}},{"clip"});
    tool("clip_midi_edit","Add, update or remove one note in a clip. Note ticks are source-relative; pass expectedSource and revision to detect stale edits.",
        {{"clip","string"},{"operation","string"},{"index","integer"},{"note","object"},{"expectedSource","string"},{"revision","integer"}},{"clip","operation"});
    tool("clip_transform","Apply reverse_midi, reverse_audio, quantize or transpose without changing the original MIDI.",
        {{"clip","string"},{"operation","string"},{"grid","integer"},{"semitones","integer"}},{"clip","operation"});
    tool("automation_set","Replace an automation lane. Targets gain, pan, cutoff, plugin:<instance ID>:<parameter ID>. points=[{tick,value}]. Empty removes lane.",
        {{"track","string"},{"target","string"},{"points","array"}},{"track","target","points"});
    tool("midi_import","Import SMF 0/1 from a path or Base64. Preserves the original. Optional target track requires single MIDI track. adoptClock requires tick 0.",
        {{"path","string"},{"base64","string"},{"tick","integer"},{"bar","integer"},{"track","string"},{"adoptClock","boolean"},{"splitBars","boolean"}});
    tool("midi_export","Write arranged MIDI with tempo, meter, notes and CC.",{{"path","string"}},{"path"});
    tool("midi_original","Recover the original MIDI by ID. Writes to path or returns Base64.",
        {{"import","string"},{"path","string"}},{"import"});
    tool("plugin_scan","Locate installed VST3 modules in standard x64 directories. Returns bundle paths.",{{"refresh","boolean"}});
    tool("plugin_probe","Enumerate classes in a VST3 module using an isolated worker.",{{"path","string"}},{"path"});
    tool("plugin_add","Load an isolated VST3 instrument or append an effect. class is the VST3 class ID returned by plugin_probe.",
        {{"track","string"},{"path","string"},{"class","string"},{"role","string"}},{"track","path","class","role"});
    tool("plugin_remove","Remove a plug-in instance and its automation.",{{"plugin","string"}},{"plugin"});
    tool("plugin_move","Move an insert to a zero-based position in its track or master FX rack.",{{"plugin","string"},{"position","integer"}},{"plugin","position"});
    tool("plugin_bypass","Set the instance bypass switch.",{{"plugin","string"},{"bypass","boolean"}},{"plugin","bypass"});
    tool("plugin_parameters","List plug-in parameters with IDs, current normalized values, and display strings.",{{"plugin","string"}},{"plugin"});
    tool("plugin_set","Set normalized values by numeric parameter ID. values is an object keyed by ID.",{{"plugin","string"},{"values","object"}},{"plugin","values"});
    tool("plugin_preset_save","Save TBDA VST3 preset JSON with class, component/controller state and parameter overrides.",
        {{"plugin","string"},{"path","string"}},{"plugin","path"});
    tool("plugin_preset_load","Restore a TBDA preset on an installed instance of the same class.",
        {{"plugin","string"},{"path","string"}},{"plugin","path"});
    tool("keyswitch_resolve","Run the built-in VST3 keyswitch skill. Checks the plug-in first, then searches and OCRs manufacturer PDFs. Give the exact library/patch and articulation when known.",
        {{"track","string"},{"instrument","string"},{"articulation","string"},{"bus","integer"},{"channel","integer"},{"pdfUrl","string"},{"firstPage","integer"},{"pages","integer"},{"refresh","boolean"}},{"track"});
    tool("keyswitch_place","Place a confirmed MIDI keyswitch. If key is omitted, automatically resolve the supplied articulation. An uncertain PDF match returns evidence without editing.",
        {{"track","string"},{"key","integer"},{"tick","integer"},{"bar","integer"},{"length","integer"},{"channel","integer"},{"velocity","integer"},{"name","string"},{"instrument","string"},{"articulation","string"},{"pdfUrl","string"},{"firstPage","integer"},{"pages","integer"},{"refresh","boolean"}},{"track"});
    tool("transport_play","Play from current position or supplied tick/bar. Streams sequenced MIDI and audio blocks through VST3 and the local Windows output.",{{"tick","integer"},{"bar","integer"}});
    tool("transport_stop","Stop playback at the current position.");
    tool("transport_seek","Seek to a tick or one-based bar. Continues if already playing.",{{"tick","integer"},{"bar","integer"}});
    const auto exportArgs={std::pair<const char*,const char*>{"path","string"},{"firstBar","integer"},{"bars","integer"},
        {"tailSeconds","number"},{"stemsDir","string"},{"protectHeadroom","boolean"},{"allowPluginFallback","boolean"},{"softenEnd","boolean"}};
    tool("audio_render","Render offline CPU buffers directly to 48 kHz PCM24 WAV. Headroom protection is enabled by default; VST3 failures abort unless explicitly allowed.",exportArgs,{"path"});
    tool("audio_render_start","Queue an offline WAV export from a fixed project revision. Poll audio_render_status for the result.",exportArgs,{"path"});
    tool("audio_render_status","Get export status and completed result from a background job.",{{"job","string"}},{"job"});
    tool("audio_render_cancel","Request cancellation of a background export.",{{"job","string"}},{"job"});
    tool("plugin_performance","Recent per-instance VST3 processing time, worker and realtime cost.");
    tool("plugin_gui_open","Attach the native VST3 editor on an isolated Win32 desktop. Prefer VST3 parameters and presets before GUI input.",{{"plugin","string"}},{"plugin"});
    tool("plugin_gui_manual_open","Open the normal native VST3 editor for a person on this Windows desktop.",{{"plugin","string"}},{"plugin"});
    tool("plugin_gui_screenshot","Capture a PNG of one VST3 editor or its active owned native dialog. Mouse coordinates are screenshot pixels.",{{"plugin","string"}},{"plugin"});
    tool("plugin_gui_action","Send scoped click, double_click, drag, move, scroll, key or text to an editor. Use its latest imageId. Capture again after dialogs or layout changes.",
        {{"plugin","string"},{"imageId","string"},{"action","string"},{"x","integer"},{"y","integer"},{"toX","integer"},{"toY","integer"},
         {"button","string"},{"delta","integer"},{"text","string"},{"key","string"}},{"plugin","imageId","action"});
    tool("plugin_gui_file","Load an existing local file through the plug-in's active standard Windows File Open dialog.",{{"plugin","string"},{"path","string"}},{"plugin","path"});
    tool("plugin_gui_commit","Capture the active editor's changes in the project as one undoable operation.",{{"plugin","string"}},{"plugin"});
    tool("plugin_gui_close","Close the editor. Commit GUI edits first if you want to preserve them.",{{"plugin","string"}},{"plugin"});
    tool("audio_analyze","Pooled Mel, chroma, MFCC, onset, RMS, sample peak and gated LUFS-I. firstBar is one-based. Optional track selects a post-fader stem.",
        {{"firstBar","integer"},{"bars","integer"},{"tailSeconds","number"},{"featureFrames","integer"},{"track","string"}});
    tool("audio_preview","Return audio content as a 4-bit IMA ADPCM WAV (audio/wav). Defaults to two bars. Optional path writes without inline audio.",
        {{"firstBar","integer"},{"bars","integer"},{"tailSeconds","number"},{"track","string"},{"path","string"}});
    return r;
}
}
