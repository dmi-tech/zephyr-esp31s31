"""Rebuild portable DMIS31 components and the imported lab suites on a PC."""
import argparse
import importlib.util
import json
import re
import struct
import subprocess as sp
import sys
import wave
from pathlib import Path
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
APP = HERE.parents[2]
ROOT = APP.parents[1]
SRC = APP / "src"
THIRD = APP / "third_party"
OPUS = ROOT.parent / "modules/lib/opus/include"
INCLUDES = [HERE, THIRD / "esp32-ai", THIRD / "quirc", OPUS]
INCLUDES += [p for p in (APP / "include").rglob("*") if p.is_dir() and any(p.glob("*.h"))]
FLAGS = ["cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-O2", "-Wall", "-Wextra",
         "-Wno-unused-parameter", "-Wno-sign-compare", "-Wno-unused-function",
         "-Werror=implicit-function-declaration", *[f"-I{d}" for d in INCLUDES]]


def build(name, sources, *args, extra=()):
    out = Path(tmp) / name
    sp.run([*FLAGS, *sources, *extra, "-lm", "-o", out], check=True, cwd=SRC)
    sp.run([out, *args], check=True, cwd=tmp)
    print("OK", name, flush=True)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--story-model", type=Path)
parser.add_argument("--wake-asset", help="bundled wake model stem, required if more than one exists")
parser.add_argument("--pack", type=Path, action="append", default=[])
args = parser.parse_args()

with TemporaryDirectory(prefix="dmis31-tests-") as tmp:
    # Mirror the CMake copy without depending on a previous device build.
    edge = SRC / "audio/edge"
    choices = {p.stem: p for p in edge.glob("*.inc")
               if p.is_file() and not p.is_symlink() and re.fullmatch(r"[a-zA-Z0-9_]+", p.stem)}
    if args.wake_asset is None and len(choices) != 1:
        parser.error("select exactly one bundled --wake-asset")
    model = choices.get(args.wake_asset) if args.wake_asset is not None else next(iter(choices.values()))
    if model is None:
        parser.error("unknown bundled --wake-asset")
    (Path(tmp) / "wake_model.inc").write_bytes(model.read_bytes())
    spec = importlib.util.spec_from_file_location("provision", ROOT / "scripts/provision_dmis31.py")
    provision = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(provision)
    record = Path(tmp) / "profile.bin"
    data = {
        "network": "wifi", "host": "voice.invalid", "port": 443, "mode": 0, "idle": 64,
        "tint": 3, "style": 1, "voice": 2, "speed": 2, "language": 0, "activity": 0,
        "volume": 35, "subtitles": 156, "ssid": "offline", "password": "synthetic",
    }
    record.write_bytes(provision.encode(data, b"1"*64, b"test-der"))
    for key, bad in (("idle", 65), ("host", "a\r\nx"), ("volume", -1), ("port", 0),
                     ("password", "short"), ("network", "ethernet")):
        try:
            provision.encode({**data, key: bad}, b"1"*64, b"test-der")
        except ValueError:
            continue
        raise AssertionError(key)
    for name, parts in {
        "voice": ["voice/session/dmi_voice.c"],
        "turn_stream": ["audio/turn_stream.c"],
        "mic_period": [],
        "companion": ["voice/session/voice_session.c"],
        "face": ["face/lcd/behavior.c"],
        "edge": sorted((SRC / "audio/edge").glob("*.c")),
    }.items():
        build(name, [HERE / f"test_{name}.c", *parts], extra=[f"-I{tmp}"] if name == "edge" else ())
    build("transport", [HERE / "test_transport.c", "audio/codec.c", "voice/session/wire.c",
                        "voice/session/voice_session.c", "storage/robot_profile.c", "storage/progress.c"],
          record, extra=["-DDMI_OPUS_ENABLED", "-l:libopus.so.0"])
    build("robot_host", [HERE / "robot_host.c", HERE / "selftest.c", HERE / "testframe.c",
          *sorted((THIRD / "quirc").glob("*.c")), "story/story.c", "application/lesson.c",
          "display/gfx.c", "display/screens.c", "vision/vision.c", "audio/audio.c",
          "audio/denoise.c", "audio/vad.c", "audio/tts.c", "storage/progress.c",
          "hardware/robot_io.c", "network/ws.c", "voice/talk.c", "behavior/emotion.c",
          "face/anim.c", "audio/audio_mgr.c", "application/lesson_face.c"], "selftest",
          extra=["-DQUIRC_FLOAT_TYPE=float", "-include", "../include/vision/quirc_math.h"])

    build("extensions", [HERE / "test_extensions.c", HERE / "testframe.c",
          *sorted((THIRD / "quirc").glob("*.c")), "vision/card_camera.c", "vision/vision.c",
          "application/lesson.c", "storage/progress.c", "storage/lesson_store.c"],
          extra=["-DQUIRC_FLOAT_TYPE=float", "-include", "../include/vision/quirc_math.h"])
    if args.story_model:
        sd = Path(tmp) / "story_sd"
        sp.run([*FLAGS, HERE / "story_sd.c", "story/story.c", "story/local_story.c",
                "-o", sd, "-lcrypto", "-lm"], check=True, cwd=SRC)
        image = args.story_model.resolve()
        compact = sp.check_output([sd, image], text=True).splitlines()
        baseline = sp.check_output([Path(tmp) / "robot_host", "gen", image, "-w", "cat",
                                    "-n", "1", "-s", "1"], text=True)
        assert compact == json.loads(baseline)["sentences"]
        print(f"OK SD model matches resident model ({len(compact)} sentences), fault tests")
    if args.pack:
        sp.run([sys.executable, "-B", ROOT / "scripts/robot_lessons.py", Path(tmp) / "readings.h"],
               check=True)
        for pack in args.pack:
            build("voice_pack", [HERE / "test_pack.c", "audio/audio.c", "audio/tts.c"],
                  pack.resolve(), extra=[f"-I{tmp}"])

    # Exercise the same decoder with a complete disposable deck. Non-speech
    # impulses only test the container, vocabulary and audio sample format.
    tool = [sys.executable, ROOT / "scripts/gen_robot_voice.py"]
    deck = sp.check_output([*tool, "words"], text=True).splitlines()
    header = (APP / "include/application/prompts.h").read_text()
    assert deck == re.findall(r'^\s*\{"([^"]+)",', header, flags=re.MULTILINE)
    output = Path(tmp) / "WORDS.VPK"
    cli = [*tool, "pack", tmp, "--ready", "-o", output]
    assert sp.run(cli, check=False, capture_output=True).returncode != 0 and not output.exists()
    for word in deck:
        with wave.open(str(Path(tmp) / (word + ".wav")), "wb") as clip:
            clip.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
            clip.writeframes(struct.pack("<320h", 10000, -10000, *([0] * 318)))
    sp.run(cli, check=True)
    assert sp.run(cli, check=False, capture_output=True).returncode != 0
    rendered = Path(tmp) / "rendered.wav"
    sp.run([Path(tmp) / "robot_host", "say", output, deck[0], rendered], check=True)
    with wave.open(str(rendered)) as clip:
        assert clip.getframerate() == 16000 and any(clip.readframes(clip.getnframes()))
    print(f"OK offline VPK1 round-trip ({len(deck)} test clips)")
