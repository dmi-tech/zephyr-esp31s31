#!/usr/bin/env python3
"""Build a private WORDS.VPK with deck and story clips from a supplied local voice or WAVs."""
import argparse
from pathlib import Path
from tempfile import TemporaryDirectory
import wave

from gen_robot_voice import condition, read_wav, write_pack
from robot_lessons import clips


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    voice = parser.add_mutually_exclusive_group(required=True)
    voice.add_argument("--model", type=Path, help="authorized local Piper ONNX + adjacent JSON")
    voice.add_argument("--wavdir", type=Path)
    parser.add_argument("--extended", action="store_true", help="include local story vocabulary")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        parser.error("Output exists")
    if args.model:
        from piper_tts import PiperVoice
        engine = PiperVoice.load(args.model, use_cuda=False)
    samples = {}
    with TemporaryDirectory() as temp:
        for name, text in clips(args.extended).items():
            wav = (args.wavdir or Path(temp)) / (name + ".wav")
            if args.model:
                with wave.open(str(wav), "wb") as out:
                    engine.synthesize_wav(text, out)
            if not wav.is_file() or wav.is_symlink():
                parser.error(f"Missing clip {name}")
            pcm = condition(read_wav(str(wav)))
            if not any(pcm):
                parser.error(f"Silent clip {name}")
            samples[name] = pcm
        write_pack(samples, args.output)


if __name__ == "__main__":
    main()
