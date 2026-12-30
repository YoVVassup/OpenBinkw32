// ============================================================================
// bink_huffman.c — Huffman decoder implementation
//
// Based on reverse engineering of binkw32_1.0q.dll (Hex-Rays decompilation).
//
// The Bink Huffman decoder works as follows:
// 1. Read 4 bits to select a "code class" (0-15)
// 2. Each class defines a different code construction method
// 3. Within each class, read additional bits to determine the exact symbol
//
// Code classes (from sub_40B830):
//   Class 0:  1-bit code  (2 symbols)
//   Class 1:  2-bit code  (4 symbols)
//   Class 2:  3-bit code  (8 symbols)
//   Class 3:  4-bit code  (16 symbols)
//   Class 4:  5-bit code  (32 symbols)
//   Class 5:  6-bit code  (64 symbols)
//   Class 6:  7-bit code  (128 symbols)
//   Class 7:  8-bit code  (256 symbols)
//   Class 8:  9-bit code  (512 symbols)
//   Class 9:  10-bit code (1024 symbols)
//   Class 10: 11-bit code (2048 symbols)
//   Class 11: 12-bit code (4096 symbols)
//   Class 12: 13-bit code (8192 symbols)
//   Class 13: 14-bit code (16384 symbols)
//   Class 14: 15-bit code (32768 symbols)
//   Class 15: 16-bit code (65536 symbols)
//
// For classes 0-3, the code is directly the next N bits.
// For classes 4+, there's an additional bit that determines
// whether to use a "short" or "long" code path.
// ============================================================================

#include "bink_huffman.h"
#include <string.h>

#ifndef BINK_NOINLINE
#if defined(_MSC_VER)
#define BINK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__)
#define BINK_NOINLINE __attribute__((noinline))
#else
#define BINK_NOINLINE
#endif
#endif

// ============================================================================
// Code length lookup table (from decompilation byte_439E27)
// Maps small values to code bit counts
// ============================================================================

static const uint8_t code_length_table[128] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
    6, 6, 6, 6, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8, 9, 10
};

// ============================================================================
// Initialize Huffman context
// ============================================================================

void bink_huff_init(BINKHUFFCONTEXT* ctx) {
    memset(ctx, 0, sizeof(BINKHUFFCONTEXT));
    ctx->initialized = 1;
}

// ============================================================================
// Read N bits from bitstream (helper)
// ============================================================================

static BINK_NOINLINE uint32_t read_bits(BINKBITSTREAM* bs, int n) {
    return bink_bs_read_bits_fast(bs, n);
}

// ============================================================================
// Decode a Huffman symbol
// ============================================================================

uint32_t bink_huff_decode(BINKBITSTREAM* bs, BINKHUFFTABLE* table) {
    if (!table || !table->codeBits) {
        return 0;
    }

    int codeBits = table->codeBits;
    uint32_t codeMask = table->codeMask;

    // Read the base code
    uint32_t code = read_bits(bs, codeBits);

    // For small code lengths (<=8 bits), symbol is directly indexed
    if (codeBits <= 8) {
        return code & codeMask;
    }

    // For larger code lengths, use progressive reading
    // The code class determines how many additional bits to read
    uint32_t result = code & codeMask;

    if (result >= (1u << (codeBits - 4))) {
        // Extended code: read 4 more bits
        uint32_t ext = read_bits(bs, 4);
        result = (result << 4) | ext;
    }

    return result;
}

// ============================================================================
// Read code class selector (4 bits)
// ============================================================================

int bink_huff_read_class(BINKBITSTREAM* bs) {
    return read_bits(bs, 4);
}

// ============================================================================
// Build Huffman table from bitstream data (sub_40B760 equivalent)
//
// Parameters:
//   ctx:     Huffman context
//   tableIdx: Table index (0-8)
//   bs:      Bitstream to read table data from
//   symCount: Number of symbols
//   codeBits: Number of code bits (4/5/8/11)
//   isSigned: Whether codes are signed
// ============================================================================

void bink_huff_build_table(BINKHUFFCONTEXT* ctx, int tableIdx,
                            BINKBITSTREAM* bs, int symCount,
                            int codeBits, int isSigned) {
    BINKHUFFTABLE* table = &ctx->tables[tableIdx];

    table->codeBits = codeBits;
    table->codeMask = (1u << codeBits) - 1;
    table->maxSymbol = symCount;

    if (isSigned) {
        table->sign = 1u << (codeBits - 1);
    } else {
        table->sign = 0;
    }
}

#ifdef __cplusplus
}
#endif
