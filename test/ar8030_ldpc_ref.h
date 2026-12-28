/*
 * Independent IEEE 802.16e QC-LDPC (n=2304, z=96) reference for host tests.
 * Matrices and parity construction follow the WiMAX standard; not taken from
 * service/ar8030_ldpc.c logic.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef AR8030_LDPC_REF_H
#define AR8030_LDPC_REF_H

#include "ar8030_phy.h"

typedef struct {
    int          rows;
    const int8_t (*base)[AR8030_LDPC_COLS];
} ar8030_ldpc_ref_code;

const ar8030_ldpc_ref_code *ar8030_ldpc_ref_code(ar8030_ldpc_rate rate);

/* Hard parity checks (one byte per check bit, 0/1). */
void ar8030_ldpc_ref_syndrome(const ar8030_ldpc_ref_code *code,
                              const uint8_t              bits[AR8030_LDPC_N],
                              uint8_t                     out[AR8030_LDPC_CHECKS]);

/* Unsatisfied checks vs target (NULL target = expect 0); matches ar8030_ldpc_syndrome_at counting. */
int ar8030_ldpc_ref_syndrome_fails(const ar8030_ldpc_ref_code *code,
                                   const uint8_t              bits[AR8030_LDPC_N],
                                   const uint8_t              *target,
                                   uint8_t                     *out_sum);

/* Dual-diagonal systematic parity fill: info in word[0 .. k-1], writes parity at word[k .. N-1]. */
void ar8030_ldpc_ref_encode(const ar8030_ldpc_ref_code *code, uint8_t word[AR8030_LDPC_N]);

/* Rate-1/2 systematic encoder (802.16e dual-diagonal parity). */
void ar8030_ldpc_ref_encode_r12(const uint8_t info[AR8030_LDPC_K], uint8_t codeword[AR8030_LDPC_N]);

/* Rate-1/2 short-block encoder (802.16e base matrix, scaled z <= 96). */
void ar8030_ldpc_ref_encode_short(const uint8_t *info, int n, int z, uint8_t *parity);

/* Last row's shift per column (802.16e QC-LDPC phase). */
void ar8030_ldpc_ref_turns(const ar8030_ldpc_ref_code *code, int turn[AR8030_LDPC_COLS]);

#endif