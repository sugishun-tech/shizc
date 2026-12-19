#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Score the full-dictionary CLI on fixed, synthetic, single-reference examples."""
import json
from pathlib import Path
import subprocess
import sys

def evaluate(program, dictionary, readings):
    one = ten = any_rank = total = 0
    for line in readings.read_text(encoding="utf-8").splitlines():
        reading, reference = line.split("\t")
        result = subprocess.run(
            [program, "--dictionary", dictionary, "--user-dictionary", "", "--json", "--limit", "32", "--", reading],
            capture_output=True, check=True, timeout=10, encoding="utf-8",
        )
        items = json.loads(result.stdout)
        surfaces = [item["text"] for item in items]
        total += 1
        one += reference in surfaces[:1]
        ten += reference in surfaces[:10]
        any_rank += reference in surfaces
        print(reading, result.stdout.strip(), sep="\t")
    print(f"readings={total} top1={one} recall@10={ten} recall@32={any_rank}")

if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: python3 tools/evaluate.py SHIZC DICTIONARY")
    evaluate(*sys.argv[1:], Path(__file__).resolve().parents[1] / "tests/fixtures/readings.tsv")
