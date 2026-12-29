"""Single offline lesson source for the firmware and SD voice builder."""
import csv
import json
from pathlib import Path
import re
import sys

from gen_robot_voice import DECK, words


def stories():
    data = {}
    for line in DECK.with_name("stories.txt").read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("= "):
            _, key, title = line.split(maxsplit=2)
            if key in data or key not in words():
                raise ValueError("Invalid story card")
            data[key] = []
        else:
            if len(line.encode()) > 255 or not line.isascii():
                raise ValueError("Unsupported story sentence")
            data[key].append(line)
    if not data or not all(data.values()):
        raise ValueError("Empty story")
    return data


def clips(extended=False):
    # Clause keys match tts.c. A single-word fallback is also recorded for
    # every token so interruptions never strand an unfinished clause.
    result = {w: w for w in words()}
    for lines in stories().values():
        for line in lines:
            for sentence in re.split(r"(?<=[,.:;?!])\s+", line):
                tokens = re.findall("[a-z0-9]+(?:'[a-z0-9]+)*", sentence.lower())
                for token in tokens:
                    if len(token) > 15:
                        raise ValueError("VPK token too long")
                    result[token] = token
                if len(tokens) < 2:
                    continue
                h = 2166136261
                for byte in " ".join(tokens).encode():
                    h = ((h ^ byte) * 16777619) & 0xffffffff
                name = f"#{h:08x}"
                if name in result and result[name] != sentence:
                    raise ValueError("Duplicate clause key")
                result[name] = sentence
    if extended:
        with DECK.with_name("word_freq.csv").open(encoding="utf-8") as stream:
            for row in csv.DictReader(stream):
                key = row["word"]
                if re.fullmatch("[a-z0-9']{1,15}", key):
                    result[key] = key
    return result


def header(path):
    data = ['/* Generated from the approved deck. */',
            'static const struct { const char *card, *line; } readings[] = {']
    for key, lines in stories().items():
        data.extend(f'    {{{json.dumps(key)}, {json.dumps(line)}}},' for line in lines)
    data.append("};")
    messages = json.loads(DECK.with_name("interface.json").read_text(encoding="utf-8"))
    for key, values in messages.items():
        if not re.fullmatch("[a-z_]+", key) or len(values) != 2 or not all(isinstance(v, str) for v in values):
            raise ValueError("Expected vi/en strings for each offline action")
        pair = ", ".join(json.dumps(v, ensure_ascii=False) for v in values)
        data.append(f"static const char *const label_{key}[2] = {{{pair}}};")
    path.write_text("\n".join(data) + "\n", encoding="utf-8")


if __name__ == "__main__":
    header(Path(sys.argv[1]))
