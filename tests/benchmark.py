"""Compare full-session WAV export and re-export after a fader edit on Windows."""
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory
from time import perf_counter
import json
import os
import subprocess
import sys
import wave


def measure(exe, trials):
    timings = []
    with TemporaryDirectory(prefix="tbda-bench-") as area:
        for trial in range(trials):
            folder = Path(area) / str(trial)
            folder.mkdir()
            env = dict(os.environ, TESSERA_HOME=str(folder / "profile"), TBDA_HOME=str(folder / "profile"))

            def cli(tool, params=None):
                args = [str(exe), "--cli", tool]
                if params is not None:
                    args.append(json.dumps(params))
                run = subprocess.run(args, capture_output=True, encoding="utf-8", env=env, timeout=60)
                if run.returncode:
                    raise RuntimeError(run.stderr)
                return json.loads(run.stdout)

            try:
                project = cli("session_get")
                rendered = []
                for kind in ("cold", "fader edit"):
                    if kind == "fader edit":
                        cli("track_mix", {"track": project["tracks"][0]["id"], "values": {"gain": -7}})
                    path = folder / (kind + ".wav")
                    start = perf_counter()
                    result = cli("audio_render", {"path": str(path), "firstBar": 1, "bars": 16})
                    elapsed = perf_counter() - start
                    with wave.open(str(path)) as f:
                        assert f.getnchannels() == 2 and f.getsampwidth() == 3 and f.getframerate() == 48000
                        assert f.getnframes() == result["samples"]
                    rendered.append({"seconds": elapsed, "cacheHits": result.get("cacheHits"),
                                     "tracksRendered": result.get("tracksRendered")})
                timings.append(rendered)
            finally:
                cli("session_shutdown")
    return {
        "program": exe.name, "trials": trials, "coldMedianSeconds": median(r[0]["seconds"] for r in timings),
        "faderEditMedianSeconds": median(r[1]["seconds"] for r in timings), "faderEdit": timings[-1][1],
    }


if __name__ == "__main__":
    paths = [Path(x).resolve() for x in sys.argv[1:]]
    for program in paths:
        print(json.dumps(measure(program, 3)))
