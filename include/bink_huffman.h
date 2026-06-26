#pragma once
// ============================================================================
// bink_huffman.h — Huffman decoder for Bink video/audio decoding
//
// Based on reverse engineering of binkw32_1.0q.dll (Hex-Rays decompilation).
// The Bink format uses a custom Huffman coding scheme with:
// - 9 predefined table configurations
// - 4-bit code class selector
// - Variable-length codes within each class
// - Canonical tree construction from compressed representation
//
// Tables from decompilation (sub_40A410):
//   Table 0: 4 bits, 1 symbol  — block type codes
//   Table 1: 4 bits, 1 symbol  — motion vector codes
//   Table 2: 8 bits, 64 symbols — DCT coefficient levels (largest)
//   Table 3: 8 bits, 8 symbols  — DC coefficient codes
//   Table 4: 5 bits, 1 symbol   — run-length (signed)
//   Table 5: 5 bits, 1 symbol   — run-length (unsigned)
//   Table 6: 11 bits, 1 symbol  — special codes
//   Table 7: 11 bits, 1 symbol  — special codes (signed)
//   Table 8: 4 bits, 48 symbols — combined table
// ============================================================================

#ifndef BINK_HUFFMAN_H
#define BINK_HUFFMAN_H

#include "bink_bitstream.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Huffman table context (48 bytes = 12 DWORDs)
// ============================================================================

typedef struct {
    uint32_t symbols[4];      // Symbol mapping (interleaved pairs)
    uint32_t codeBits;        // Number of bits per code
    uint32_t codeMask;        // (1 << codeBits) - 1
    uint32_t tablePtr;        // Pointer to source data
    uint32_t maxSymbol;       // Maximum symbol value
    uint32_t sign;            // Sign extension mask (for signed codes)
} BINKHUFFTABLE;

// ============================================================================
// Huffman decoder context (for a set of tables)
// ============================================================================

typedef struct {
    BINKHUFFTABLE tables[9];  // 9 Huffman tables
    int initialized;
} BINKHUFFCONTEXT;

// ============================================================================
// Initialization
// ============================================================================

// Initialize Huffman context with default table configurations
void bink_huff_init(BINKHUFFCONTEXT* ctx);

// Build a Huffman table from bitstream data
void bink_huff_build_table(BINKHUFFCONTEXT* ctx, int tableIdx,
                            BINKBITSTREAM* bs, int symCount,
                            int codeBits, int isSigned);

// ============================================================================
// Symbol decoding
// ============================================================================

// Read one symbol from the bitstream using the specified table
// Returns the decoded symbol value
uint32_t bink_huff_decode(BINKBITSTREAM* bs, BINKHUFFTABLE* table);

// Read a 4-bit code class selector from the bitstream
// Returns the table index (0-15)
int bink_huff_read_class(BINKBITSTREAM* bs);

#ifdef __cplusplus
}
#endif

#endif // BINK_HUFFMAN_H
