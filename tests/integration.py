from __future__ import annotations
import base64
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
import uuid
import wave
from urllib.parse import urlparse

exe, vst, scratch = (Path(arg).resolve() for arg in sys.argv[1:])
root = scratch / ("integration-" + uuid.uuid4().hex)
root.mkdir(parents=True)
env = dict(os.environ, TBDA_HOME=str(root / "profile"))

class MCP:
    def __init__(self):
        self.process = subprocess.Popen([exe, "--mcp"], env=env, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                        text=True, encoding="utf-8")
        self.id = 0
        self.meta = None

    def rpc(self, method, params=None):
        self.id += 1
        data = {"jsonrpc": "2.0", "id": self.id, "method": method, "params": dict(params or {})}
        if self.meta:
            data["params"]["_meta"] = self.meta
        self.process.stdin.write(json.dumps(data) + "\n")
        self.process.stdin.flush()
        reply = self.process.stdout.readline()
        if not reply:
            raise RuntimeError(f"MCP stopped ({self.process.poll()}): {self.process.stderr.read()}")
        result = json.loads(reply)
        assert result["id"] == self.id, result
        assert "error" not in result, result
        return result["result"]

    def call(self, tool, error=False, **args):
        result = self.rpc("tools/call", {"name": tool, "arguments": args})
        assert result["isError"] == error, (tool, result)
        return result if error else result["structuredContent"]

    def close(self):
        if self.process.poll() is None:
            self.process.stdin.close()
            self.process.wait(timeout=8)
        assert self.process.returncode == 0, self.process.stderr.read()

legacy = MCP()
modern = None
try:
    greeting = legacy.rpc("initialize", {
        "protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "TBDA tests", "version": "1"}
    })
    assert greeting["protocolVersion"] == "2025-11-25" and greeting["serverInfo"]["name"] == "tbda"
    assert "avoid unnecessary FX" in greeting["instructions"]
    production = legacy.rpc("resources/read", {"uri": "tbda://skills/audio-production"})
    production_text = production["contents"][0]["text"]
    assert "Do not insert unnecessary audio effects." in production_text
    assert "## Rhythm and groove" in production_text
    assert "C4 = MIDI 60" in production_text and "960 ticks per quarter note" in production_text
    assert production_text in greeting["instructions"]
    audible_skill = legacy.rpc("resources/read", {"uri": "tbda://skills/track-audibility"})
    assert "track_audit" in audible_skill["contents"][0]["text"]
    assert legacy.rpc("prompts/get", {"name": "track-audibility"})["messages"]
    assert "keyswitch_resolve" in greeting["instructions"]
    methods = legacy.rpc("tools/list")["tools"]
    assert len(methods) >= 60 and all(isinstance(t["inputSchema"]["required"], list) for t in methods)
    skill = legacy.rpc("resources/read", {"uri": "tbda://skills/vst-keyswitch"})
    assert "keyswitch_resolve" in skill["contents"][0]["text"]

    modern = MCP()
    modern.meta = {"io.modelcontextprotocol/protocolVersion": "2026-07-28",
                   "io.modelcontextprotocol/clientCapabilities": {}}
    discovery = modern.rpc("server/discover")
    assert "2026-07-28" in discovery["supportedVersions"] and discovery["resultType"] == "complete"
    assert production_text in discovery["instructions"]
    assert modern.rpc("tools/list")["resultType"] == "complete"
    status = modern.call("session_status")
    assert status["title"] == "Untitled session", status
    assert status["trackCount"] == status["clipCount"] == status["endTick"] == 0, status
    assert not status["dirty"] and not status["recovered"], status
    assert status["settings"]["language"] == "en", status

    demo = modern.call("session_new", demo=True)
    assert demo["title"] == "After the rain" and demo["clipCount"] > 12, demo

    settings = modern.call("settings_set", theme="light", language="ja")
    assert settings["theme"] == legacy.call("settings_get")["theme"] == "light"
    assert json.loads((root / "profile" / "settings.json").read_text(encoding="utf-8"))["language"] == "ja"
    modern.call("settings_set", theme="dark", language="en")
    snapped = modern.call("settings_set", snapEnabled=False, snapGrid=320)
    assert snapped["snapGrid"]==320 and not snapped["snapEnabled"]
    modern.call("settings_set", error=True, snapGrid=130)
    modern.call("settings_set", snapEnabled=True, snapGrid=240)

    if env.get("TBDA_TEST_AUDIO") == "1":
        name = modern.call("session_get")["tracks"][0]["id"]
        modern.call("transport_seek", tick=240)
        assert modern.call("session_status")["transport"]["tick"] == 240
        started = modern.call("transport_play", bar=1)
        assert started["playing"], started
        deadline=time.monotonic()+15
        while time.monotonic()<deadline:
            transport=modern.call("session_status")["transport"]
            if transport["tick"]>120 and transport["left"]>0:
                break
            time.sleep(0.04)
        assert transport["tick"]>120 and transport["left"]>0, transport
        tick=transport["tick"]
        for values in ({"mute": True}, {"mute":False,"solo":True}, {"solo":False}):
            modern.call("track_mix", track=name, values=values)
            time.sleep(0.15)
            current=modern.call("session_status")["transport"]
            assert current["playing"] and current["tick"]>tick, current
            tick=current["tick"]
        modern.call("track_mix",track=name,toggle="mute")
        assert modern.call("session_get")["tracks"][0]["mute"]
        modern.call("track_mix",track=name,toggle="mute")
        assert not modern.call("session_get")["tracks"][0]["mute"]
        modern.call("track_mix", track="master", values={"mute":True})
        time.sleep(.18)
        silent=modern.call("session_status")["transport"]
        assert silent["playing"] and silent["tick"]>tick and silent["left"]==silent["right"]==0,silent
        modern.call("track_mix", track="master", values={"mute":False})
        seek=modern.call("transport_seek", tick=960)
        assert seek["playing"] and 960 <= seek["tick"] < 1300, seek
        modern.call("transport_stop")
        end=modern.call("session_status")["endTick"]
        assert modern.call("transport_play",tick=end-240)["playing"]
        deadline=time.monotonic()+8
        while time.monotonic()<deadline:
            transport=modern.call("session_status")["transport"]
            if not transport["playing"]:break
            time.sleep(.04)
        assert not transport["playing"] and transport["tick"]==end,transport
        parked=modern.call("transport_seek",tick=321)
        assert not parked["playing"] and parked["tick"]==321,parked
        assert modern.call("session_status")["transport"]["tick"]==321
        modern.call("session_new", demo=True)
        print("Windows audio: first note, uninterrupted mute/solo and running/stopped seek passed")
    a = modern.call("audio_analyze", firstBar=2, bars=1, featureFrames=4)
    b = modern.call("audio_analyze", firstBar=2, bars=1, featureFrames=4)
    assert a["cached"] is False and b["cached"] is True and a["chroma"] == b["chroma"]
    preview = legacy.rpc("tools/call", {"name": "audio_preview", "arguments": {"firstBar": 1, "bars": 1}})
    audio = next(x for x in preview["content"] if x["type"] == "audio")
    data = base64.b64decode(audio["data"])
    assert data.startswith(b"RIFF") and struct.unpack_from("<H", data, 20)[0] == 0x11
    assert struct.unpack_from("<H", data, 38)[0] == 505
    mix = root / "mix.wav"
    stems = root / "stems"
    result = modern.call("audio_render", path=str(mix), firstBar=1, bars=1, stemsDir=str(stems))
    assert len(result["stems"]) == 6 and result["signalPath"] == "offline-pcm"
    with wave.open(str(mix)) as f:
        assert (f.getnchannels(), f.getframerate(), f.getsampwidth(), f.getnframes()) == (2, 48000, 3, result["samples"])
    original = root / "source.mid"
    background = modern.call("audio_render_start", path=str(root / "Background.wav"), bars=2)
    assert modern.call("session_status")["title"] == "After the rain"
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        job = modern.call("audio_render_status", job=background["job"])
        if job["status"] in ("complete", "failed", "cancelled"):
            break
        time.sleep(0.05)
    assert job["status"] == "complete" and job["result"]["signalPath"] == "offline-pcm", job

    legacy_json = modern.call("session_get", includeOriginals=True)
    legacy_json.update(format="tessera.session", version=1)
    old = root / "Legacy.tessera"
    old.write_text(json.dumps(legacy_json), encoding="utf-8")
    modern.call("session_open", path=str(old))
    migrated = modern.call("session_save")["path"]
    assert Path(migrated).suffix == ".tbda" and Path(migrated).read_bytes().startswith(b"TBDA")
    assert json.loads(old.read_text(encoding="utf-8"))["format"] == "tessera.session"
    modern.call("midi_export", path=str(original))
    modern.call("session_new", title="Recovery test")
    imported = modern.call("midi_import", path=str(original), splitBars=True)
    assert len(imported["tracks"]) == 5
    origin = modern.call("midi_original", **{"import": imported["import"]})
    assert base64.b64decode(origin["base64"]) == original.read_bytes()
    status = modern.call("session_status")
    assert status["clipCount"] >= 10
    modern.call("timeline_tempo", tick=0, bpm=112)
    modern.call("timeline_meter", bar=1, beats=7, unit=8)
    modern.call("session_batch", error=True, operations=[
        {"name": "track_add", "arguments": {"name": "This must roll back"}},
        {"name": "clip_remove", "arguments": {"clip": "nonexistent"}},
    ])
    assert len(modern.call("session_get")["tracks"]) == 5
    project = root / "test session.tbda"
    modern.call("session_save", path=str(project))
    modern.call("session_open", path=str(project))
    assert modern.call("session_status")["beats"] == 7
    modern.call("track_add", name="Unsaved bus", kind="bus")
    modern.call("session_shutdown")
    time.sleep(0.35)
    assert modern.call("session_status")["recovered"] is True
    assert modern.call("session_status")["trackCount"] == 6

    classes = modern.call("plugin_probe", path=str(vst))["classes"]
    assert len(classes) == 2
    synth = next(c["id"] for c in classes if c["name"] == "Fixture Instrument")
    effect = next(c["id"] for c in classes if c["name"] == "Fixture Effect")
    modern.call("session_new", title="VST3 latency and isolation check")
    all_at_once = modern.call("session_batch", operations=[
        {"name":"track_add","arguments":{"id":"t-batch","name":"Temporary"}},
        {"name":"source_create","arguments":{"id":"s-batch","length":960}},
        {"name":"clip_place","arguments":{"id":"c-batch","track":"t-batch","source":"s-batch"}},
    ])
    assert all_at_once["results"][-1]["clip"] == "c-batch"
    modern.call("session_undo")
    track = modern.call("track_add", name="Lead")["track"]
    instrument = modern.call("plugin_add", track=track, path=str(vst),
                             role="instrument", **{"class": synth})["plugin"]
    keys = modern.call("keyswitch_resolve", track=track, articulation="Legato")
    assert keys["status"] == "plugin" and keys["keyswitches"][0]["minKey"] == 24
    placed = modern.call("keyswitch_place", track=track, tick=0, length=50, articulation="Legato")
    assert placed["clip"] and placed["resolution"]["status"] == "plugin"
    if env.get("TBDA_TEST_ONLINE") == "1":
        manual = modern.call("keyswitch_resolve", track=track, channel=1, instrument="Kontakt Factory Library Choir",
                             articulation="vowel", firstPage=25, pages=2)
        assert manual["status"] == "manual_evidence", manual
        assert urlparse(manual["documents"][0]["url"]).hostname.endswith(".native-instruments.com"), manual
        assert manual["documents"][0]["evidence"][0]["page"] in [25, 26], manual
        print("Official Native Instruments PDF downloaded and indexed")
    sx = modern.call("source_create", length=960, notes=[{"tick": 0, "length": 960, "key": 62, "velocity": 90}])["source"]
    modern.call("clip_place", source=sx, track=track, tick=960)
    ins = modern.call("plugin_add", track=track, path=str(vst), role="effect", **{"class": effect})["plugin"]
    params = modern.call("plugin_parameters", plugin=ins)
    assert params["latencySamples"] == 37 and params["parameters"][0]["id"] == 7
    preset = root / "gain.tbda-vst3.json"
    modern.call("plugin_set", plugin=ins, values={"7": 0.4})
    modern.call("plugin_preset_save", plugin=ins, path=str(preset))
    modern.call("plugin_set", plugin=ins, values={"7": 0.9})
    modern.call("plugin_preset_load", plugin=ins, path=str(preset))
    assert modern.call("plugin_parameters", plugin=ins)["parameters"][0]["normalized"] == 0.4
    if env.get("TBDA_TEST_GUI") == "1":
        opened = modern.call("plugin_gui_open", plugin=ins)
        assert opened["privateDesktop"] and opened["pid"] == params["workerPid"]
        def screenshot():
            shot = modern.rpc("tools/call", {"name": "plugin_gui_screenshot", "arguments": {"plugin": ins}})
            assert not shot["isError"], shot
            png = base64.b64decode(next(c["data"] for c in shot["content"] if c["type"] == "image"))
            assert png.startswith(b"\x89PNG\r\n\x1a\n") and len(png)>1000
            return shot["structuredContent"]
        shot = screenshot()
        assert shot["captureMethod"] == "native-child", shot
        modern.call("plugin_gui_action", plugin=ins, action="click", imageId=shot["imageId"], x=55, y=65)
        time.sleep(0.15)
        modern.call("plugin_gui_commit", plugin=ins)
        assert modern.call("plugin_parameters", plugin=ins)["parameters"][0]["normalized"] == 0.66
        shot = screenshot()
        modern.call("plugin_gui_action", plugin=ins, action="click", imageId=shot["imageId"], x=55, y=150)
        limit = time.monotonic()+8
        while time.monotonic()<limit:
            dialog=screenshot()
            if dialog["dialog"]:
                break
            time.sleep(0.1)
        assert dialog["dialog"], dialog
        modern.call("plugin_gui_file", plugin=ins, path=str(original))
        time.sleep(0.35)
        modern.call("plugin_gui_commit", plugin=ins)
        assert modern.call("plugin_parameters", plugin=ins)["parameters"][0]["normalized"] == 0.77
        modern.call("plugin_gui_close", plugin=ins)
        modern.call("plugin_preset_load", plugin=ins, path=str(preset))
        print("Private desktop VST3 screenshots, mouse, native File Open and persisted GUI state passed")
    before_audit=modern.call("session_status")["revision"]
    checked=modern.call("track_audit",track=track,probe=True,probeKeys=[24,62],minKey=36,maxKey=84)["tracks"][0]
    assert checked["low"]==24 and checked["high"]==62 and checked["outsideDeclaredRange"]==1,checked
    assert [x["result"] for x in checked["probe"]["samples"]]==["no_response","response"],checked
    assert modern.call("session_status")["revision"]==before_audit
    if env.get("TBDA_TEST_AUDIO")=="1":
        status=modern.call("transport_play",tick=0)
        assert status["signalPath"]=="realtime-blocks" and status["playing"],status
        limit=time.monotonic()+8
        while time.monotonic()<limit:
            status=modern.call("session_status")["transport"]
            if status["left"]>0:break
            time.sleep(.03)
        assert status["left"]>0 and status["renderedBlocks"]>0 and "warnings" not in status,status
        live=next(item for item in modern.call("plugin_performance")["plugins"] if item["plugin"]==ins)
        assert live["mode"]=="realtime" and live["workerPid"]!=params["workerPid"],live
        assert status["latencySamples"]==74,status
        modern.call("transport_seek",tick=1400)
        time.sleep(.16)
        resumed=modern.call("session_status")["transport"]
        assert resumed["playing"] and resumed["left"]>0 and resumed["tick"]>=1400,resumed
        modern.call("transport_stop")
        assert not (root/"profile"/"preview").exists()
        print("Realtime VST: MIDI, FX, held-note seek, latency and no rendered playback files passed")
    out = root / "vst.wav"
    r = modern.call("audio_render", path=str(out), bars=1)
    assert not r["warnings"], r
    expected = round(60 / 110 * 48000)
    with wave.open(str(out)) as f:
        f.setpos(expected-1)
        pair = f.readframes(2)
        assert pair[:6] == bytes(6) and pair[6:] != bytes(6), f"Latency offset: {pair.hex()}"
    warm_state=modern.call("plugin_parameters", plugin=ins)
    assert warm_state["renderPasses"] >= 1 and warm_state["workerPid"] == params["workerPid"]
    perf=modern.call("plugin_performance")["plugins"]
    assert any(x["plugin"]==ins and x["workerPid"]==params["workerPid"] and x["dspMilliseconds"]>0 for x in perf)
    assert not list((root/"profile").rglob("*.f32"))
    modern.call("track_mix", track=track, values={"gain":12})
    modern.call("track_mix", track="master", values={"gain":12})
    modern.call("plugin_set", plugin=ins, values={"7":1})
    protected=modern.call("audio_render", path=str(root/"protected.wav"), bars=1)
    assert protected["mixPeak"]>1 and protected["appliedGainDb"]<0, protected
    modern.call("audio_render",error=True,path=str(root/"rejected clipping.wav"),bars=1,protectHeadroom=False)
    assert not (root/"rejected clipping.wav").exists()
    if os.getenv("TBDA_TEST_STALL"):
        modern.call("plugin_set", plugin=ins, values={"8":.5})
        stalled = root/"unresponsive plugin.wav"
        job_id = modern.call("audio_render_start", path=str(stalled), bars=1)["job"]
        started = time.monotonic()
        while True:
            job = modern.call("audio_render_status", job=job_id)
            assert modern.call("session_status")["trackCount"] == 1
            if job["status"] == "failed":
                assert "stopped responding" in job["error"], job
                break
            assert time.monotonic()-started < 38, job
            time.sleep(.25)
        assert not stalled.exists()
        print("VST3 watchdog: unresponsive worker isolated while the engine stayed responsive")
    modern.call("plugin_set", plugin=ins, values={"8": 1})
    strict = root/"rejected crash.wav"
    modern.call("audio_render",error=True,path=str(strict),bars=1)
    assert not strict.exists()
    failure = modern.call("audio_render", path=str(root / "after crash.wav"), bars=1, allowPluginFallback=True)
    assert failure["warnings"] and "exit 33" in failure["warnings"][0], failure
    assert modern.call("session_status")["title"] == "VST3 latency and isolation check"
    log = modern.call("session_history", limit=10)["entries"]
    audit = next(x for x in log if x["origin"] == "mcp" and x["name"] == "audio_render" and x["ok"])
    detail = modern.call("session_audit_get", entry=audit["entry"])
    assert detail["request"]["bars"] == 1 and detail["response"]["value"]["signalPath"] == "offline-pcm"

    cli = subprocess.run([exe, "--cli", "session_status"], env=env, capture_output=True, text=True, encoding="utf-8", timeout=20)
    assert cli.returncode == 0 and json.loads(cli.stdout)["trackCount"] == 1, cli.stderr
    print("Integration: MCP 2025/2026, CLI, cache, PCM24/ADPCM, MIDI, recovery, VST3 keyswitch/state/latency/crash isolation passed")
finally:
    if modern is not None:
        try:
            modern.call("session_shutdown")
        except Exception:
            pass
        modern.close()
    legacy.close()
