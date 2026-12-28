#!/usr/bin/env python3
"""Independent PHY checks for 10/20/40 MHz wide downlink (docs/architecture.md, ar8030_rx_wide.h)."""
from __future__ import annotations

import sys

import numpy as np

PERIOD = 2047
SYM = 24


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


def oracle_tones(mhz: int) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    places, mid, nd, npil = geometry(mhz)
    start = 0 if mhz >= 20 else 96
    before = 432 if mhz >= 20 else 0
    a, b = lfsr_a(), lfsr_b()
    pilots = np.zeros((SYM, npil), dtype=np.uint16)
    signs = np.zeros((SYM, npil), dtype=np.int8)
    data = np.zeros((SYM, nd), dtype=np.uint16)
    in_phase = np.zeros((SYM, nd), dtype=np.uint8)
    quadrature = np.zeros((SYM, nd), dtype=np.uint8)
    for s in range(SYM):
        j = s + 2
        p = j // 2
        even = j % 2 == 0
        phi = 1903 + 1364 * p // 3 if even else 1903 + 1364 * (p - 1) // 3 - (1 if p % 3 == 1 else 0)
        parity = (p % 3 != 2) if even else (p % 3 == 2)
        m = 0
        n_p = 0
        n_d = 0
        for t in range(1 - mid, mid):
            if t == 0:
                continue
            if (t + 864) % 9 == (8 + 3 * p) % 9:
                if (t + 864) % 2 == parity and n_p < npil:
                    pilots[s, n_p] = t + mid
                    signs[s, n_p] = 1 if a[(phi + start + m) % PERIOD] else -1
                    n_p += 1
                m += 1
            else:
                q = b[(t - s - before + PERIOD) % PERIOD]
                data[s, n_d] = t + mid
                quadrature[s, n_d] = q
                in_phase[s, n_d] = q ^ (1 if s % 2 == 0 else 0)
                n_d += 1
        if n_p != npil or n_d != nd:
            raise AssertionError(f"mhz={mhz} symbol {s}: pilots {n_p}/{npil} data {n_d}/{nd}")
    return pilots, signs, data, in_phase, quadrature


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
        assert nd + npil * SYM <= places * SYM
    assert held_for_mcs(6) == 4
    assert 4 * held_for_mcs(10) == 24
    for mhz in (10, 20, 40):
        more = 2 if mhz >= 20 else 1
        for mcs in (6, 8, 3, 5, 0, 10):
            assert 4 * more * held_for_mcs(mcs) > 0


def test_oracle_counts() -> None:
    for mhz in (10, 20, 40):
        oracle_tones(mhz)


def test_data_sign_wrap(mhz: int) -> None:
    _, _, data, in_phase, quadrature = oracle_tones(mhz)
    places, mid, _, _ = geometry(mhz)
    before = 432 if mhz >= 20 else 0
    b = lfsr_b()
    for s in range(SYM):
        for j in range(data.shape[1]):
            place = int(data[s, j])
            t = place - mid
            q = b[(t - s - before + PERIOD) % PERIOD]
            assert int(quadrature[s, j]) == q
            assert int(in_phase[s, j]) == (q ^ (1 if s % 2 == 0 else 0))


def main() -> int:
    test_lfsr()
    test_geometry()
    test_oracle_counts()
    for mhz in (10, 20, 40):
        test_data_sign_wrap(mhz)
    print("ar8030_rx_wide_oracle: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())