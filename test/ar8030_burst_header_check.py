#!/usr/bin/env python3
"""Cross-check burst contracts directly from headers (not from C implementation output)."""
from __future__ import annotations

import re
import sys
from pathlib import Path


def _compact(text: str) -> str:
    return re.sub(r"\s+", "", text)


def _read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def _pairs(rate: int, m: int, max_rate: int) -> int:
    if rate < 1 or rate > max_rate:
        return 0
    if rate == 7:
        return 6 * m
    if rate < 3:
        return 4 * m
    if rate < 5:
        return 2 * m
    if rate == 5:
        return m
    return m // 2


def _sym0_sure(along: int, all_: int, along_scale: int, all_scale: int) -> bool:
    return along_scale * along > all_scale * all_


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    burst_h = _read(root / "include" / "fpvos_burst.h")
    bins_h = _read(root / "include" / "fpvos_bins_sched.h")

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
    for line in bins_h.splitlines():
        if "FPVOS_SYM0_SURE" in line:
            sym0_line = line.split("/*", 1)[0]
            break
    assert sym0_line, "FPVOS_SYM0_SURE not found in include/fpvos_bins_sched.h"
    sym0_match = re.search(r"#define\s+FPVOS_SYM0_SURE\s*\(along,\s*all\)\s*\((.*)\)\s*$", sym0_line)
    assert sym0_match, f"Unexpected FPVOS_SYM0_SURE line: {sym0_line}"
    sure_expr = _compact(sym0_match.group(1))
    factors = re.match(r"(\d+)\*\(along\)>(\d+)\*\(all\)", sure_expr)
    assert factors, f"Unexpected FPVOS_SYM0_SURE form: {sure_expr}"
    along_scale = int(factors.group(1))
    all_scale = int(factors.group(2))

    for rate, m, want in ((1, 1, 4), (2, 4, 16), (7, 2, 12), (6, 4, 2), (0, 4, 0), (8, 1, 0)):
        got = _pairs(rate, m, max_rate)
        assert got == want, (rate, m, got, want)

    assert _sym0_sure(5, 6, along_scale, all_scale)
    assert not _sym0_sure(4, 6, along_scale, all_scale)

    print("ar8030_burst_header_check: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())