#!/usr/bin/env python3
"""Cross-check burst header contracts by compiling and running fpvos_burst.h helpers."""
from __future__ import annotations

import re
import subprocess
import sys
import tempfile
from pathlib import Path


def _compact(text: str) -> str:
    return re.sub(r"\s+", "", text)


def _read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def _compile_probe(root: Path, body: str, tag: str) -> Path:
    src = (
        "#include <stdio.h>\n#include <stdlib.h>\n#include <stdint.h>\n"
        '#include "fpvos_burst.h"\n#include "fpvos_bins_sched.h"\n'
        + body
    )
    out = Path(tempfile.gettempdir()) / f"ar8030_burst_header_probe_{tag}"
    with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as f:
        f.write(src)
        c_path = Path(f.name)
    subprocess.run(
        [
            "cc",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-O2",
            f"-I{root / 'include'}",
            str(c_path),
            "-o",
            str(out),
        ],
        check=True,
    )
    c_path.unlink(missing_ok=True)
    return out


def _run_uint(probe: Path, *argv: str) -> int:
    proc = subprocess.run([str(probe), *argv], check=True, capture_output=True, text=True)
    return int(proc.stdout.strip())


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    burst_h = _read(root / "include" / "fpvos_burst.h")

    rates_match = re.search(r"#define\s+FPVOS_BURST_RATES\s+(\d+)", burst_h)
    assert rates_match, "FPVOS_BURST_RATES not found in include/fpvos_burst.h"
    max_rate = int(rates_match.group(1))
    assert max_rate == 7

    pairs_match = re.search(
        r"static inline uint32_t fpvos_burst_pairs\s*\([^)]*\)\s*\{\s*return\s+(.*?)\s*;\s*\}",
        burst_h,
        flags=re.S,
    )
    assert pairs_match, "fpvos_burst_pairs() not found in include/fpvos_burst.h"
    pairs_expr = _compact(pairs_match.group(1))
    for fragment in (
        "rate<1u||rate>FPVOS_BURST_RATES?0u",
        "rate==7u?6u*m",
        "rate<3u?4u*m",
        "rate<5u?2u*m",
        "rate==5u?m:m/2u",
    ):
        assert fragment in pairs_expr, f"fpvos_burst_pairs changed: missing `{fragment}`"

    sym0_line = None
    for line in _read(root / "include" / "fpvos_bins_sched.h").splitlines():
        if "FPVOS_SYM0_SURE" in line:
            sym0_line = line.split("/*", 1)[0]
            break
    assert sym0_line, "FPVOS_SYM0_SURE not found in include/fpvos_bins_sched.h"
    sym0_match = re.search(r"#define\s+FPVOS_SYM0_SURE\s*\(along,\s*all\)\s*\((.*)\)\s*$", sym0_line)
    assert sym0_match, f"Unexpected FPVOS_SYM0_SURE line: {sym0_line}"

    probe = _compile_probe(
        root,
        "int main(int argc, char **argv) {\n"
        "  if (argc < 3) return 2;\n"
        "  printf(\"%u\\n\", fpvos_burst_pairs((uint32_t)atoi(argv[1]), (uint32_t)atoi(argv[2])));\n"
        "  return 0;\n"
        "}\n",
        "pairs",
    )
    sure_probe = _compile_probe(
        root,
        "int main(int argc, char **argv) {\n"
        "  if (argc < 3) return 2;\n"
        "  printf(\"%d\\n\", FPVOS_SYM0_SURE(atoi(argv[1]), atoi(argv[2])) ? 1 : 0);\n"
        "  return 0;\n"
        "}\n",
        "sym0_sure",
    )

    for rate, m, want in ((1, 1, 4), (2, 4, 16), (7, 2, 12), (6, 4, 2), (0, 4, 0), (8, 1, 0)):
        got = _run_uint(probe, str(rate), str(m))
        assert got == want, (rate, m, got, want)

    assert _run_uint(sure_probe, "5", "6") == 1
    assert _run_uint(sure_probe, "4", "6") == 0

    print("ar8030_burst_header_check: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())