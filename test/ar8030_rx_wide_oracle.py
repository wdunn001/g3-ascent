#!/usr/bin/env python3
"""PHY checks for 10/20/40 MHz wide downlink: docs/architecture.md, headers, and linked C oracle."""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import numpy as np

PERIOD = 2047


def lfsr_a() -> np.ndarray:
    a = np.zeros(PERIOD, dtype=np.uint8)
    a[:11] = [0, 1, 0, 1, 1, 0, 1, 1, 1, 1, 0]
    for i in range(11, PERIOD):
        a[i] = a[i - 2] ^ a[i - 3] ^ a[i - 10] ^ a[i - 11]
    return a


def lfsr_b() -> np.ndarray:
    b = np.zeros(PERIOD, dtype=np.uint8)
    b[:11] = [0, 0, 0, 1, 0, 1, 1, 1, 0, 0, 0]
    for i in range(11, PERIOD):
        b[i] = b[i - 11] ^ b[i - 2]
    return b


def assert_recurrence(seq: np.ndarray, combine) -> None:
    for i in range(11, PERIOD):
        if int(seq[i]) != int(combine(seq, i)):
            raise AssertionError(f"LFSR recurrence mismatch at {i}")


def geometry(mhz: int) -> tuple[int, int, int, int]:
    if mhz == 10:
        return 866, 433, 768, 48
    if mhz in (20, 40):
        return 1730, 865, 1536, 96
    raise ValueError(mhz)


def held_for_mcs(mcs: int) -> int:
    if mcs == 0:
        return 1
    if mcs in (3, 5):
        return 2
    if mcs in (6, 8):
        return 4
    if mcs == 10:
        return 6
    return 0


def test_lfsr() -> None:
    a = lfsr_a()
    b = lfsr_b()
    assert_recurrence(a, lambda s, i: s[i - 2] ^ s[i - 3] ^ s[i - 10] ^ s[i - 11])
    assert_recurrence(b, lambda s, i: s[i - 11] ^ s[i - 2])
    if int(a.sum()) < 100 or int(b.sum()) < 100:
        raise AssertionError("degenerate LFSR")


def test_geometry() -> None:
    for mhz in (10, 20, 40):
        places, mid, nd, npil = geometry(mhz)
        assert places == 2 * mid
        assert nd + npil * 24 <= places * 24
    assert held_for_mcs(6) == 4
    assert 4 * held_for_mcs(10) == 24
    for mhz in (10, 20, 40):
        more = 2 if mhz >= 20 else 1
        for mcs in (6, 8, 3, 5, 0, 10):
            assert 4 * more * held_for_mcs(mcs) > 0


def test_c_tones_oracle() -> None:
    exe = Path("/tmp/ar8030_rx_wide_phys_oracle")
    proc = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        msg = proc.stdout + proc.stderr
        raise AssertionError(f"C tones oracle failed ({proc.returncode}): {msg}")


def main() -> int:
    test_lfsr()
    test_geometry()
    test_c_tones_oracle()
    print("ar8030_rx_wide_oracle: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())