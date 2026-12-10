#!/usr/bin/env python3
"""Compare the C trie with an independent string-table model of Mozc chunks.

This verifies the vendored TSV and generator against the C conversion code;
it does not launch a Mozc process or claim complete IBus compatibility.
"""

from __future__ import annotations

import ctypes
from itertools import product
import os
from pathlib import Path
import random
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def read_rules() -> dict[str, tuple[str, str]]:
    result = {}
    for line in (ROOT / "data/romanji-hiragana.tsv").read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        result[fields[0]] = (fields[1], fields[2] if len(fields) > 2 else "")
    return result


def model(raw: str, finalize: bool, rules: dict[str, tuple[str, str]], prefixes: set[str],
          extendable: set[str]) -> str:
    """String lookups, no generated C data, byte trie, or n-specific shortcut.

    Mozc CharChunk::AddInputInternal keeps an unfinished prefix intact when
    the next key cannot extend it, and remembers only the current ambiguous
    result. AppendFixedResult substitutes that result on finalization.
    """
    pending = ""
    converted: list[str] = []
    ambiguous = None
    for char in raw:
        while True:
            combined = pending + char
            key = combined.lower() if combined.isascii() else combined
            if key in prefixes:
                if key in rules and key not in extendable:
                    result, pending = rules[key]
                    converted.append(result)
                    ambiguous = None
                else:
                    pending = combined
                    ambiguous = rules[key][0] if key in rules else None
                break
            if pending:
                if pending.lower() in rules:
                    result, pending = rules[pending.lower()]
                    converted.append(result)
                else:
                    converted.append(pending)
                    pending = ""
                ambiguous = None
                continue
            converted.append(char)
            break
    converted.append(ambiguous if finalize and ambiguous is not None else pending)
    return "".join(converted)


def cases(rules: dict[str, tuple[str, str]], prefixes: set[str]):
    yield from sorted(prefixes)
    for key in rules:
        for char in "abcdefghijklmnopqrstuvwxyz'-,.~[]!日本😀":
            yield key + char
            yield char + key
        yield key * 3
    # All n/a/y/apostrophe combinations through length seven exercise chunk
    # boundaries independently of a list of selected hand-written examples.
    for length in range(8):
        for chars in product("nay'", repeat=length):
            yield "".join(chars)
    rng = random.Random(0x7368697A63)
    alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'-,.~[]!日本😀"
    for _ in range(5000):
        yield "".join(rng.choices(alphabet, k=rng.randrange(128)))


def main() -> None:
    rules = read_rules()
    prefixes = {""} | {key[:n] for key in rules for n in range(1, len(key) + 1)}
    extendable = {key[:n] for key in rules for n in range(len(key))}
    # Published default table and Mozc's InsertKeyForN / GrassHack examples.
    golden = {"nna": "んあ", "nnna": "んな", "nnya": "んや", "nnnya": "んにゃ",
              "nynya": "nyにゃ", "wwwe": "wっうぇ", "www": "www"}
    for raw, expected in golden.items():
        assert model(raw, True, rules, prefixes, extendable) == expected
    with tempfile.TemporaryDirectory(prefix="shizc-romaji-") as temporary:
        shared = Path(temporary) / "romaji.so"
        compiler = shlex.split(os.environ.get("CC", "cc"))
        subprocess.run(compiler + ["-O2", "-std=c17", "-shared", "-fPIC", "-I", str(ROOT / "include"),
                                 str(ROOT / "src/input.c"), "-o", str(shared)], check=True)
        lib = ctypes.CDLL(str(shared))
        roman = lib.shizc_romaji
        roman.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
        roman.restype = ctypes.c_int
        output = ctypes.create_string_buffer(4096)
        count = 0
        for raw in cases(rules, prefixes):
            for finalize in (False, True):
                expected = model(raw, finalize, rules, prefixes, extendable).encode("utf-8")
                actual_length = roman(raw.encode("utf-8"), output, len(output), finalize)
                assert actual_length == len(expected) and output.value == expected, (
                    raw, finalize, output.value, expected)
                count += 1
    print(f"romaji table: {len(rules)} Mozc rules; {count} differential cases passed")


if __name__ == "__main__":
    main()
