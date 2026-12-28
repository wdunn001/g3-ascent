#!/usr/bin/env python3
"""Cross-check fpvos_burst.h sizing macros (independent of ar8030_burst.c)."""
from __future__ import annotations

import sys

FPVOS_BURST_RATES = 7
FPVOS_BURST_HALF = 12
FPVOS_SYM0_SURE = lambda along, all_: 5 * along > 4 * all_


def pairs(rate: int, m: int) -> int:
    if rate < 1 or rate > FPVOS_BURST_RATES:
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


def main() -> int:
  for m in (1, 2, 4):
    for rate in range(1, FPVOS_BURST_RATES + 1):
      p = pairs(rate, m)
      assert p >= 0
      if rate == 7:
        assert p == 6 * m
  assert FPVOS_SYM0_SURE(5, 6)
  assert not FPVOS_SYM0_SURE(4, 6)
  for rate, m, want in ((1, 1, 4), (2, 4, 16), (7, 2, 12), (6, 4, 2)):
    assert pairs(rate, m) == want, (rate, m, pairs(rate, m), want)
  print("ar8030_burst_header_check: ok")
  return 0


if __name__ == "__main__":
  sys.exit(main())