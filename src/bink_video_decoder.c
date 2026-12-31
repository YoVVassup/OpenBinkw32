// ============================================================================
// bink_video_decoder.c — Bink 1.x video frame decoder
//
// Reconstructed from FFmpeg bink.c (version 'i' = Bink 1.x) and
// reverse engineering of binkw32_1.0q.dll (Hex-Rays decompilation).
//
// Pipeline:
//   1. For each plane (Y, U, V):
//      a. Read 9 Huffman trees from bitstream (read_tree)
//      b. Compute bundle lengths (init_lengths)
//      c. For each row of 8x8 blocks:
//         - Read all 9 bundles from bitstream
//         - For each block: read type from bundle, dispatch
//   2. Align to 32-bit boundary between planes
//
// Block types:
//   0: SKIP    — copy from previous frame
//   1: SCALED  — 16x16 block (sub-block types decode)
//   2: MOTION  — copy from previous frame with offset
//   3: RUN     — run-length color fill with scan pattern
//   4: RESIDUE — motion copy + residue
//   5: INTRA   — intra DCT block
//   6: FILL    — fill 8x8 with single color
//   7: INTER   — motion copy + DCT residue
//   8: PATTERN — 2-color pattern fill
//   9: RAW     — uncoded 8x8 block (raw colors)
// ============================================================================

#include "bink_video_decoder.h"
#include "bink_vlc.h"
#include "bink_log.h"
#include "bink_config.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
extern void bink_log_init(void);
extern void* bink_malloc(unsigned int size);
extern void bink_free(void* ptr);
extern void* bink_plane_alloc(unsigned int size, int* guarded);
extern void bink_plane_free(void* ptr, int guarded);
#include <math.h>

// These three are single-/few-call-site statics that MSVC /O2 always inlines;
// the inlined copies carry no usable line info for coverage tools (every occ
// run reports their bodies as uncovered although the guard tests execute
// them — proven by BINK_LOG output). Forcing an out-of-line copy preserves
// semantics exactly and keeps the line table honest.
#if defined(_MSC_VER)
#define BINK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__)
#define BINK_NOINLINE __attribute__((noinline))
#else
#define BINK_NOINLINE
#endif

// ============================================================================
// Scan order table (from FFmpeg binkdata.h)
// ============================================================================

const uint8_t bink_scan[64] = {
     0,  1,  8,  9,  2,  3, 10, 11,
     4,  5, 12, 13,  6,  7, 14, 15,
    20, 21, 28, 29, 22, 23, 30, 31,
    16, 17, 24, 25, 32, 33, 40, 41,
    34, 35, 42, 43, 48, 49, 56, 57,
    50, 51, 58, 59, 18, 19, 26, 27,
    36, 37, 44, 45, 38, 39, 46, 47,
    52, 53, 60, 61, 54, 55, 62, 63
};

// ============================================================================
// Pattern tables for run-length block decoding (from FFmpeg binkdata.h)
// ============================================================================

const uint8_t bink_patterns[17][64] = {
    {
        0x00, 0x08, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38,
        0x39, 0x31, 0x29, 0x21, 0x19, 0x11, 0x09, 0x01,
        0x02, 0x0A, 0x12, 0x1A, 0x22, 0x2A, 0x32, 0x3A,
        0x3B, 0x33, 0x2B, 0x23, 0x1B, 0x13, 0x0B, 0x03,
        0x04, 0x0C, 0x14, 0x1C, 0x24, 0x2C, 0x34, 0x3C,
        0x3D, 0x35, 0x2D, 0x25, 0x1D, 0x15, 0x0D, 0x05,
        0x06, 0x0E, 0x16, 0x1E, 0x26, 0x2E, 0x36, 0x3E,
        0x3F, 0x37, 0x2F, 0x27, 0x1F, 0x17, 0x0F, 0x07,
    },
    {
        0x3B, 0x3A, 0x39, 0x38, 0x30, 0x31, 0x32, 0x33,
        0x2B, 0x2A, 0x29, 0x28, 0x20, 0x21, 0x22, 0x23,
        0x1B, 0x1A, 0x19, 0x18, 0x10, 0x11, 0x12, 0x13,
        0x0B, 0x0A, 0x09, 0x08, 0x00, 0x01, 0x02, 0x03,
        0x04, 0x05, 0x06, 0x07, 0x0F, 0x0E, 0x0D, 0x0C,
        0x14, 0x15, 0x16, 0x17, 0x1F, 0x1E, 0x1D, 0x1C,
        0x24, 0x25, 0x26, 0x27, 0x2F, 0x2E, 0x2D, 0x2C,
        0x34, 0x35, 0x36, 0x37, 0x3F, 0x3E, 0x3D, 0x3C,
    },
    {
        0x19, 0x11, 0x12, 0x1A, 0x1B, 0x13, 0x0B, 0x03,
        0x02, 0x0A, 0x09, 0x01, 0x00, 0x08, 0x10, 0x18,
        0x20, 0x28, 0x30, 0x38, 0x39, 0x31, 0x29, 0x2A,
        0x32, 0x3A, 0x3B, 0x33, 0x2B, 0x23, 0x22, 0x21,
        0x1D, 0x15, 0x16, 0x1E, 0x1F, 0x17, 0x0F, 0x07,
        0x06, 0x0E, 0x0D, 0x05, 0x04, 0x0C, 0x14, 0x1C,
        0x24, 0x2C, 0x34, 0x3C, 0x3D, 0x35, 0x2D, 0x2E,
        0x36, 0x3E, 0x3F, 0x37, 0x2F, 0x27, 0x26, 0x25,
    },
    {
        0x03, 0x0B, 0x02, 0x0A, 0x01, 0x09, 0x00, 0x08,
        0x10, 0x18, 0x11, 0x19, 0x12, 0x1A, 0x13, 0x1B,
        0x23, 0x2B, 0x22, 0x2A, 0x21, 0x29, 0x20, 0x28,
        0x30, 0x38, 0x31, 0x39, 0x32, 0x3A, 0x33, 0x3B,
        0x3C, 0x34, 0x3D, 0x35, 0x3E, 0x36, 0x3F, 0x37,
        0x2F, 0x27, 0x2E, 0x26, 0x2D, 0x25, 0x2C, 0x24,
        0x1C, 0x14, 0x1D, 0x15, 0x1E, 0x16, 0x1F, 0x17,
        0x0F, 0x07, 0x0E, 0x06, 0x0D, 0x05, 0x0C, 0x04,
    },
    {
        0x18, 0x19, 0x10, 0x11, 0x08, 0x09, 0x00, 0x01,
        0x02, 0x03, 0x0A, 0x0B, 0x12, 0x13, 0x1A, 0x1B,
        0x1C, 0x1D, 0x14, 0x15, 0x0C, 0x0D, 0x04, 0x05,
        0x06, 0x07, 0x0E, 0x0F, 0x16, 0x17, 0x1E, 0x1F,
        0x27, 0x26, 0x2F, 0x2E, 0x37, 0x36, 0x3F, 0x3E,
        0x3D, 0x3C, 0x35, 0x34, 0x2D, 0x2C, 0x25, 0x24,
        0x23, 0x22, 0x2B, 0x2A, 0x33, 0x32, 0x3B, 0x3A,
        0x39, 0x38, 0x31, 0x30, 0x29, 0x28, 0x21, 0x20,
    },
    {
        0x00, 0x01, 0x02, 0x03, 0x08, 0x09, 0x0A, 0x0B,
        0x10, 0x11, 0x12, 0x13, 0x18, 0x19, 0x1A, 0x1B,
        0x20, 0x21, 0x22, 0x23, 0x28, 0x29, 0x2A, 0x2B,
        0x30, 0x31, 0x32, 0x33, 0x38, 0x39, 0x3A, 0x3B,
        0x04, 0x05, 0x06, 0x07, 0x0C, 0x0D, 0x0E, 0x0F,
        0x14, 0x15, 0x16, 0x17, 0x1C, 0x1D, 0x1E, 0x1F,
        0x24, 0x25, 0x26, 0x27, 0x2C, 0x2D, 0x2E, 0x2F,
        0x34, 0x35, 0x36, 0x37, 0x3C, 0x3D, 0x3E, 0x3F,
    },
    {
        0x06, 0x07, 0x0F, 0x0E, 0x0D, 0x05, 0x0C, 0x04,
        0x03, 0x0B, 0x02, 0x0A, 0x09, 0x01, 0x00, 0x08,
        0x10, 0x18, 0x11, 0x19, 0x12, 0x1A, 0x13, 0x1B,
        0x14, 0x1C, 0x15, 0x1D, 0x16, 0x1E, 0x17, 0x1F,
        0x27, 0x2F, 0x26, 0x2E, 0x25, 0x2D, 0x24, 0x2C,
        0x23, 0x2B, 0x22, 0x2A, 0x21, 0x29, 0x20, 0x28,
        0x31, 0x30, 0x38, 0x39, 0x3A, 0x32, 0x3B, 0x33,
        0x3C, 0x34, 0x3D, 0x35, 0x36, 0x37, 0x3F, 0x3E,
    },
    {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08,
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
        0x1F, 0x1E, 0x1D, 0x1C, 0x1B, 0x1A, 0x19, 0x18,
        0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
        0x2F, 0x2E, 0x2D, 0x2C, 0x2B, 0x2A, 0x29, 0x28,
        0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,
        0x3F, 0x3E, 0x3D, 0x3C, 0x3B, 0x3A, 0x39, 0x38,
    },
    {
        0x00, 0x08, 0x09, 0x01, 0x02, 0x03, 0x0B, 0x0A,
        0x12, 0x13, 0x1B, 0x1A, 0x19, 0x11, 0x10, 0x18,
        0x20, 0x28, 0x29, 0x21, 0x22, 0x23, 0x2B, 0x2A,
        0x32, 0x31, 0x30, 0x38, 0x39, 0x3A, 0x3B, 0x33,
        0x34, 0x3C, 0x3D, 0x3E, 0x3F, 0x37, 0x36, 0x35,
        0x2D, 0x2C, 0x24, 0x25, 0x26, 0x2E, 0x2F, 0x27,
        0x1F, 0x17, 0x16, 0x1E, 0x1D, 0x1C, 0x14, 0x15,
        0x0D, 0x0C, 0x04, 0x05, 0x06, 0x0E, 0x0F, 0x07,
    },
    {
        0x18, 0x19, 0x10, 0x11, 0x08, 0x09, 0x00, 0x01,
        0x02, 0x03, 0x0A, 0x0B, 0x12, 0x13, 0x1A, 0x1B,
        0x1C, 0x1D, 0x14, 0x15, 0x0C, 0x0D, 0x04, 0x05,
        0x06, 0x07, 0x0E, 0x0F, 0x16, 0x17, 0x1E, 0x1F,
        0x26, 0x27, 0x2E, 0x2F, 0x36, 0x37, 0x3E, 0x3F,
        0x3C, 0x3D, 0x34, 0x35, 0x2C, 0x2D, 0x24, 0x25,
        0x22, 0x23, 0x2A, 0x2B, 0x32, 0x33, 0x3A, 0x3B,
        0x38, 0x39, 0x30, 0x31, 0x28, 0x29, 0x20, 0x21,
    },
    {
        0x00, 0x08, 0x01, 0x09, 0x02, 0x0A, 0x03, 0x0B,
        0x13, 0x1B, 0x12, 0x1A, 0x11, 0x19, 0x10, 0x18,
        0x20, 0x28, 0x21, 0x29, 0x22, 0x2A, 0x23, 0x2B,
        0x33, 0x3B, 0x32, 0x3A, 0x31, 0x39, 0x30, 0x38,
        0x3C, 0x34, 0x3D, 0x35, 0x3E, 0x36, 0x3F, 0x37,
        0x2F, 0x27, 0x2E, 0x26, 0x2D, 0x25, 0x2C, 0x24,
        0x1F, 0x17, 0x1E, 0x16, 0x1D, 0x15, 0x1C, 0x14,
        0x0C, 0x04, 0x0D, 0x05, 0x0E, 0x06, 0x0F, 0x07,
    },
    {
        0x00, 0x08, 0x10, 0x18, 0x19, 0x1A, 0x1B, 0x13,
        0x0B, 0x03, 0x02, 0x01, 0x09, 0x11, 0x12, 0x0A,
        0x04, 0x0C, 0x14, 0x1C, 0x1D, 0x1E, 0x1F, 0x17,
        0x0F, 0x07, 0x06, 0x05, 0x0D, 0x15, 0x16, 0x0E,
        0x24, 0x2C, 0x34, 0x3C, 0x3D, 0x3E, 0x3F, 0x37,
        0x2F, 0x27, 0x26, 0x25, 0x2D, 0x35, 0x36, 0x2E,
        0x20, 0x28, 0x30, 0x38, 0x39, 0x3A, 0x3B, 0x33,
        0x2B, 0x23, 0x22, 0x21, 0x29, 0x31, 0x32, 0x2A,
    },
    {
        0x00, 0x08, 0x09, 0x01, 0x02, 0x03, 0x0B, 0x0A,
        0x13, 0x1B, 0x1A, 0x12, 0x11, 0x10, 0x18, 0x19,
        0x21, 0x20, 0x28, 0x29, 0x2A, 0x22, 0x23, 0x2B,
        0x33, 0x3B, 0x3A, 0x32, 0x31, 0x39, 0x38, 0x30,
        0x34, 0x3C, 0x3D, 0x35, 0x36, 0x3E, 0x3F, 0x37,
        0x2F, 0x27, 0x26, 0x2E, 0x2D, 0x2C, 0x24, 0x25,
        0x1D, 0x1C, 0x14, 0x15, 0x16, 0x1E, 0x1F, 0x17,
        0x0E, 0x0F, 0x07, 0x06, 0x05, 0x0D, 0x0C, 0x04,
    },
    {
        0x18, 0x10, 0x08, 0x00, 0x01, 0x02, 0x03, 0x0B,
        0x13, 0x1B, 0x1A, 0x19, 0x11, 0x0A, 0x09, 0x12,
        0x1C, 0x14, 0x0C, 0x04, 0x05, 0x06, 0x07, 0x0F,
        0x17, 0x1F, 0x1E, 0x1D, 0x15, 0x0E, 0x0D, 0x16,
        0x3C, 0x34, 0x2C, 0x24, 0x25, 0x26, 0x27, 0x2F,
        0x37, 0x3F, 0x3E, 0x3D, 0x35, 0x2E, 0x2D, 0x36,
        0x38, 0x30, 0x28, 0x20, 0x21, 0x22, 0x23, 0x2B,
        0x33, 0x3B, 0x3A, 0x39, 0x31, 0x2A, 0x29, 0x32,
    },
    {
        0x00, 0x08, 0x09, 0x01, 0x02, 0x0A, 0x12, 0x11,
        0x10, 0x18, 0x19, 0x1A, 0x1B, 0x13, 0x0B, 0x03,
        0x07, 0x06, 0x0E, 0x0F, 0x17, 0x16, 0x15, 0x0D,
        0x05, 0x04, 0x0C, 0x14, 0x1C, 0x1D, 0x1E, 0x1F,
        0x3F, 0x3E, 0x36, 0x37, 0x2F, 0x2E, 0x2D, 0x35,
        0x3D, 0x3C, 0x34, 0x2C, 0x24, 0x25, 0x26, 0x27,
        0x38, 0x30, 0x31, 0x39, 0x3A, 0x32, 0x2A, 0x29,
        0x28, 0x20, 0x21, 0x22, 0x23, 0x2B, 0x33, 0x3B,
    },
    {
        0x00, 0x01, 0x08, 0x09, 0x10, 0x11, 0x18, 0x19,
        0x20, 0x21, 0x28, 0x29, 0x30, 0x31, 0x38, 0x39,
        0x3A, 0x3B, 0x32, 0x33, 0x2A, 0x2B, 0x22, 0x23,
        0x1A, 0x1B, 0x12, 0x13, 0x0A, 0x0B, 0x02, 0x03,
        0x04, 0x05, 0x0C, 0x0D, 0x14, 0x15, 0x1C, 0x1D,
        0x24, 0x25, 0x2C, 0x2D, 0x34, 0x35, 0x3C, 0x3D,
        0x3E, 0x3F, 0x36, 0x37, 0x2E, 0x2F, 0x26, 0x27,
        0x1E, 0x1F, 0x16, 0x17, 0x0E, 0x0F, 0x06, 0x07,
    },
    /* row 16: BINK_RUN overshoot past pattern 15 reads zeros here — matches
       orig, whose bink_patterns is followed by 8 zero bytes in .rdata */
    { 0 },
};

// ============================================================================
// RLE lengths for block type runs (from FFmpeg)
// ============================================================================

static const uint8_t bink_rlelens[4] = { 4, 8, 12, 32 };

// ============================================================================
// Quantization tables (from FFmpeg binkdata.h)
// ============================================================================

static const uint32_t intra_quant[16][64] = {
{
 0x010000, 0x016315, 0x01E83D, 0x02A535, 0x014E7B, 0x016577, 0x02F1E6, 0x02724C,
 0x010000, 0x00EEDA, 0x024102, 0x017F9B, 0x00BE80, 0x00611E, 0x01083C, 0x00A552,
 0x021F88, 0x01DC53, 0x027FAD, 0x01F697, 0x014819, 0x00A743, 0x015A31, 0x009688,
 0x02346F, 0x030EE5, 0x01FBFA, 0x02C096, 0x01D000, 0x028396, 0x019247, 0x01F9AA,
 0x02346F, 0x01FBFA, 0x01DC53, 0x0231B8, 0x012F12, 0x01E06C, 0x00CB10, 0x0119A8,
 0x01C48C, 0x019748, 0x014E86, 0x0122AF, 0x02C628, 0x027F20, 0x0297B5, 0x023F32,
 0x025000, 0x01AB6B, 0x01D122, 0x0159B3, 0x012669, 0x008D43, 0x00EE1F, 0x0075ED,
 0x01490C, 0x010288, 0x00F735, 0x00EF51, 0x00E0F1, 0x0072AD, 0x00A4D8, 0x006517,
},
{
 0x015555, 0x01D971, 0x028AFC, 0x0386F1, 0x01BDF9, 0x01DC9F, 0x03ED33, 0x034311,
 0x015555, 0x013E78, 0x030158, 0x01FF7A, 0x00FE00, 0x00817D, 0x01604F, 0x00DC6D,
 0x02D4B5, 0x027B19, 0x0354E7, 0x029E1F, 0x01B577, 0x00DF04, 0x01CD96, 0x00C8B6,
 0x02F095, 0x0413DC, 0x02A54E, 0x03AB73, 0x026AAB, 0x035A1E, 0x02185E, 0x02A238,
 0x02F095, 0x02A54E, 0x027B19, 0x02ECF5, 0x019418, 0x028090, 0x010EC0, 0x01778A,
 0x025B66, 0x021F0B, 0x01BE09, 0x018394, 0x03B2E0, 0x03542A, 0x0374F1, 0x02FEEE,
 0x031555, 0x0239E4, 0x026C2D, 0x01CCEE, 0x01888C, 0x00BC59, 0x013D7E, 0x009D3C,
 0x01B6BB, 0x0158B5, 0x01499C, 0x013F17, 0x012BEC, 0x0098E6, 0x00DBCB, 0x0086C9,
},
{
 0x01AAAB, 0x024FCE, 0x032DBB, 0x0468AD, 0x022D78, 0x0253C7, 0x04E87F, 0x0413D5,
 0x01AAAB, 0x018E16, 0x03C1AE, 0x027F58, 0x013D80, 0x00A1DC, 0x01B863, 0x011388,
 0x0389E2, 0x0319DF, 0x042A21, 0x0345A7, 0x0222D4, 0x0116C5, 0x0240FC, 0x00FAE3,
 0x03ACBA, 0x0518D3, 0x034EA1, 0x04964F, 0x030555, 0x0430A5, 0x029E76, 0x034AC5,
 0x03ACBA, 0x034EA1, 0x0319DF, 0x03A833, 0x01F91E, 0x0320B4, 0x015270, 0x01D56D,
 0x02F23F, 0x02A6CE, 0x022D8B, 0x01E479, 0x049F98, 0x042935, 0x04522D, 0x03BEA9,
 0x03DAAB, 0x02C85D, 0x030738, 0x02402A, 0x01EAAF, 0x00EB6F, 0x018CDE, 0x00C48A,
 0x022469, 0x01AEE2, 0x019C02, 0x018EDD, 0x0176E7, 0x00BF20, 0x0112BE, 0x00A87B,
},
{
 0x020000, 0x02C62A, 0x03D07A, 0x054A69, 0x029CF6, 0x02CAEF, 0x05E3CC, 0x04E499,
 0x020000, 0x01DDB4, 0x048204, 0x02FF36, 0x017D01, 0x00C23C, 0x021077, 0x014AA3,
 0x043F0F, 0x03B8A6, 0x04FF5A, 0x03ED2E, 0x029032, 0x014E86, 0x02B461, 0x012D11,
 0x0468DF, 0x061DCA, 0x03F7F5, 0x05812C, 0x03A000, 0x05072C, 0x03248D, 0x03F353,
 0x0468DF, 0x03F7F5, 0x03B8A6, 0x046370, 0x025E24, 0x03C0D8, 0x019620, 0x02334F,
 0x038919, 0x032E91, 0x029D0D, 0x02455E, 0x058C50, 0x04FE3F, 0x052F69, 0x047E65,
 0x04A000, 0x0356D6, 0x03A243, 0x02B365, 0x024CD2, 0x011A85, 0x01DC3E, 0x00EBD9,
 0x029218, 0x020510, 0x01EE69, 0x01DEA2, 0x01C1E2, 0x00E559, 0x0149B0, 0x00CA2D,
},
{
 0x02AAAB, 0x03B2E3, 0x0515F8, 0x070DE2, 0x037BF2, 0x03B93E, 0x07DA65, 0x068621,
 0x02AAAB, 0x027CF0, 0x0602B1, 0x03FEF3, 0x01FC01, 0x0102FA, 0x02C09F, 0x01B8DA,
 0x05A96A, 0x04F632, 0x06A9CE, 0x053C3E, 0x036AED, 0x01BE09, 0x039B2D, 0x01916B,
 0x05E129, 0x0827B8, 0x054A9C, 0x0756E5, 0x04D555, 0x06B43B, 0x0430BC, 0x05446F,
 0x05E129, 0x054A9C, 0x04F632, 0x05D9EB, 0x032830, 0x050121, 0x021D80, 0x02EF14,
 0x04B6CC, 0x043E16, 0x037C11, 0x030728, 0x0765C0, 0x06A855, 0x06E9E2, 0x05FDDB,
 0x062AAB, 0x0473C8, 0x04D85A, 0x0399DC, 0x031118, 0x0178B2, 0x027AFD, 0x013A77,
 0x036D76, 0x02B16A, 0x029337, 0x027E2E, 0x0257D8, 0x0131CC, 0x01B796, 0x010D91,
},
{
 0x038000, 0x04DACA, 0x06ACD5, 0x094238, 0x0492AE, 0x04E322, 0x0A4EA5, 0x08900C,
 0x038000, 0x0343FB, 0x07E388, 0x053E9F, 0x029AC1, 0x0153E8, 0x039CD0, 0x02429E,
 0x076E5B, 0x068322, 0x08BEDE, 0x06DF11, 0x047C57, 0x02496B, 0x04BBAB, 0x020EDD,
 0x07B786, 0x0AB421, 0x06F1ED, 0x09A20D, 0x065800, 0x08CC8E, 0x057FF7, 0x06E9D2,
 0x07B786, 0x06F1ED, 0x068322, 0x07AE04, 0x0424BF, 0x06917B, 0x02C6B8, 0x03D9CB,
 0x062FEB, 0x05917D, 0x0492D7, 0x03F964, 0x09B58C, 0x08BCEF, 0x0912F8, 0x07DD30,
 0x081800, 0x05D7F7, 0x065BF6, 0x04B9F1, 0x040670, 0x01EE69, 0x03416C, 0x019CBC,
 0x047FAA, 0x0388DC, 0x036138, 0x03459C, 0x03134C, 0x01915C, 0x0240F5, 0x0161CF,
},
{
 0x040000, 0x058C54, 0x07A0F4, 0x0A94D3, 0x0539EC, 0x0595DD, 0x0BC798, 0x09C932,
 0x040000, 0x03BB68, 0x090409, 0x05FE6D, 0x02FA01, 0x018477, 0x0420EE, 0x029547,
 0x087E1F, 0x07714C, 0x09FEB5, 0x07DA5D, 0x052064, 0x029D0D, 0x0568C3, 0x025A21,
 0x08D1BE, 0x0C3B94, 0x07EFEA, 0x0B0258, 0x074000, 0x0A0E59, 0x06491A, 0x07E6A7,
 0x08D1BE, 0x07EFEA, 0x07714C, 0x08C6E0, 0x04BC48, 0x0781B1, 0x032C3F, 0x04669F,
 0x071232, 0x065D22, 0x053A1A, 0x048ABC, 0x0B18A0, 0x09FC7F, 0x0A5ED3, 0x08FCC9,
 0x094000, 0x06ADAC, 0x074487, 0x0566CA, 0x0499A5, 0x02350B, 0x03B87B, 0x01D7B3,
 0x052430, 0x040A20, 0x03DCD3, 0x03BD45, 0x0383C5, 0x01CAB3, 0x029361, 0x01945A,
},
{
 0x050000, 0x06EF69, 0x098931, 0x0D3A07, 0x068867, 0x06FB55, 0x0EB97E, 0x0C3B7E,
 0x050000, 0x04AA42, 0x0B450B, 0x077E08, 0x03B881, 0x01E595, 0x05292A, 0x033A99,
 0x0A9DA7, 0x094D9F, 0x0C7E62, 0x09D0F4, 0x06687D, 0x034450, 0x06C2F4, 0x02F0AA,
 0x0B062D, 0x0F4A78, 0x09EBE4, 0x0DC2EE, 0x091000, 0x0C91EF, 0x07DB61, 0x09E050,
 0x0B062D, 0x09EBE4, 0x094D9F, 0x0AF898, 0x05EB59, 0x09621D, 0x03F74F, 0x058046,
 0x08D6BE, 0x07F46A, 0x0688A0, 0x05AD6B, 0x0DDEC8, 0x0C7B9F, 0x0CF687, 0x0B3BFB,
 0x0B9000, 0x085917, 0x0915A8, 0x06C07D, 0x05C00E, 0x02C24D, 0x04A69A, 0x024D9F,
 0x066D3C, 0x050CA7, 0x04D407, 0x04AC96, 0x0464B6, 0x023D5F, 0x033839, 0x01F971,
},
{
 0x060000, 0x08527E, 0x0B716E, 0x0FDF3C, 0x07D6E1, 0x0860CC, 0x11AB63, 0x0EADCB,
 0x060000, 0x05991C, 0x0D860D, 0x08FDA3, 0x047702, 0x0246B3, 0x063165, 0x03DFEA,
 0x0CBD2E, 0x0B29F1, 0x0EFE0F, 0x0BC78B, 0x07B096, 0x03EB93, 0x081D24, 0x038732,
 0x0D3A9C, 0x12595D, 0x0BE7DF, 0x108384, 0x0AE000, 0x0F1585, 0x096DA8, 0x0BD9FA,
 0x0D3A9C, 0x0BE7DF, 0x0B29F1, 0x0D2A50, 0x071A6B, 0x0B4289, 0x04C25F, 0x0699EE,
 0x0A9B4A, 0x098BB2, 0x07D727, 0x06D01A, 0x10A4F0, 0x0EFABE, 0x0F8E3C, 0x0D7B2E,
 0x0DE000, 0x0A0482, 0x0AE6CA, 0x081A2F, 0x06E677, 0x034F90, 0x0594B9, 0x02C38C,
 0x07B649, 0x060F2F, 0x05CB3C, 0x059BE7, 0x0545A7, 0x02B00C, 0x03DD11, 0x025E87,
},
{
 0x080000, 0x0B18A8, 0x0F41E8, 0x1529A5, 0x0A73D7, 0x0B2BBB, 0x178F2F, 0x139264,
 0x080000, 0x0776CF, 0x120812, 0x0BFCD9, 0x05F402, 0x0308EF, 0x0841DC, 0x052A8E,
 0x10FC3E, 0x0EE297, 0x13FD69, 0x0FB4B9, 0x0A40C8, 0x053A1A, 0x0AD186, 0x04B442,
 0x11A37B, 0x187727, 0x0FDFD4, 0x1604B0, 0x0E8000, 0x141CB1, 0x0C9235, 0x0FCD4D,
 0x11A37B, 0x0FDFD4, 0x0EE297, 0x118DC0, 0x09788F, 0x0F0362, 0x06587F, 0x08CD3D,
 0x0E2463, 0x0CBA43, 0x0A7434, 0x091577, 0x163140, 0x13F8FE, 0x14BDA5, 0x11F992,
 0x128000, 0x0D5B58, 0x0E890D, 0x0ACD94, 0x093349, 0x046A15, 0x0770F7, 0x03AF65,
 0x0A4861, 0x08143F, 0x07B9A6, 0x077A89, 0x070789, 0x039565, 0x0526C2, 0x0328B4,
},
{
 0x0C0000, 0x10A4FD, 0x16E2DB, 0x1FBE78, 0x0FADC3, 0x10C198, 0x2356C7, 0x1D5B96,
 0x0C0000, 0x0B3237, 0x1B0C1A, 0x11FB46, 0x08EE03, 0x048D66, 0x0C62CA, 0x07BFD5,
 0x197A5D, 0x1653E3, 0x1DFC1E, 0x178F16, 0x0F612C, 0x07D727, 0x103A49, 0x070E64,
 0x1A7539, 0x24B2BB, 0x17CFBD, 0x210709, 0x15C000, 0x1E2B0A, 0x12DB4F, 0x17B3F4,
 0x1A7539, 0x17CFBD, 0x1653E3, 0x1A54A0, 0x0E34D7, 0x168513, 0x0984BE, 0x0D33DC,
 0x153695, 0x131765, 0x0FAE4E, 0x0DA033, 0x2149E1, 0x1DF57D, 0x1F1C78, 0x1AF65B,
 0x1BC000, 0x140904, 0x15CD94, 0x10345E, 0x0DCCEE, 0x069F20, 0x0B2972, 0x058718,
 0x0F6C91, 0x0C1E5E, 0x0B9678, 0x0B37CE, 0x0A8B4E, 0x056018, 0x07BA22, 0x04BD0E,
},
{
 0x110000, 0x179466, 0x206C0C, 0x2CF87F, 0x16362A, 0x17BCED, 0x321044, 0x299714,
 0x110000, 0x0FDC79, 0x265125, 0x19794E, 0x0CA685, 0x0672FB, 0x118BF4, 0x0AFA6D,
 0x241804, 0x1FA181, 0x2A7A80, 0x21600A, 0x15C9A9, 0x0B1B77, 0x16FD3C, 0x09FF0D,
 0x257B66, 0x33FD33, 0x21BBA2, 0x2EC9F7, 0x1ED000, 0x2ABCF9, 0x1AB6B0, 0x219444,
 0x257B66, 0x21BBA2, 0x1FA181, 0x254D38, 0x142030, 0x1FE730, 0x0D7C0E, 0x12B423,
 0x1E0D52, 0x1B0BCF, 0x1636EE, 0x134D9E, 0x2F28A9, 0x2A711B, 0x2C12FF, 0x263256,
 0x275000, 0x1C621B, 0x1EE33C, 0x16F4DB, 0x138CFB, 0x09616E, 0x0FD00C, 0x07D4B7,
 0x15D9CE, 0x112B06, 0x106A80, 0x0FE464, 0x0EF004, 0x079D77, 0x0AF25B, 0x06B67F,
},
{
 0x160000, 0x1E83CF, 0x29F53D, 0x3A3286, 0x1CBE90, 0x1EB842, 0x40C9C2, 0x35D293,
 0x160000, 0x1486BA, 0x319630, 0x20F756, 0x105F06, 0x085891, 0x16B51E, 0x0E3506,
 0x2EB5AA, 0x28EF20, 0x36F8E1, 0x2B30FE, 0x1C3225, 0x0E5FC7, 0x1DC030, 0x0CEFB7,
 0x308193, 0x4347AC, 0x2BA786, 0x3C8CE5, 0x27E000, 0x374EE7, 0x229212, 0x2B7494,
 0x308193, 0x2BA786, 0x28EF20, 0x3045D0, 0x1A0B89, 0x29494D, 0x11735D, 0x183469,
 0x26E410, 0x230039, 0x1CBF8F, 0x18FB09, 0x3D0771, 0x36ECBA, 0x390986, 0x316E52,
 0x32E000, 0x24BB33, 0x27F8E4, 0x1DB557, 0x194D09, 0x0C23BB, 0x1476A6, 0x0A2256,
 0x1C470A, 0x1637AD, 0x153E87, 0x1490FA, 0x1354B9, 0x09DAD6, 0x0E2A94, 0x08AFF0,
},
{
 0x1C0000, 0x26D64D, 0x3566AA, 0x4A11C2, 0x249572, 0x27190E, 0x527525, 0x44805E,
 0x1C0000, 0x1A1FD6, 0x3F1C3E, 0x29F4F9, 0x14D607, 0x0A9F44, 0x1CE683, 0x1214F0,
 0x3B72D9, 0x341911, 0x45F6F0, 0x36F889, 0x23E2BB, 0x124B5B, 0x25DD54, 0x1076E9,
 0x3DBC30, 0x55A109, 0x378F64, 0x4D1069, 0x32C000, 0x46646C, 0x2BFFB9, 0x374E8E,
 0x3DBC30, 0x378F64, 0x341911, 0x3D7020, 0x2125F5, 0x348BD6, 0x1635BC, 0x1ECE57,
 0x317F5B, 0x2C8BEB, 0x2496B6, 0x1FCB22, 0x4DAC61, 0x45E778, 0x4897C2, 0x3EE97F,
 0x40C000, 0x2EBFB5, 0x32DFAE, 0x25CF86, 0x203380, 0x0F734B, 0x1A0B5F, 0x0CE5E2,
 0x23FD53, 0x1C46DC, 0x1B09C4, 0x1A2CE1, 0x189A60, 0x0C8AE2, 0x1207A5, 0x0B0E77,
},
{
 0x220000, 0x2F28CC, 0x40D818, 0x59F0FE, 0x2C6C53, 0x2F79DA, 0x642089, 0x532E29,
 0x220000, 0x1FB8F1, 0x4CA24B, 0x32F29C, 0x194D09, 0x0CE5F7, 0x2317E8, 0x15F4DB,
 0x483007, 0x3F4303, 0x54F4FF, 0x42C014, 0x2B9351, 0x1636EE, 0x2DFA79, 0x13FE1A,
 0x4AF6CC, 0x67FA67, 0x437743, 0x5D93EE, 0x3DA000, 0x5579F1, 0x356D61, 0x432888,
 0x4AF6CC, 0x437743, 0x3F4303, 0x4A9A70, 0x284060, 0x3FCE60, 0x1AF81B, 0x256845,
 0x3C1AA5, 0x36179D, 0x2C6DDD, 0x269B3C, 0x5E5152, 0x54E237, 0x5825FE, 0x4C64AD,
 0x4EA000, 0x38C437, 0x3DC678, 0x2DE9B5, 0x2719F7, 0x12C2DB, 0x1FA018, 0x0FA96E,
 0x2BB39B, 0x22560C, 0x20D500, 0x1FC8C8, 0x1DE007, 0x0F3AEE, 0x15E4B7, 0x0D6CFE,
},
{
 0x2C0000, 0x3D079E, 0x53EA79, 0x74650C, 0x397D20, 0x3D7083, 0x819383, 0x6BA525,
 0x2C0000, 0x290D75, 0x632C61, 0x41EEAC, 0x20BE0C, 0x10B121, 0x2D6A3B, 0x1C6A0C,
 0x5D6B54, 0x51DE40, 0x6DF1C2, 0x5661FB, 0x38644B, 0x1CBF8F, 0x3B8060, 0x19DF6D,
 0x610326, 0x868F57, 0x574F0B, 0x7919CA, 0x4FC000, 0x6E9DCE, 0x452423, 0x56E928,
 0x610326, 0x574F0B, 0x51DE40, 0x608BA0, 0x341713, 0x52929A, 0x22E6BA, 0x3068D2,
 0x4DC821, 0x460071, 0x397F1E, 0x31F611, 0x7A0EE2, 0x6DD974, 0x72130C, 0x62DCA3,
 0x65C000, 0x497665, 0x4FF1C9, 0x3B6AAE, 0x329A12, 0x184776, 0x28ED4D, 0x1444AC,
 0x388E14, 0x2C6F5A, 0x2A7D0F, 0x2921F4, 0x26A973, 0x13B5AD, 0x1C5528, 0x115FDF,
},
};

static const uint32_t inter_quant[16][64] = {
{
 0x010000, 0x017946, 0x01A5A9, 0x0248DC, 0x016363, 0x0152A7, 0x0243EC, 0x0209EA,
 0x012000, 0x00E248, 0x01BBDA, 0x015CBC, 0x00A486, 0x0053E0, 0x00F036, 0x008095,
 0x01B701, 0x016959, 0x01B0B9, 0x0153FD, 0x00F8E7, 0x007EE4, 0x00EA30, 0x007763,
 0x01B701, 0x0260EB, 0x019DE9, 0x023E1B, 0x017000, 0x01FE6E, 0x012DB5, 0x01A27B,
 0x01E0D1, 0x01B0B9, 0x018A33, 0x01718D, 0x00D87A, 0x014449, 0x007B9A, 0x00AB71,
 0x013178, 0x0112EA, 0x00AD08, 0x009BB9, 0x023D97, 0x020437, 0x021CCC, 0x01E6B4,
 0x018000, 0x012DB5, 0x0146D9, 0x0100CE, 0x00CFD2, 0x006E5C, 0x00B0E4, 0x005A2D,
 0x00E9CC, 0x00B7B1, 0x00846F, 0x006B85, 0x008337, 0x0042E5, 0x004A10, 0x002831,
},
{
 0x015555, 0x01F708, 0x023237, 0x030BD0, 0x01D9D9, 0x01C389, 0x03053B, 0x02B7E3,
 0x018000, 0x012DB5, 0x024FCE, 0x01D0FA, 0x00DB5D, 0x006FD5, 0x014048, 0x00AB71,
 0x024957, 0x01E1CC, 0x0240F7, 0x01C551, 0x014BDE, 0x00A92F, 0x013840, 0x009F2F,
 0x024957, 0x032BE4, 0x0227E1, 0x02FD7A, 0x01EAAB, 0x02A893, 0x019247, 0x022DF9,
 0x028116, 0x0240F7, 0x020D99, 0x01ECBC, 0x0120A3, 0x01B061, 0x00A4CE, 0x00E497,
 0x01974B, 0x016E8E, 0x00E6B5, 0x00CFA2, 0x02FCC9, 0x02B04A, 0x02D110, 0x0288F1,
 0x020000, 0x019247, 0x01B3CC, 0x015668, 0x011518, 0x009325, 0x00EBDA, 0x00783D,
 0x0137BB, 0x00F4ED, 0x00B093, 0x008F5C, 0x00AEF4, 0x005931, 0x0062BF, 0x003597,
},
{
 0x01AAAB, 0x0274CB, 0x02BEC4, 0x03CEC4, 0x02504F, 0x02346C, 0x03C689, 0x0365DC,
 0x01E000, 0x017922, 0x02E3C1, 0x024539, 0x011235, 0x008BCA, 0x01905A, 0x00D64D,
 0x02DBAD, 0x025A40, 0x02D134, 0x0236A5, 0x019ED6, 0x00D37B, 0x018650, 0x00C6FB,
 0x02DBAD, 0x03F6DD, 0x02B1D9, 0x03BCD8, 0x026555, 0x0352B8, 0x01F6D8, 0x02B977,
 0x03215C, 0x02D134, 0x029100, 0x0267EB, 0x0168CC, 0x021C7A, 0x00CE01, 0x011DBD,
 0x01FD1E, 0x01CA31, 0x012062, 0x01038A, 0x03BBFB, 0x035C5C, 0x038554, 0x032B2D,
 0x028000, 0x01F6D8, 0x0220C0, 0x01AC02, 0x015A5E, 0x00B7EF, 0x0126D1, 0x00964C,
 0x0185A9, 0x013228, 0x00DCB8, 0x00B333, 0x00DAB2, 0x006F7D, 0x007B6F, 0x0042FC,
},
{
 0x020000, 0x02F28D, 0x034B52, 0x0491B8, 0x02C6C5, 0x02A54E, 0x0487D8, 0x0413D5,
 0x024000, 0x01C48F, 0x0377B5, 0x02B977, 0x01490C, 0x00A7BF, 0x01E06C, 0x01012A,
 0x036E03, 0x02D2B3, 0x036172, 0x02A7FA, 0x01F1CE, 0x00FDC7, 0x01D460, 0x00EEC7,
 0x036E03, 0x04C1D6, 0x033BD1, 0x047C37, 0x02E000, 0x03FCDD, 0x025B6A, 0x0344F5,
 0x03C1A1, 0x036172, 0x031466, 0x02E31B, 0x01B0F5, 0x028892, 0x00F735, 0x0156E2,
 0x0262F1, 0x0225D5, 0x015A10, 0x013772, 0x047B2D, 0x04086E, 0x043998, 0x03CD69,
 0x030000, 0x025B6A, 0x028DB3, 0x02019B, 0x019FA3, 0x00DCB8, 0x0161C7, 0x00B45B,
 0x01D398, 0x016F63, 0x0108DD, 0x00D70A, 0x01066F, 0x0085C9, 0x00941F, 0x005062,
},
{
 0x02AAAB, 0x03EE11, 0x04646D, 0x0617A0, 0x03B3B2, 0x038713, 0x060A75, 0x056FC6,
 0x030000, 0x025B6A, 0x049F9B, 0x03A1F4, 0x01B6BB, 0x00DFAA, 0x028090, 0x0156E2,
 0x0492AE, 0x03C399, 0x0481ED, 0x038AA2, 0x0297BD, 0x01525F, 0x027080, 0x013E5E,
 0x0492AE, 0x0657C8, 0x044FC1, 0x05FAF4, 0x03D555, 0x055126, 0x03248D, 0x045BF2,
 0x05022D, 0x0481ED, 0x041B33, 0x03D979, 0x024147, 0x0360C3, 0x01499C, 0x01C92E,
 0x032E96, 0x02DD1C, 0x01CD6A, 0x019F43, 0x05F991, 0x056093, 0x05A220, 0x0511E1,
 0x040000, 0x03248D, 0x036799, 0x02ACCF, 0x022A2F, 0x01264B, 0x01D7B5, 0x00F079,
 0x026F75, 0x01E9D9, 0x016127, 0x011EB8, 0x015DE9, 0x00B262, 0x00C57F, 0x006B2D,
},
{
 0x038000, 0x052876, 0x05C3CF, 0x07FF02, 0x04DBD9, 0x04A148, 0x07EDBA, 0x0722B4,
 0x03F000, 0x0317FB, 0x06117C, 0x04C491, 0x023FD5, 0x01258F, 0x0348BD, 0x01C209,
 0x060085, 0x04F0B9, 0x05EA87, 0x04A5F5, 0x036728, 0x01BC1C, 0x0333A8, 0x01A1DB,
 0x060085, 0x085336, 0x05A8AE, 0x07D960, 0x050800, 0x06FA82, 0x041FF9, 0x05B8AE,
 0x0692DA, 0x05EA87, 0x0563B2, 0x050D6E, 0x02F5AD, 0x046F00, 0x01B09C, 0x02580C,
 0x042D25, 0x03C235, 0x025D9B, 0x022108, 0x07D78F, 0x070EC1, 0x0764CA, 0x06A777,
 0x054000, 0x041FF9, 0x0477F9, 0x0382D0, 0x02D75E, 0x018242, 0x026B1D, 0x013B9F,
 0x03324A, 0x0282ED, 0x01CF83, 0x017851, 0x01CB42, 0x00EA21, 0x010336, 0x008CAC,
},
{
 0x040000, 0x05E519, 0x0696A4, 0x092370, 0x058D8A, 0x054A9C, 0x090FB0, 0x0827AA,
 0x048000, 0x03891F, 0x06EF69, 0x0572EE, 0x029218, 0x014F7E, 0x03C0D8, 0x020254,
 0x06DC05, 0x05A565, 0x06C2E4, 0x054FF3, 0x03E39B, 0x01FB8E, 0x03A8C0, 0x01DD8D,
 0x06DC05, 0x0983AC, 0x0677A2, 0x08F86E, 0x05C000, 0x07F9B9, 0x04B6D4, 0x0689EB,
 0x078343, 0x06C2E4, 0x0628CC, 0x05C635, 0x0361EA, 0x051124, 0x01EE69, 0x02ADC5,
 0x04C5E1, 0x044BAA, 0x02B41F, 0x026EE5, 0x08F65A, 0x0810DD, 0x087330, 0x079AD1,
 0x060000, 0x04B6D4, 0x051B65, 0x040337, 0x033F47, 0x01B970, 0x02C38F, 0x0168B6,
 0x03A730, 0x02DEC6, 0x0211BA, 0x01AE14, 0x020CDD, 0x010B93, 0x01283E, 0x00A0C4,
},
{
 0x050000, 0x075E60, 0x083C4D, 0x0B6C4C, 0x06F0ED, 0x069D43, 0x0B539C, 0x0A3194,
 0x05A000, 0x046B67, 0x08AB44, 0x06CFAA, 0x03369E, 0x01A35E, 0x04B10F, 0x0282E8,
 0x089307, 0x070EBF, 0x08739C, 0x06A3F0, 0x04DC82, 0x027A72, 0x0492F0, 0x0254F0,
 0x089307, 0x0BE497, 0x08158B, 0x0B3689, 0x073000, 0x09F827, 0x05E489, 0x082C66,
 0x096413, 0x08739C, 0x07B2FF, 0x0737C2, 0x043A64, 0x06556D, 0x026A04, 0x035936,
 0x05F75A, 0x055E94, 0x036127, 0x030A9E, 0x0B33F1, 0x0A1514, 0x0A8FFC, 0x098186,
 0x078000, 0x05E489, 0x06623F, 0x050405, 0x040F19, 0x0227CC, 0x037473, 0x01C2E3,
 0x0490FC, 0x039677, 0x029629, 0x021999, 0x029015, 0x014E78, 0x01724E, 0x00C8F5,
},
{
 0x060000, 0x08D7A6, 0x09E1F6, 0x0DB528, 0x085450, 0x07EFEA, 0x0D9788, 0x0C3B7E,
 0x06C000, 0x054DAE, 0x0A671E, 0x082C66, 0x03DB24, 0x01F73E, 0x05A145, 0x03037D,
 0x0A4A08, 0x087818, 0x0A2455, 0x07F7ED, 0x05D569, 0x02F955, 0x057D20, 0x02CC54,
 0x0A4A08, 0x0E4582, 0x09B373, 0x0D74A5, 0x08A000, 0x0BF696, 0x07123E, 0x09CEE0,
 0x0B44E4, 0x0A2455, 0x093D32, 0x08A950, 0x0512DF, 0x0799B6, 0x02E59E, 0x0404A7,
 0x0728D2, 0x06717F, 0x040E2F, 0x03A657, 0x0D7187, 0x0C194B, 0x0CACC8, 0x0B683A,
 0x090000, 0x07123E, 0x07A918, 0x0604D2, 0x04DEEA, 0x029629, 0x042556, 0x021D11,
 0x057AC8, 0x044E28, 0x031A97, 0x02851E, 0x03134C, 0x01915C, 0x01BC5D, 0x00F126,
},
{
 0x080000, 0x0BCA33, 0x0D2D48, 0x1246E0, 0x0B1B15, 0x0A9538, 0x121F5F, 0x104F53,
 0x090000, 0x07123E, 0x0DDED2, 0x0AE5DD, 0x052430, 0x029EFD, 0x0781B1, 0x0404A7,
 0x0DB80B, 0x0B4ACB, 0x0D85C7, 0x0A9FE7, 0x07C736, 0x03F71D, 0x075180, 0x03BB1A,
 0x0DB80B, 0x130757, 0x0CEF44, 0x11F0DC, 0x0B8000, 0x0FF372, 0x096DA8, 0x0D13D6,
 0x0F0686, 0x0D85C7, 0x0C5198, 0x0B8C6A, 0x06C3D4, 0x0A2248, 0x03DCD3, 0x055B8A,
 0x098BC3, 0x089754, 0x05683E, 0x04DDC9, 0x11ECB4, 0x1021B9, 0x10E661, 0x0F35A3,
 0x0C0000, 0x096DA8, 0x0A36CB, 0x08066E, 0x067E8E, 0x0372E1, 0x05871E, 0x02D16B,
 0x074E60, 0x05BD8B, 0x042374, 0x035C28, 0x0419BB, 0x021726, 0x02507C, 0x014188,
},
{
 0x0C0000, 0x11AF4C, 0x13C3EC, 0x1B6A50, 0x10A89F, 0x0FDFD4, 0x1B2F0F, 0x1876FD,
 0x0D8000, 0x0A9B5D, 0x14CE3C, 0x1058CB, 0x07B649, 0x03EE7B, 0x0B4289, 0x0606FB,
 0x149410, 0x10F030, 0x1448AB, 0x0FEFDA, 0x0BAAD2, 0x05F2AB, 0x0AFA40, 0x0598A7,
 0x149410, 0x1C8B03, 0x1366E6, 0x1AE949, 0x114000, 0x17ED2B, 0x0E247C, 0x139DC1,
 0x1689C8, 0x1448AB, 0x127A63, 0x11529F, 0x0A25BE, 0x0F336D, 0x05CB3C, 0x08094E,
 0x0E51A4, 0x0CE2FE, 0x081C5D, 0x074CAE, 0x1AE30E, 0x183296, 0x195991, 0x16D074,
 0x120000, 0x0E247C, 0x0F5230, 0x0C09A5, 0x09BDD5, 0x052C51, 0x084AAC, 0x043A21,
 0x0AF590, 0x089C51, 0x06352E, 0x050A3B, 0x062698, 0x0322B9, 0x0378BA, 0x01E24D,
},
{
 0x110000, 0x190DAC, 0x1C0039, 0x26D69C, 0x17998C, 0x167D16, 0x2682AB, 0x22A891,
 0x132000, 0x0F06C3, 0x1D797F, 0x172876, 0x0AECE7, 0x0591D9, 0x0FF398, 0x0889E3,
 0x1D2717, 0x17FEEF, 0x1CBC47, 0x1693CA, 0x108754, 0x086D1D, 0x0F8D30, 0x07ED98,
 0x1D2717, 0x286F9A, 0x1B7C71, 0x261FD3, 0x187000, 0x21E552, 0x140904, 0x1BCA27,
 0x1FEDDC, 0x1CBC47, 0x1A2D62, 0x188A62, 0x0E6022, 0x1588DA, 0x083540, 0x0B6284,
 0x1448FE, 0x124192, 0x0B7D84, 0x0A574B, 0x2616FF, 0x2247AA, 0x23E98D, 0x2051FA,
 0x198000, 0x140904, 0x15B46F, 0x110DAA, 0x0DCCEE, 0x07541E, 0x0BBF1F, 0x05FD04,
 0x0F868B, 0x0C32C8, 0x08CB57, 0x0723D4, 0x08B6AD, 0x047130, 0x04EB08, 0x02AB42,
},
{
 0x160000, 0x206C0C, 0x243C86, 0x3242E8, 0x1E8A79, 0x1D1A59, 0x31D646, 0x2CDA25,
 0x18C000, 0x13722A, 0x2624C3, 0x1DF820, 0x0E2385, 0x073537, 0x14A4A7, 0x0B0CCC,
 0x25BA1D, 0x1F0DAE, 0x252FE4, 0x1D37BB, 0x1563D6, 0x0AE78E, 0x142021, 0x0A4288,
 0x25BA1D, 0x345430, 0x2391FB, 0x31565C, 0x1FA000, 0x2BDD7A, 0x19ED8D, 0x23F68C,
 0x2951EF, 0x252FE4, 0x21E061, 0x1FC224, 0x129A87, 0x1BDE47, 0x0A9F44, 0x0EBBBA,
 0x1A4058, 0x17A026, 0x0EDEAB, 0x0D61E9, 0x314AEF, 0x2C5CBE, 0x2E798A, 0x29D380,
 0x210000, 0x19ED8D, 0x1C16AE, 0x1611AE, 0x11DC06, 0x097BEA, 0x0F3391, 0x07BFE7,
 0x141787, 0x0FC93E, 0x0B617F, 0x093D6D, 0x0B46C1, 0x05BFA8, 0x065D55, 0x037437,
},
{
 0x1C0000, 0x2943B2, 0x2E1E7C, 0x3FF810, 0x26DEC9, 0x250A43, 0x3F6DCE, 0x3915A3,
 0x1F8000, 0x18BFD8, 0x308BE1, 0x262485, 0x11FEA9, 0x092C75, 0x1A45EB, 0x0E1049,
 0x300425, 0x2785C6, 0x2F5439, 0x252FA8, 0x1B393F, 0x0DE0E4, 0x199D41, 0x0D0EDC,
 0x300425, 0x4299B2, 0x2D456E, 0x3ECB00, 0x284000, 0x37D40F, 0x20FFCB, 0x2DC56D,
 0x3496D3, 0x2F5439, 0x2B1D93, 0x286B74, 0x17AD66, 0x2377FE, 0x0D84E2, 0x12C062,
 0x21692A, 0x1E11A5, 0x12ECDA, 0x110840, 0x3EBC76, 0x387608, 0x3B2652, 0x353BBA,
 0x2A0000, 0x20FFCB, 0x23BFC6, 0x1C1681, 0x16BAF1, 0x0C1213, 0x1358E8, 0x09DCF8,
 0x19924F, 0x141767, 0x0E7C16, 0x0BC28A, 0x0E5A0D, 0x075104, 0x0819B2, 0x04655D,
},
{
 0x220000, 0x321B58, 0x380072, 0x4DAD38, 0x2F3318, 0x2CFA2D, 0x4D0556, 0x455122,
 0x264000, 0x1E0D86, 0x3AF2FE, 0x2E50EB, 0x15D9CE, 0x0B23B2, 0x1FE730, 0x1113C7,
 0x3A4E2D, 0x2FFDDF, 0x39788E, 0x2D2795, 0x210EA8, 0x10DA39, 0x1F1A61, 0x0FDB2F,
 0x3A4E2D, 0x50DF33, 0x36F8E1, 0x4C3FA5, 0x30E000, 0x43CAA5, 0x281209, 0x37944D,
 0x3FDBB7, 0x39788E, 0x345AC4, 0x3114C3, 0x1CC044, 0x2B11B4, 0x106A80, 0x16C509,
 0x2891FC, 0x248324, 0x16FB08, 0x14AE97, 0x4C2DFD, 0x448F54, 0x47D31B, 0x40A3F5,
 0x330000, 0x281209, 0x2B68DF, 0x221B53, 0x1B99DB, 0x0EA83B, 0x177E3E, 0x0BFA09,
 0x1F0D17, 0x18658F, 0x1196AE, 0x0E47A8, 0x116D5A, 0x08E260, 0x09D60F, 0x055684,
},
{
 0x2C0000, 0x40D818, 0x48790C, 0x6485D0, 0x3D14F2, 0x3A34B2, 0x63AC8D, 0x59B44A,
 0x318000, 0x26E454, 0x4C4986, 0x3BF03F, 0x1C470A, 0x0E6A6E, 0x29494D, 0x161998,
 0x4B743A, 0x3E1B5C, 0x4A5FC7, 0x3A6F75, 0x2AC7AC, 0x15CF1D, 0x284041, 0x148510,
 0x4B743A, 0x68A861, 0x4723F6, 0x62ACB8, 0x3F4000, 0x57BAF3, 0x33DB1A, 0x47ED19,
 0x52A3DE, 0x4A5FC7, 0x43C0C2, 0x3F8448, 0x25350D, 0x37BC8E, 0x153E87, 0x1D7775,
 0x3480B0, 0x2F404C, 0x1DBD56, 0x1AC3D2, 0x6295DE, 0x58B97B, 0x5CF313, 0x53A701,
 0x420000, 0x33DB1A, 0x382D5C, 0x2C235D, 0x23B80D, 0x12F7D4, 0x1E6723, 0x0F7FCF,
 0x282F0E, 0x1F927D, 0x16C2FF, 0x127AD9, 0x168D83, 0x0B7F50, 0x0CBAAA, 0x06E86E,
},
};

// ============================================================================
// Helper: av_log2-like function
// ============================================================================

static BINK_NOINLINE int bink_log2(int v) {
    int r = 0;
    while (v >>= 1) r++;
    return r;
}

// ============================================================================
// merge_lists — merge two sub-lists based on bitstream decisions
// (matches FFmpeg's merge() function)
// ============================================================================

static inline int bs_getbit(BINKBITSTREAM* bs);
static inline uint32_t bs_getbits(BINKBITSTREAM* bs, int count);

static BINK_NOINLINE void merge_lists(BINKBITSTREAM* bs, uint8_t* dst, uint8_t* src, int size) {
    uint8_t* src2 = src + size;
    int size2 = size;

    do {
        if (!bs_getbit(bs)) {
            *dst++ = *src++;
            size--;
        } else {
            *dst++ = *src2++;
            size2--;
        }
    } while (size && size2);

    while (size--)
        *dst++ = *src++;
    while (size2--)
        *dst++ = *src2++;
}

// Inline fast-path bit reads (identical to bink_bs_read_bit/_bits when the
// accumulator has enough bits); refill/error delegated to the originals.
static inline int bs_getbit(BINKBITSTREAM* bs) {
    if (!bs->error) {
        if (bs->bitCount > 0) {
            int bit = bs->bits & 1;
            bs->bits >>= 1;
            bs->bitCount--;
            bs->totalBitsRead++;
            return bit;
        }
        // Mid-buffer refill in one 32-bit load (same bits as read_bit).
        if (bs->bufferRemaining >= 4 && bs->buffer) {
            uint32_t val;
            memcpy(&val, bs->buffer, 4);
            bs->bits = val >> 1;
            bs->bitCount = 31;
            bs->buffer += 4;
            bs->bufferRemaining -= 4;
            bs->totalBitsRead++;
            return (int)(val & 1);
        }
    }
    return bink_bs_read_bit_fast(bs);
}

static inline uint32_t bs_getbits(BINKBITSTREAM* bs, int count) {
    if (count > 0 && count < 32 && !bs->error) {
        if (bs->bitCount >= count) {
            uint32_t r = bs->bits & ((1u << count) - 1);
            bs->bits >>= count;
            bs->bitCount -= count;
            bs->totalBitsRead += count;
            return r;
        }
        // Mid-buffer refill: consume the rest from a fresh 32-bit load.
        if (bs->bufferRemaining >= 4 && bs->buffer && bs->bitCount >= 0) {
            uint32_t val, low, res;
            int have = bs->bitCount;
            int need;
            memcpy(&val, bs->buffer, 4);
            need = count - have;
            low = have > 0 ? (bs->bits & ((1u << have) - 1)) : 0;
            res = low | ((val & ((1u << need) - 1)) << have);
            bs->bits = val >> need;
            bs->bitCount = 32 - need;
            bs->buffer += 4;
            bs->bufferRemaining -= 4;
            bs->totalBitsRead += count;
            return res;
        }
    }
    return bink_bs_read_bits_fast(bs, count);
}

// ============================================================================
// read_tree — read Huffman tree from bitstream
// (matches FFmpeg's read_tree())
// ============================================================================

static int read_tree(BINKBITSTREAM* bs, BinkTree* tree) {
    uint8_t tmp1[16] = { 0 }, tmp2[16];
    uint8_t* in = tmp1;
    uint8_t* out = tmp2;
    int i, t, len;

    if (g_binkLog && bink_bs_bits_left(bs) < 4) {
        BINK_LOG( "  [tree-reason] bits_left<4 pos=%d (orig: continue as literal)\n",
                bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }

    tree->vlc_num = bs_getbits(bs, 4);
    if (!tree->vlc_num) {
        for (i = 0; i < 16; i++)
            tree->syms[i] = (uint8_t)i;
    } else if (bs_getbit(bs)) {
        len = bs_getbits(bs, 3);
        for (i = 0; i <= len; i++) {
            tree->syms[i] = (uint8_t)bs_getbits(bs, 4);
            tmp1[tree->syms[i]] = 1;
        }
        for (i = 0; i < 16 && len < 16 - 1; i++)
            if (!tmp1[i])
                tree->syms[++len] = (uint8_t)i;
    } else {
        len = bs_getbits(bs, 2);
        for (i = 0; i < 16; i++)
            in[i] = (uint8_t)i;
        for (i = 0; i <= len; i++) {
            int size = 1 << i;
            for (t = 0; t < 16; t += size << 1)
                merge_lists(bs, out + t, in + t, size);
            uint8_t* tmp = in;
            in = out;
            out = tmp;
        }
        memcpy(tree->syms, in, 16);
    }
    /* combined LUT: one load per GET_HUFF (decode bits + syms mapping),
       byte-identical to syms[bink_vlc_decode(bs, vlc_num)] */
    tree->maxbits = bink_tree_lens_table[tree->vlc_num][15];
    for (i = 0; i < 128; i++) {
        tree->lut[i].val  = tree->syms[bink_vlc_tables[tree->vlc_num][i].symbol];
        tree->lut[i].bits = bink_vlc_tables[tree->vlc_num][i].bits;
    }
    return 0;
}

// ============================================================================
// init_lengths — compute bit lengths for each bundle
// (matches FFmpeg's init_lengths())
// ============================================================================

void init_lengths(int width, int bw, BinkBundle* bundle) {
    width = (width + 7) & ~7;

    bundle[BINK_SRC_BLOCK_TYPES].len = bink_log2((width >> 3) + 511) + 1;
    bundle[BINK_SRC_SUB_BLOCK_TYPES].len = bink_log2((width >> 4) + 511) + 1;
    bundle[BINK_SRC_COLORS].len = bink_log2(bw * 64 + 511) + 1;
    bundle[BINK_SRC_INTRA_DC].len =
    bundle[BINK_SRC_INTER_DC].len =
    bundle[BINK_SRC_X_OFF].len =
    bundle[BINK_SRC_Y_OFF].len = bink_log2((width >> 3) + 511) + 1;
    bundle[BINK_SRC_PATTERN].len = bink_log2((bw << 3) + 511) + 1;
    bundle[BINK_SRC_RUN].len = bink_log2(bw * 48 + 511) + 1;
}

// ============================================================================
// GET_HUFF — decode one symbol using bundle's tree.
// Single combined LUT (tree->lut: value + bit length per 7-bit peek) built
// in read_tree; byte-identical to syms[bink_vlc_decode(bs, vlc_num)].
// ============================================================================

static BINK_NOINLINE int bink_huff_slow(BINKBITSTREAM* bs, const BinkTree* tree) {
    /* Slow: bitCount < maxbits. Assemble the maxbits-bit window read-only
     * (accumulator + buffer bytes + zeros past the end, exactly like the
     * reference peek), then consume only the decoded length with the
     * reference read_bits() refill semantics — one pass instead of the
     * reference peek(save/read/restore) + skip(read) double pass. */
    int maxbits = tree->maxbits;
    int have = bs->bitCount;
    int need = maxbits - have;
    uint32_t fresh = 0;
    uint32_t window;
    int bits;

    if (need > 0 && bs->bufferRemaining > 0 && bs->buffer != NULL)
        fresh = *bs->buffer;
    window = (bs->bits & ((1u << have) - 1)) | (fresh << have);
    bits = tree->lut[window & 127].bits;

    if (have >= bits) {
        bs->bits >>= bits;
        bs->bitCount -= bits;
        bs->totalBitsRead += bits;
    } else {
        int count = bits;
        int take = have;
        bs->totalBitsRead += take;
        count -= take;
        bs->bits = 0;
        bs->bitCount = 0;
        while (count > 0) {
            if (bs->bufferRemaining <= 0 || bs->buffer == NULL) {
                bs->error = 1;
                break;
            }
            if (bs->bufferRemaining >= 4) {
                uint32_t val;
                memcpy(&val, bs->buffer, 4);
                bs->bits = val;
                bs->bitCount = 32;
                bs->buffer += 4;
                bs->bufferRemaining -= 4;
            } else {
                int i;
                bs->bits = 0;
                for (i = 0; i < 4 && bs->bufferRemaining > 0; i++) {
                    bs->bits |= (uint32_t)(*bs->buffer) << (i * 8);
                    bs->buffer++;
                    bs->bufferRemaining--;
                    bs->bitCount += 8;
                }
            }
            take = count < bs->bitCount ? count : bs->bitCount;
            bs->bits >>= take;
            bs->bitCount -= take;
            bs->totalBitsRead += take;
            count -= take;
        }
    }
    return tree->lut[window & 127].val;
}

static inline int bink_huff_value(BINKBITSTREAM* bs, const BinkTree* tree) {
    int maxbits = tree->maxbits;

    if (!bs->error && bs->bitCount >= maxbits) {
        int idx;
        if (maxbits <= 0)
            idx = 0;
        else {
            int mb = maxbits > 7 ? 7 : maxbits;
            idx = (int)(bs->bits & ((1u << mb) - 1u));
        }
        int bits = tree->lut[idx].bits;
        bs->bits >>= bits;
        bs->bitCount -= bits;
        bs->totalBitsRead += bits;
        return tree->lut[idx].val;
    }
    if (bs->error)
        return tree->lut[0].val;
    return bink_huff_slow(bs, tree);
}

// Out-of-line hook for tools/bench/bench_micro.cpp: exposes the inlined
// bink_huff_value fast path (BinkTree.lut) so the microbenchmark measures the
// real hot Huffman decode instead of a copy.
int bink_huff_value_wrapper(BINKBITSTREAM* bs, const BinkTree* tree) {
    return bink_huff_value(bs, tree);
}

#define GET_HUFF(bs, tree) bink_huff_value((bs), &(tree))

// Local bit accumulator for Huffman-heavy reader loops. It mirrors the
// bitstream fields 1:1 and syncs back before slow/tail/error calls and at exit.
typedef struct {
    uint32_t bits;
    int bitCount;
    int totalBits;
    int error;
} BinkHuffAcc;

static __forceinline void huff_acc_load(BinkHuffAcc* a, const BINKBITSTREAM* bs) {
    a->bits = bs->bits;
    a->bitCount = bs->bitCount;
    a->totalBits = bs->totalBitsRead;
    a->error = bs->error;
}

static __forceinline void huff_acc_store(const BinkHuffAcc* a, BINKBITSTREAM* bs) {
    bs->bits = a->bits;
    bs->bitCount = a->bitCount;
    bs->totalBitsRead = a->totalBits;
    bs->error = a->error;
}

// Inlined fast path of bink_huff_value(), including the 4-byte refill used by
// bink_huff_slow() when a code crosses the accumulator end. Partial-buffer
// tails and errors sync back to bink_huff_value() (exact reference state).
static __forceinline int huff_acc_value(BinkHuffAcc* a, BINKBITSTREAM* bs, const BinkTree* tree) {
    int maxbits = tree->maxbits;
    if (!a->error) {
        if (a->bitCount >= maxbits) {
            int idx;
            if (maxbits <= 0)
                idx = 0;
            else {
                int mb = maxbits > 7 ? 7 : maxbits;
                idx = (int)(a->bits & ((1u << mb) - 1u));
            }
            int nbits = tree->lut[idx].bits;
            a->bits >>= nbits;
            a->bitCount -= nbits;
            a->totalBits += nbits;
            return tree->lut[idx].val;
        }
        if (a->bitCount >= 0 && bs->bufferRemaining >= 4 && bs->buffer) {
            uint32_t val, window;
            int have = a->bitCount;
            int idx, nbits, need;
            memcpy(&val, bs->buffer, 4);
            window = (have > 0 ? (a->bits & ((1u << have) - 1u)) : 0) |
                     ((uint32_t)(uint8_t)val << have);
            idx = (int)(window & 127);
            nbits = tree->lut[idx].bits;
            need = nbits - have;
            if (need <= 0) {
                a->bits >>= nbits;
                a->bitCount -= nbits;
                a->totalBits += nbits;
                return tree->lut[idx].val;
            }
            bs->buffer += 4;
            bs->bufferRemaining -= 4;
            a->bits = val >> need;
            a->bitCount = 32 - need;
            a->totalBits += nbits;
            return tree->lut[idx].val;
        }
    }
    huff_acc_store(a, bs);
    {
        int v = bink_huff_value(bs, tree);
        huff_acc_load(a, bs);
        return v;
    }
}

// ============================================================================
// CHECK_READ_VAL macro — check if bundle has data, read count
// (orig sub_100044A0: gate *a1 == a1[1] i.e. cur_ptr == cur_dec;
//  t==0: cur_ptr = data+4, cur_dec = data  [orig :10813-10817])
// ============================================================================

#define CHECK_READ_VAL(bs, b, t) \
    if (!(b)->cur_dec || (b)->cur_dec != (b)->cur_ptr) \
        return 0; \
    (t) = bs_getbits(bs, (b)->len); \
    if (!(t)) { \
        (b)->cur_ptr = (b)->data + 4; \
        (b)->cur_dec = (b)->data; \
        return 0; \
    }

// ============================================================================
// read_bundle — read one bundle's tree from bitstream
// (matches FFmpeg's read_bundle())
// ============================================================================

int read_bundle(BINKBITSTREAM* bs, BinkBundle* b, int bundle_num, BINKVIDEODECODER* dec) {
    int i;

    if (bundle_num == BINK_SRC_COLORS) {
        for (i = 0; i < 16; i++) {
            if (read_tree(bs, &dec->colHigh[i]) < 0)
                return -1;
        }
        dec->colLastVal = 0;
    }
    if (bundle_num != BINK_SRC_INTRA_DC && bundle_num != BINK_SRC_INTER_DC) {
        if (read_tree(bs, &b->tree) < 0)
            return -1;
    }
    b->cur_dec = b->data;
    b->cur_ptr = b->data;

    return 0;
}

// ============================================================================
// read_block_types — decode block type bundle
// (matches FFmpeg's read_block_types())
// ============================================================================

int read_block_types(BINKBITSTREAM* bs, BinkBundle* b) {
    int t, v;

    int last = 0;
    uint8_t* dst;
    int count;

    CHECK_READ_VAL(bs, b, t);
    // orig 10004547/10004549: cur_ptr = data, cur_dec = data + t — fixed for
    // the whole call (never updated while decoding); the write cursor is a
    // separate local. Loop counter lives at [esp+10h].
    b->cur_ptr = b->data;
    b->cur_dec = b->data + t;
    dst = b->data;
    count = t;
    if (b->cur_dec > b->data_end) {
        BINK_LOG( "  [bt-reason] A dec_end>data_end t=%d pos=%d (orig: no check, continue)\n",
            t, bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
    if (g_binkLog && bink_bs_bits_left(bs) < 1) {
        BINK_LOG( "  [bt-reason] B bits_left<1 t=%d pos=%d (continue)\n", t, bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
    if (bs_getbit(bs)) {
        v = bs_getbits(bs, 4);
        memset(dst, v, t);
    } else {
        // Bound the loop to the allocated block-types buffer: a run longer
        // than the remaining room must not write past data+t (ASan/UB). Valid
        // inputs never trigger this; only hostile/mutated ones do.
        BinkHuffAcc acc;
        huff_acc_load(&acc, bs);
        while (count > 0) {
            v = huff_acc_value(&acc, bs, &b->tree);
            if (v < 12) {
                last = v;
                *dst++ = (uint8_t)v;
                count--;
            } else {
                int run = bink_rlelens[v - 12];
                if (g_binkLog && t - (int)(dst - b->data) < run) {
                    huff_acc_store(&acc, bs);
                    BINK_LOG( "  [bt-reason] RLE overflow v=%d run=%d remaining=%d pos=%d (orig: no check, continue)\n",
                        v, run, t - (int)(dst - b->data), bink_bs_bits_read(bs));
                    BINK_FFLUSH();
                }
                memset(dst, (uint8_t)last, run);
                dst += run;
                count -= run;
            }
        }
        huff_acc_store(&acc, bs);
    }
    return 0;
}

// ============================================================================
// read_colors — decode color bundle
// (matches FFmpeg's read_colors; for version < 'i' — BIKf/BIKg/BIKh — each
// value is sign-extended from bit 6 and biased: sign=(int8)v>>7;
// v=((v&0x7F)^sign)-sign; v+=0x80)
// ============================================================================

static int read_colors(BINKBITSTREAM* bs, BinkBundle* b, BINKVIDEODECODER* dec) {
    int t, v;
    const uint8_t* dec_end;

    CHECK_READ_VAL(bs, b, t);
    b->cur_ptr = b->data;
    b->cur_dec = b->data;
    dec_end = b->cur_dec + t;
    if (dec_end > b->data_end) {
        BINK_LOG( "  [clr-reason] A t=%d dec_end>data_end pos=%d bc=%d rem=%d err=%d (orig: continue)\n",
                t, bink_bs_bits_read(bs), bs->bitCount, bs->bufferRemaining, bs->error); BINK_FFLUSH();
    }
    if (g_binkLog && bink_bs_bits_left(bs) < 1) {
        BINK_LOG( "  [clr-reason] B t=%d pos=%d bc=%d rem=%d err=%d (orig: continue)\n",
                t, bink_bs_bits_read(bs), bs->bitCount, bs->bufferRemaining, bs->error); BINK_FFLUSH();
    }
    if (bs_getbit(bs)) {
        dec->colLastVal = GET_HUFF(bs, dec->colHigh[dec->colLastVal]);
        v = GET_HUFF(bs, b->tree);
        v = (dec->colLastVal << 4) | v;
        if (dec->oldColors) {
            int sign = ((int8_t)v) >> 7;
            v = ((v & 0x7F) ^ sign) - sign;
            v += 0x80;
        }
        memset(b->cur_dec, (uint8_t)v, t);
        b->cur_dec += t;
    } else {
        int _loggedC = 0;
        while (b->cur_dec < dec_end) {
            if (g_binkLog && !_loggedC && bink_bs_bits_left(bs) < 2) {
                _loggedC = 1;
                BINK_LOG( "  [clr-reason] C t=%d done=%d pos=%d bc=%d rem=%d err=%d (orig: continue)\n",
                        t, (int)(b->cur_dec - (dec_end - t)), bink_bs_bits_read(bs),
                        bs->bitCount, bs->bufferRemaining, bs->error); BINK_FFLUSH();
            }
            dec->colLastVal = GET_HUFF(bs, dec->colHigh[dec->colLastVal]);
            v = GET_HUFF(bs, b->tree);
            v = (dec->colLastVal << 4) | v;
            if (dec->oldColors) {
                int sign = ((int8_t)v) >> 7;
                v = ((v & 0x7F) ^ sign) - sign;
                v += 0x80;
            }
            *b->cur_dec++ = (uint8_t)v;
        }
    }
    return 0;
}

// ============================================================================
// read_motion_values — decode motion value bundle
// (matches FFmpeg's read_motion_values())
// ============================================================================

static int read_motion_values(BINKBITSTREAM* bs, BinkBundle* b) {
    int t, sign, v;
    const uint8_t* dec_end;

    CHECK_READ_VAL(bs, b, t);
    b->cur_ptr = b->data;
    b->cur_dec = b->data;
    dec_end = b->cur_dec + t;
    if (dec_end > b->data_end) {
        BINK_LOG( "  [x-reason] A dec_end>data_end t=%d pos=%d (orig: continue)\n", t, bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
    if (g_binkLog && bink_bs_bits_left(bs) < 1) {
        BINK_LOG( "  [x-reason] B bits_left<1 t=%d pos=%d (continue)\n", t, bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
    if (bs_getbit(bs)) {
        v = bs_getbits(bs, 4);
        if (v) {
            sign = -bs_getbit(bs);
            v = (v ^ sign) - sign;
        }
        memset(b->cur_dec, (uint8_t)v, t);
        b->cur_dec += t;
    } else {
        uint8_t* dst = b->cur_dec;
        BinkHuffAcc acc;
        huff_acc_load(&acc, bs);
        while (dst < dec_end) {
            int bit, nz, neg;
            v = huff_acc_value(&acc, bs, &b->tree);
            if (!acc.error && acc.bitCount >= 1) {
                // Read the sign bit only for nonzero values, branchlessly.
                bit = (int)(acc.bits & 1u);
                nz = (v != 0);
                neg = -(nz & bit);
                v = (v ^ neg) - neg;
                acc.bits >>= nz;
                acc.bitCount -= nz;
                acc.totalBits += nz;
            } else if (v) {
                huff_acc_store(&acc, bs);
                bit = bs_getbit(bs);
                v = bit ? -v : v;
                huff_acc_load(&acc, bs);
            }
            *dst++ = (uint8_t)v;
        }
        huff_acc_store(&acc, bs);
        b->cur_dec = dst;
    }
    return 0;
}

// ============================================================================
// read_runs — decode run-length bundle
// (matches FFmpeg's read_runs())
// ============================================================================

static BINK_NOINLINE int read_runs(BINKBITSTREAM* bs, BinkBundle* b) {
    int t, v;
    const uint8_t* dec_end;

    CHECK_READ_VAL(bs, b, t);
    b->cur_ptr = b->data;
    b->cur_dec = b->data;
    dec_end = b->cur_dec + t;
    if (dec_end > b->data_end) {
        BINK_LOG( "  [run-reason] A dec_end>data_end t=%d pos=%d cur=%p end=%p bdata=%p bend=%p (orig: continue)\n",
                  t, bink_bs_bits_read(bs), (const void*)b->cur_dec, (const void*)dec_end,
                  (const void*)b->data, (const void*)b->data_end);
        BINK_FFLUSH();
    }
    if (g_binkLog && bink_bs_bits_left(bs) < 1) {
        BINK_LOG( "  [run-reason] B bits_left<1 t=%d pos=%d (continue)\n", t, bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
    if (bs_getbit(bs)) {
        v = bs_getbits(bs, 4);
        memset(b->cur_dec, v, t);
        b->cur_dec += t;
    } else {
        while (b->cur_dec < dec_end)
            *b->cur_dec++ = GET_HUFF(bs, b->tree);
    }
    BINK_FFLUSH();
    return 0;
}

// ============================================================================
// read_patterns — decode pattern bundle
// (matches FFmpeg's read_patterns())
// ============================================================================

static BINK_NOINLINE int read_patterns(BINKBITSTREAM* bs, BinkBundle* b) {
    int t, v;
    const uint8_t* dec_end;

    CHECK_READ_VAL(bs, b, t);
    b->cur_ptr = b->data;
    b->cur_dec = b->data;
    dec_end = b->cur_dec + t;
    if (dec_end > b->data_end) {
        BINK_LOG( "  [pat-reason] A dec_end>data_end t=%d pos=%d (orig: continue)\n", t, bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
    if (g_binkLog && bink_bs_bits_left(bs) < 2) {
        BINK_LOG( "  [pat-reason] B bits_left<2 t=%d pos=%d (continue)\n", t, bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
    while (b->cur_dec < dec_end) {
        v  = GET_HUFF(bs, b->tree);
        v |= GET_HUFF(bs, b->tree) << 4;
        *b->cur_dec++ = (uint8_t)v;
    }
    return 0;
}

// ============================================================================
// read_dcs — decode DC coefficient bundle
// (matches FFmpeg's read_dcs())
// ============================================================================

#define DC_START_BITS 11

static int read_dcs(BINKBITSTREAM* bs, BinkBundle* b, int start_bits, int has_sign) {
    int i, j, len, len2, bsize, sign, v, v2;
    int16_t* dst;

    CHECK_READ_VAL(bs, b, len);
    b->cur_ptr = b->data;
    b->cur_dec = b->data;
    dst = (int16_t*)b->cur_dec;
    v = bs_getbits(bs, start_bits - has_sign);
    if (v && has_sign) {
        sign = -bs_getbit(bs);
        v = (v ^ sign) - sign;
    }
    *dst++ = (int16_t)v;
    len--;
    for (i = 0; i < len; i += 8) {
        len2 = (len - i) < 8 ? (len - i) : 8;
        bsize = bs_getbits(bs, 4);
        if (bsize) {
            for (j = 0; j < len2; j++) {
                v2 = bs_getbits(bs, bsize);
                if (v2) {
                    sign = -bs_getbit(bs);
                    v2 = (v2 ^ sign) - sign;
                }
                v += v2;
                *dst++ = (int16_t)v;
            }
        } else {
            for (j = 0; j < len2; j++)
                *dst++ = (int16_t)v;
        }
    }
    b->cur_dec = (uint8_t*)dst;
    return 0;
}

// ============================================================================
// get_value — retrieve next value from bundle
// (matches FFmpeg's get_value())
// ============================================================================

static int get_value(BINKVIDEODECODER* dec, int bundle) {
    int ret;
    BinkBundle* b = &dec->bundle[bundle];

    if (bundle < BINK_SRC_X_OFF || bundle == BINK_SRC_RUN)
        return *b->cur_ptr++;
    if (bundle == BINK_SRC_X_OFF || bundle == BINK_SRC_Y_OFF)
        return (int8_t)*b->cur_ptr++;
    ret = *(int16_t*)b->cur_ptr;
    b->cur_ptr += 2;
    return ret;
}

// ============================================================================
// get_huff — decode one symbol using bundle's tree
// ============================================================================

static inline int get_huff(BINKBITSTREAM* bs, BinkBundle* b) {
    return GET_HUFF(bs, b->tree);
}

// ============================================================================
// read_dct_coeffs — read 8x8 block of DCT coefficients
// (matches FFmpeg's read_dct_coeffs())
// ============================================================================

#define DCT_LOAD() (_dctBits = bs->bits, _dctCount = bs->bitCount,                     _dctTotal = bs->totalBitsRead, _dctErr = bs->error)
#define DCT_SYNC() (bs->bits = _dctBits, bs->bitCount = _dctCount,                     bs->totalBitsRead = _dctTotal, bs->error = _dctErr)
#define DCT_BIT() (_dctErr ? 0 : (_dctCount > 0 ?     (_dctOld = (int)(_dctBits & 1), _dctBits >>= 1, _dctCount--, _dctTotal++, _dctOld) :     (bs->bufferRemaining >= 4 && bs->buffer ?      (memcpy(&_dctBits, bs->buffer, 4), bs->buffer += 4, bs->bufferRemaining -= 4,       _dctOld = (int)(_dctBits & 1), _dctBits >>= 1, _dctCount = 31, _dctTotal++, _dctOld) :      (DCT_SYNC(), _dctOld = bink_bs_read_bit_fast(bs), DCT_LOAD(), _dctOld))))
#define DCT_BITS(n) (_dctErr || (n) <= 0 ? 0 :     (_dctCount >= (n) ?      (_dctW = _dctBits & ((1u << (n)) - 1), _dctBits >>= (n), _dctCount -= (n),       _dctTotal += (n), _dctW) :      (_dctCount == 0 && bs->bufferRemaining >= 4 && bs->buffer ?       (memcpy(&_dctBits, bs->buffer, 4), bs->buffer += 4, bs->bufferRemaining -= 4,        _dctW = _dctBits & ((1u << (n)) - 1), _dctBits >>= (n), _dctCount = 32 - (n),        _dctTotal += (n), _dctW) :       (DCT_SYNC(), _dctW = bink_bs_read_bits_fast(bs, (n)), DCT_LOAD(), _dctW))))

static __forceinline void dct_decode_pass_zero(BINKBITSTREAM* bs, int32_t block[64],
    const uint8_t* scan, uint8_t* list, int list_start, int list_end,
    int coef_idx[65], int* coef_countp,
    uint32_t* bits_io, int* count_io, int* total_io, int* err_io) {
    uint32_t _dctBits = *bits_io;
    int _dctCount = *count_io, _dctTotal = *total_io, _dctErr = *err_io;
    int _dctOld;
    int list_pos = list_start;
    int coef_count = *coef_countp;

    while (list_pos < list_end) {
        int v = list[list_pos];
        int ccoef, mode;
        if (!v || !DCT_BIT()) {  // NOLINT(bugprone-assignment-in-if-condition,bugprone-inc-dec-in-conditions)
            list_pos++;
            continue;
        }
        ccoef = v >> 2;
        mode = v & 3;
        switch (mode) {  // NOLINT(bugprone-switch-missing-default-case) -- unhandled modes are no-ops
        case 0:
        case 2:
            if (mode == 2) {
                list[list_pos++] = 0;
            } else {
                list[list_pos] = (uint8_t)(((ccoef + 4) << 2) | 1);
            }
            {
                int i;
                for (i = 0; i < 4; i++, ccoef++) {
                    int flag, t, consume;
                    if (!_dctErr && _dctCount >= 2) {
                        uint32_t raw = _dctBits & 3u;
                        flag = (int)(raw & 1u);
                        t = (raw & 2u) ? -1 : 1;
                        consume = flag ? 1 : 2;
                        _dctBits >>= consume;
                        _dctCount -= consume;
                        _dctTotal += consume;
                    } else if (!_dctErr && _dctCount >= 0 &&
                               bs->bufferRemaining >= 4 && bs->buffer) {
                        uint32_t val;
                        memcpy(&val, bs->buffer, 4);
                        if (_dctCount == 0) {
                            uint32_t raw = val & 3u;
                            flag = (int)(raw & 1u);
                            t = (raw & 2u) ? -1 : 1;
                            consume = flag ? 1 : 2;
                            bs->buffer += 4;
                            bs->bufferRemaining -= 4;
                            _dctBits = val >> consume;
                            _dctCount = 32 - consume;
                            _dctTotal += consume;
                        } else {
                            uint32_t raw = (_dctBits & 1u) | ((val & 1u) << 1);
                            flag = (int)(raw & 1u);
                            t = (raw & 2u) ? -1 : 1;
                            _dctBits = flag ? (_dctBits >> 1) : (val >> 1);
                            _dctCount = flag ? 0 : 31;
                            if (!flag) {
                                bs->buffer += 4;
                                bs->bufferRemaining -= 4;
                            }
                            _dctTotal += flag ? 1 : 2;
                        }
                    } else {
                        if (DCT_BIT()) {  // NOLINT(bugprone-assignment-in-if-condition)
                            list[--list_start] = (uint8_t)((ccoef << 2) | 3);
                            continue;
                        }
                        t = 1 - (DCT_BIT() << 1);
                        block[scan[ccoef]] = t;
                        coef_idx[coef_count++] = ccoef;
                        continue;
                    }
                    list[list_start - 1] = (uint8_t)((ccoef << 2) | 3);
                    list_start -= flag;
                    {
                        int32_t* bp = &block[scan[ccoef]];
                        int32_t old = *bp;
                        *bp = flag ? old : t;
                    }
                    coef_idx[coef_count] = ccoef;
                    coef_count += flag ^ 1;
                }
            }
            break;
        case 1:
            list[list_pos] = (uint8_t)((ccoef << 2) | 2);
            {
                int i;
                for (i = 0; i < 3; i++) {
                    ccoef += 4;
                    list[list_end++] = (uint8_t)((ccoef << 2) | 2);
                }
            }
            break;
        case 3:
            {
                int t = 1 - (DCT_BIT() << 1);
                block[scan[ccoef]] = t;
                coef_idx[coef_count++] = ccoef;
                list[list_pos++] = 0;
            }
            break;
        }
    }

    *coef_countp = coef_count;
    *bits_io = _dctBits;
    *count_io = _dctCount;
    *total_io = _dctTotal;
    *err_io = _dctErr;
}

static int read_dct_coeffs(BINKVIDEODECODER* dec, BINKBITSTREAM* bs, int32_t block[64],
                            const uint8_t* scan, int* coef_count_,
                            int coef_idx[65], int q) {
    uint8_t listbuf[130];
    uint8_t* list = listbuf + 1;  /* index -1 is padded for the branchless flag path */
    int i, t, bits, ccoef, mode, sign, v;
    int list_start = 64, list_end = 64, list_pos;
    int coef_count = 0;
    int quant_idx;

    uint32_t _dctBits = bs->bits;
    int _dctCount = bs->bitCount, _dctTotal = bs->totalBitsRead, _dctErr = bs->error;
    uint32_t _dctW;
    int _dctOld;

    if (g_binkLog && bink_bs_bits_left(bs) < 4) {
        BINK_LOG( "  [dct-reason] bits_left<4 pos=%d (orig: continue)\n",
                bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }

    list[list_end++] = (uint8_t)((4  << 2) | 0);
    list[list_end++] = (uint8_t)((24 << 2) | 0);
    list[list_end++] = (uint8_t)((44 << 2) | 0);
    list[list_end++] = (uint8_t)((1  << 2) | 3);
    list[list_end++] = (uint8_t)((2  << 2) | 3);
    list[list_end++] = (uint8_t)((3  << 2) | 3);

    #define DCT_COEF_DECODE(raw, flag, tval) do { \
        uint32_t _r = (raw); \
        int _mag = (int)(((_r >> 1) & (uint32_t)valMask) | (uint32_t)oneBit); \
        int _sgn = -(int)((_r >> (bits + 1)) & 1u); \
        (flag) = (int)(_r & 1u); \
        (tval) = (_mag ^ _sgn) - _sgn; \
    } while (0)
    #define DCT_COEF_COMMIT(flag, tval, cidx) do { \
        list[list_start - 1] = (uint8_t)(((cidx) << 2) | 3); \
        list_start -= (flag); \
        { int32_t* _bp = &block[scan[cidx]]; int32_t _old = *_bp; \
          *_bp = (flag) ? _old : (tval); } \
        coef_idx[coef_count] = (cidx); \
        coef_count += (flag) ^ 1; \
    } while (0)
    #define DCT_LEAF_DECODE(raw, tval) do { \
        uint32_t _r = (raw); \
        int _mag = (int)((_r & (uint32_t)valMask) | (uint32_t)oneBit); \
        int _sgn = -(int)((_r >> bits) & 1u); \
        (tval) = (_mag ^ _sgn) - _sgn; \
    } while (0)

    bits = DCT_BITS(4) - 1;
    for (; bits > 0; bits--) {
        const int valMask = (1 << bits) - 1;
        const int oneBit = 1 << bits;
        const uint32_t coefMask = (1u << (bits + 2)) - 1u;
        const uint32_t leafMask = coefMask >> 1;
        list_pos = list_start;
        while (list_pos < list_end) {
            v = list[list_pos];
            if (!v || !DCT_BIT()) {  // NOLINT(bugprone-assignment-in-if-condition,bugprone-inc-dec-in-conditions)
                list_pos++;
                continue;
            }
            ccoef = v >> 2;
            mode  = v & 3;
            switch (mode) {  // NOLINT(bugprone-switch-missing-default-case) -- unhandled modes are no-ops
            case 0:
            case 2:
                if (mode == 2) {
                    list[list_pos++] = 0;
                } else {
                    list[list_pos] = (uint8_t)(((ccoef + 4) << 2) | 1);
                }
                {
                    // The flag bit, value bits and sign bit form one window in
                    // the accumulator (W = bits + 2). Decode and consume it
                    // branchlessly; if the window crosses the accumulator end,
                    // refill from one buffer word exactly like the reference
                    // reads; partial-buffer tails and errors use the old path.
                    const int W = bits + 2;
                    for (i = 0; i < 4; i++, ccoef++) {
                        int flag, consume;
                        if (!_dctErr && _dctCount >= W) {
                            uint32_t raw = _dctBits & coefMask;
                            DCT_COEF_DECODE(raw, flag, t);
                            consume = 1 + ((flag ^ 1) * (bits + 1));
                            _dctBits >>= consume;
                            _dctCount -= consume;
                            _dctTotal += consume;
                            DCT_COEF_COMMIT(flag, t, ccoef);
                            continue;
                        }
                        if (!_dctErr && _dctCount >= 0 && bs->bufferRemaining >= 4 && bs->buffer) {
                            uint32_t val;
                            memcpy(&val, bs->buffer, 4);
                            if (_dctCount == 0) {
                                uint32_t raw = val & coefMask;
                                DCT_COEF_DECODE(raw, flag, t);
                                consume = 1 + ((flag ^ 1) * (bits + 1));
                                bs->buffer += 4;
                                bs->bufferRemaining -= 4;
                                _dctBits = val >> consume;
                                _dctCount = 32 - consume;
                                _dctTotal += consume;
                            } else {
                                int c = _dctCount;
                                int need = W - c;
                                uint32_t raw = (_dctBits & ((1u << c) - 1u)) |
                                               ((val & ((1u << need) - 1u)) << c);
                                int adv;
                                DCT_COEF_DECODE(raw, flag, t);
                                _dctBits = flag ? (_dctBits >> 1) : (val >> need);
                                _dctCount = flag ? (c - 1) : (32 - need);
                                adv = flag ? 0 : 4;
                                bs->buffer += adv;
                                bs->bufferRemaining -= adv;
                                _dctTotal += flag ? 1 : W;
                            }
                            DCT_COEF_COMMIT(flag, t, ccoef);
                            continue;
                        }
                        if (DCT_BIT()) {  // NOLINT(bugprone-assignment-in-if-condition)
                            list[--list_start] = (uint8_t)((ccoef << 2) | 3);
                        } else {
                            if (!bits) {
                                t = 1 - (DCT_BIT() << 1);
                            } else {
                                t = DCT_BITS(bits) | 1 << bits;
                                sign = -DCT_BIT();
                                t = (t ^ sign) - sign;
                            }
                            block[scan[ccoef]] = t;
                            coef_idx[coef_count++] = ccoef;
                        }
                    }
                }
                break;
            case 1:
                list[list_pos] = (uint8_t)((ccoef << 2) | 2);
                for (i = 0; i < 3; i++) {
                    ccoef += 4;
                    list[list_end++] = (uint8_t)((ccoef << 2) | 2);
                }
                break;
            case 3:
                {
                    // Leaf value: bits magnitude bits plus the sign bit.
                    const int W = bits + 1;
                    if (!_dctErr && _dctCount >= W) {
                        uint32_t raw = _dctBits & leafMask;
                        DCT_LEAF_DECODE(raw, t);
                        _dctBits >>= W;
                        _dctCount -= W;
                        _dctTotal += W;
                    } else if (!_dctErr && _dctCount >= 0 && bs->bufferRemaining >= 4 && bs->buffer) {
                        int c = _dctCount;
                        int need = W - c;
                        uint32_t val, raw;
                        memcpy(&val, bs->buffer, 4);
                        raw = (c > 0 ? (_dctBits & ((1u << c) - 1u)) : 0) |
                              ((val & ((1u << need) - 1u)) << c);
                        DCT_LEAF_DECODE(raw, t);
                        bs->buffer += 4;
                        bs->bufferRemaining -= 4;
                        _dctBits = val >> need;
                        _dctCount = 32 - need;
                        _dctTotal += W;
                    } else {
                        if (!bits) {
                            t = 1 - (DCT_BIT() << 1);
                        } else {
                            t = DCT_BITS(bits) | 1 << bits;
                            sign = -DCT_BIT();
                            t = (t ^ sign) - sign;
                        }
                    }
                    block[scan[ccoef]] = t;
                    coef_idx[coef_count++] = ccoef;
                    list[list_pos++] = 0;
                }
                break;
            }
        }
    }
    if (bits == 0) {
        dct_decode_pass_zero(bs, block, scan, list, list_start, list_end,
                             coef_idx, &coef_count,
                             &_dctBits, &_dctCount, &_dctTotal, &_dctErr);
    }

    #undef DCT_COEF_DECODE
    #undef DCT_COEF_COMMIT
    #undef DCT_LEAF_DECODE

    if (q == -1) {
        quant_idx = DCT_BITS(4);
    } else {
        quant_idx = q;
    }

    DCT_SYNC();
    *coef_count_ = coef_count;
    return quant_idx;
}

#undef DCT_BIT
#undef DCT_BITS
#undef DCT_SYNC
#undef DCT_LOAD

// ============================================================================
// unquantize_dct_coeffs — unquantize 8x8 DCT block
// (matches FFmpeg's unquantize_dct_coeffs())
// ============================================================================

static BINK_NOINLINE void unquantize_dct_coeffs(int32_t block[64], const uint32_t quant[64],
                                   int coef_count, int coef_idx[64],
                                   const uint8_t* scan) {
    int i;
    block[0] = (int)((unsigned)block[0] * quant[0]) >> 11;
    for (i = 0; i < coef_count; i++) {
        int idx = coef_idx[i];
        block[scan[idx]] = (int)((unsigned)block[scan[idx]] * quant[idx]) >> 11;
    }
}

// ============================================================================
// Bink IDCT — exact port of FFmpeg binkdsp.c
// ============================================================================

#define BINK_A1  2896
#define BINK_A2  2217
#define BINK_A3  3784
#define BINK_A4 (-5352)
#define BINK_MUL(X,Y) ((int)((unsigned)(X) * (Y)) >> 11)

static void bink_idct_transform(int *dest, int s0, int s1, int s2, int s3,
    int s4, int s5, int s6, int s7, int d0, int d1, int d2, int d3,
    int d4, int d5, int d6, int d7, const int *src)
{
    const int a0 = src[s0] + src[s4];
    const int a1 = src[s0] - src[s4];
    const int a2 = src[s2] + src[s6];
    const int a3 = BINK_MUL(BINK_A1, src[s2] - src[s6]);
    const int a4 = src[s5] + src[s3];
    const int a5 = src[s5] - src[s3];
    const int a6 = src[s1] + src[s7];
    const int a7 = src[s1] - src[s7];
    const int b0 = a4 + a6;
    const int b1 = BINK_MUL(BINK_A3, a5 + a7);
    const int b2 = BINK_MUL(BINK_A4, a5) - b0 + b1;
    const int b3 = BINK_MUL(BINK_A1, a6 - a4) - b2;
    const int b4 = BINK_MUL(BINK_A2, a7) + b3 - b1;
    dest[d0] = a0 + a2 + b0;
    dest[d1] = a1 + a3 - a2 + b2;
    dest[d2] = a1 - a3 + a2 + b3;
    dest[d3] = a0 - a2 - b4;
    dest[d4] = a0 - a2 + b4;
    dest[d5] = a1 - a3 + a2 - b3;
    dest[d6] = a1 + a3 - a2 - b2;
    dest[d7] = a0 + a2 - b0;
}

static void bink_idct_col(int *dest, const int32_t *src)
{
    if ((src[8]|src[16]|src[24]|src[32]|src[40]|src[48]|src[56]) == 0) {
        dest[0] = dest[8] = dest[16] = dest[24] =
        dest[32] = dest[40] = dest[48] = dest[56] = src[0];
    } else {
        bink_idct_transform(dest, 0,8,16,24,32,40,48,56, 0,8,16,24,32,40,48,56, src);
    }
}

void bink_idct_put_scalar(uint8_t* dst, int stride, int32_t block[64])
{
    int i, temp[64];

    for (i = 0; i < 8; i++)
        bink_idct_col(&temp[i], &block[i]);

    for (i = 0; i < 8; i++) {
        int row[8];
        int j;
        bink_idct_transform(row, 0,1,2,3,4,5,6,7, 0,1,2,3,4,5,6,7, &temp[8*i]);
        for (j = 0; j < 8; j++) {
            dst[i * stride + j] = (uint8_t)((row[j] + 0x7F) >> 8);
        }
    }
}

BINK_NOINLINE void bink_idct_add_scalar(uint8_t* dst, int stride, int32_t block[64])
{
    int i, j, temp[64];

    for (i = 0; i < 8; i++)
        bink_idct_col(&temp[i], &block[i]);

    for (i = 0; i < 8; i++, dst += stride, block += 8) {
        int row[8];
        bink_idct_transform(row, 0,1,2,3,4,5,6,7, 0,1,2,3,4,5,6,7, &temp[8*i]);
        for (j = 0; j < 8; j++) {
            dst[j] += (uint8_t)((row[j] + 0x7F) >> 8);
        }
    }
}

#if defined(_M_IX86) || defined(_M_X64)

#include <emmintrin.h>
#include <smmintrin.h>
#include <immintrin.h>
#include <intrin.h>

static int g_idct_sse2 = -1;
static int g_idct_sse41 = -1;
static int g_idct_avx2 = -1;

static BINK_NOINLINE int bink_idct_detect_sse2(void)
{
    int info[4];
    if (!bink_simd_allows(1)) {              /* ini simd= cap */
        g_idct_sse41 = 0;
        return 0;
    }
    if (getenv("BINK_NO_SSE41") != NULL) {
        g_idct_sse41 = 0;
        __cpuid(info, 1);
        return (info[3] & (1 << 26)) != 0;
    }
    __cpuid(info, 1);
    if ((info[3] & (1 << 26)) == 0) {
        g_idct_sse41 = 0;
        return 0;
    }
    g_idct_sse41 = bink_simd_allows(2) && (info[2] & (1 << 19)) != 0;
    return 1;
}

static BINK_NOINLINE int bink_idct_detect_avx2(void) {
    int info[4];
    if (getenv("BINK_NO_AVX2") != NULL) return 0;
    if (!bink_simd_allows(3)) return 0;      /* ini simd= cap */
    __cpuid(info, 1);
    if (!(info[2] & (1 << 27))) return 0;     /* OSXSAVE: xgetbv safe */
    if (!(info[2] & (1 << 28))) return 0;     /* AVX */
    if ((_xgetbv(0) & 0x6) != 0x6) return 0;  /* OS saves XMM+YMM state */
    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0;         /* AVX2 */
}

int bink_idct_have_avx2(void) {
    if (g_idct_avx2 < 0) g_idct_avx2 = bink_idct_detect_avx2();
    return g_idct_avx2;
}

/* SSE4.1 pmulld path: low32(x*k) is identical for signed/unsigned
   multiply, so the result (low32 >>s 11) is byte-equivalent to the
   SSE2 mul_epu32 dance below. */
static __m128i bink_mm_mul(__m128i x, int k)
{
    __m128i kk = _mm_set1_epi32(k);
    if (g_idct_sse41 > 0)
        return _mm_srai_epi32(_mm_mullo_epi32(x, kk), 11);
    __m128i lo = _mm_mul_epu32(x, kk);
    __m128i hi = _mm_mul_epu32(_mm_srli_si128(x, 4), _mm_srli_si128(kk, 4));
    return _mm_srai_epi32(
        _mm_unpacklo_epi32(_mm_shuffle_epi32(lo, _MM_SHUFFLE(0,0,2,0)),
                           _mm_shuffle_epi32(hi, _MM_SHUFFLE(0,0,2,0))), 11);
}

static void bink_idct_xf(__m128i *d, const __m128i *s)
{
    __m128i a0 = _mm_add_epi32(s[0], s[4]);
    __m128i a1 = _mm_sub_epi32(s[0], s[4]);
    __m128i a2 = _mm_add_epi32(s[2], s[6]);
    __m128i a3 = bink_mm_mul(_mm_sub_epi32(s[2], s[6]), BINK_A1);
    __m128i a4 = _mm_add_epi32(s[5], s[3]);
    __m128i a5 = _mm_sub_epi32(s[5], s[3]);
    __m128i a6 = _mm_add_epi32(s[1], s[7]);
    __m128i a7 = _mm_sub_epi32(s[1], s[7]);
    __m128i b0 = _mm_add_epi32(a4, a6);
    __m128i b1 = bink_mm_mul(_mm_add_epi32(a5, a7), BINK_A3);
    __m128i m4 = bink_mm_mul(a5, BINK_A4);
    __m128i m1a = bink_mm_mul(_mm_sub_epi32(a6, a4), BINK_A1);
    __m128i m2 = bink_mm_mul(a7, BINK_A2);
    __m128i b2 = _mm_sub_epi32(_mm_add_epi32(m4, b1), b0);
    __m128i b3 = _mm_sub_epi32(m1a, b2);
    __m128i b4 = _mm_add_epi32(_mm_sub_epi32(m2, b1), b3);
    d[0] = _mm_add_epi32(_mm_add_epi32(a0, a2), b0);
    d[1] = _mm_sub_epi32(_mm_add_epi32(_mm_add_epi32(a1, a3), b2), a2);
    d[2] = _mm_sub_epi32(_mm_add_epi32(_mm_add_epi32(a1, b3), a2), a3);
    d[3] = _mm_sub_epi32(_mm_sub_epi32(a0, a2), b4);
    d[4] = _mm_add_epi32(_mm_sub_epi32(a0, a2), b4);
    d[5] = _mm_sub_epi32(_mm_sub_epi32(_mm_add_epi32(a1, a2), a3), b3);
    d[6] = _mm_sub_epi32(_mm_sub_epi32(_mm_add_epi32(a1, a3), a2), b2);
    d[7] = _mm_sub_epi32(_mm_add_epi32(a0, a2), b0);
}

static void bink_idct_t4(__m128i *x0, __m128i *x1, __m128i *x2, __m128i *x3)
{
    __m128i t0 = _mm_unpacklo_epi32(*x0, *x1);
    __m128i t1 = _mm_unpacklo_epi32(*x2, *x3);
    __m128i t2 = _mm_unpackhi_epi32(*x0, *x1);
    __m128i t3 = _mm_unpackhi_epi32(*x2, *x3);
    *x0 = _mm_unpacklo_epi64(t0, t1);
    *x1 = _mm_unpackhi_epi64(t0, t1);
    *x2 = _mm_unpacklo_epi64(t2, t3);
    *x3 = _mm_unpackhi_epi64(t2, t3);
}

static void bink_idct_col_sse2(int *temp, const int32_t *block, int c0)
{
    __m128i s[8], d[8];
    __m128i acc, zero;
    int k;

    for (k = 0; k < 8; k++)
        s[k] = _mm_loadu_si128((const __m128i *)(block + k * 8 + c0));

    acc = s[1];
    acc = _mm_or_si128(acc, s[2]);
    acc = _mm_or_si128(acc, s[3]);
    acc = _mm_or_si128(acc, s[4]);
    acc = _mm_or_si128(acc, s[5]);
    acc = _mm_or_si128(acc, s[6]);
    acc = _mm_or_si128(acc, s[7]);
    zero = _mm_setzero_si128();
    if (_mm_movemask_epi8(_mm_cmpeq_epi32(acc, zero)) == 0xFFFF) {
        for (k = 0; k < 8; k++)
            d[k] = s[0];
    } else {
        bink_idct_xf(d, s);
    }

    for (k = 0; k < 8; k++)
        _mm_storeu_si128((__m128i *)(temp + k * 8 + c0), d[k]);
}

static void bink_idct_rows_sse2(uint8_t *dst, int stride, const int temp[64],
                                int r0, int do_add)
{
    __m128i l[4], h[4], o[8];
    __m128i c127 = _mm_set1_epi32(0x7F);
    __m128i cff = _mm_set1_epi32(0xFF);
    int j;

    for (j = 0; j < 4; j++) {
        l[j] = _mm_loadu_si128((const __m128i *)(temp + (r0 + j) * 8));
        h[j] = _mm_loadu_si128((const __m128i *)(temp + (r0 + j) * 8 + 4));
    }
    bink_idct_t4(&l[0], &l[1], &l[2], &l[3]);
    bink_idct_t4(&h[0], &h[1], &h[2], &h[3]);
    o[0] = l[0]; o[1] = l[1]; o[2] = l[2]; o[3] = l[3];
    o[4] = h[0]; o[5] = h[1]; o[6] = h[2]; o[7] = h[3];
    bink_idct_xf(o, o);
    bink_idct_t4(&o[0], &o[1], &o[2], &o[3]);
    bink_idct_t4(&o[4], &o[5], &o[6], &o[7]);

    for (j = 0; j < 4; j++) {
        __m128i va = _mm_and_si128(_mm_srai_epi32(_mm_add_epi32(o[j], c127), 8), cff);
        __m128i vb = _mm_and_si128(_mm_srai_epi32(_mm_add_epi32(o[j + 4], c127), 8), cff);
        __m128i ww = _mm_packs_epi32(va, vb);
        if (do_add) {
            __m128i dw = _mm_unpacklo_epi8(
                _mm_loadl_epi64((const __m128i *)(dst + (r0 + j) * stride)),
                _mm_setzero_si128());
            ww = _mm_and_si128(_mm_add_epi16(dw, ww), _mm_set1_epi16(0xFF));
        }
        {
            __m128i bb = _mm_packus_epi16(ww, _mm_srli_si128(ww, 8));
            _mm_storel_epi64((__m128i *)(dst + (r0 + j) * stride), bb);
        }
    }
}

void bink_idct_put_sse2(uint8_t *dst, int stride, int32_t block[64])
{
    int temp[64];

    bink_idct_col_sse2(temp, block, 0);
    bink_idct_col_sse2(temp, block, 4);
    bink_idct_rows_sse2(dst, stride, temp, 0, 0);
    bink_idct_rows_sse2(dst, stride, temp, 4, 0);
}

void bink_idct_add_sse2(uint8_t *dst, int stride, int32_t block[64])
{
    int temp[64];

    bink_idct_col_sse2(temp, block, 0);
    bink_idct_col_sse2(temp, block, 4);
    bink_idct_rows_sse2(dst, stride, temp, 0, 1);
    bink_idct_rows_sse2(dst, stride, temp, 4, 1);
}

/* AVX2 port: 256-bit lanes mirror the SSE2 structure — the low lane carries
 * the rows0-3 / cols0-3 group, the high lane rows4-7 / cols4-7, so each
 * vector instruction replaces exactly two SSE2 ones. vpmulld replaces the
 * mul_epu32 dance (low32 is identical, byte-exact). */

static __m256i bink_mm_mul_avx2(__m256i x, int k)
{
    return _mm256_srai_epi32(_mm256_mullo_epi32(x, _mm256_set1_epi32(k)), 11);
}

static void bink_idct_xf_avx2(__m256i *d, const __m256i *s)
{
    __m256i a0 = _mm256_add_epi32(s[0], s[4]);
    __m256i a1 = _mm256_sub_epi32(s[0], s[4]);
    __m256i a2 = _mm256_add_epi32(s[2], s[6]);
    __m256i a3 = bink_mm_mul_avx2(_mm256_sub_epi32(s[2], s[6]), BINK_A1);
    __m256i a4 = _mm256_add_epi32(s[5], s[3]);
    __m256i a5 = _mm256_sub_epi32(s[5], s[3]);
    __m256i a6 = _mm256_add_epi32(s[1], s[7]);
    __m256i a7 = _mm256_sub_epi32(s[1], s[7]);
    __m256i b0 = _mm256_add_epi32(a4, a6);
    __m256i b1 = bink_mm_mul_avx2(_mm256_add_epi32(a5, a7), BINK_A3);
    __m256i m4 = bink_mm_mul_avx2(a5, BINK_A4);
    __m256i m1a = bink_mm_mul_avx2(_mm256_sub_epi32(a6, a4), BINK_A1);
    __m256i m2 = bink_mm_mul_avx2(a7, BINK_A2);
    __m256i b2 = _mm256_sub_epi32(_mm256_add_epi32(m4, b1), b0);
    __m256i b3 = _mm256_sub_epi32(m1a, b2);
    __m256i b4 = _mm256_add_epi32(_mm256_sub_epi32(m2, b1), b3);
    d[0] = _mm256_add_epi32(_mm256_add_epi32(a0, a2), b0);
    d[1] = _mm256_sub_epi32(_mm256_add_epi32(_mm256_add_epi32(a1, a3), b2), a2);
    d[2] = _mm256_sub_epi32(_mm256_add_epi32(_mm256_add_epi32(a1, b3), a2), a3);
    d[3] = _mm256_sub_epi32(_mm256_sub_epi32(a0, a2), b4);
    d[4] = _mm256_add_epi32(_mm256_sub_epi32(a0, a2), b4);
    d[5] = _mm256_sub_epi32(_mm256_sub_epi32(_mm256_add_epi32(a1, a2), a3), b3);
    d[6] = _mm256_sub_epi32(_mm256_sub_epi32(_mm256_add_epi32(a1, a3), a2), b2);
    d[7] = _mm256_sub_epi32(_mm256_add_epi32(a0, a2), b0);
}

static void bink_idct_t4_avx2(__m256i *x0, __m256i *x1, __m256i *x2, __m256i *x3)
{
    __m256i t0 = _mm256_unpacklo_epi32(*x0, *x1);
    __m256i t1 = _mm256_unpacklo_epi32(*x2, *x3);
    __m256i t2 = _mm256_unpackhi_epi32(*x0, *x1);
    __m256i t3 = _mm256_unpackhi_epi32(*x2, *x3);
    *x0 = _mm256_unpacklo_epi64(t0, t1);
    *x1 = _mm256_unpackhi_epi64(t0, t1);
    *x2 = _mm256_unpacklo_epi64(t2, t3);
    *x3 = _mm256_unpackhi_epi64(t2, t3);
}

static __forceinline void bink_idct_col_avx2(int *temp, const int32_t *block)
{
    __m256i s[8], d[8];
    __m256i acc;
    int k;

    for (k = 0; k < 8; k++)
        s[k] = _mm256_loadu_si256((const __m256i *)(block + k * 8));

    acc = s[1];
    acc = _mm256_or_si256(acc, s[2]);
    acc = _mm256_or_si256(acc, s[3]);
    acc = _mm256_or_si256(acc, s[4]);
    acc = _mm256_or_si256(acc, s[5]);
    acc = _mm256_or_si256(acc, s[6]);
    acc = _mm256_or_si256(acc, s[7]);
    /* xf of a zero-AC column equals the broadcast, so one all-lanes check
       is byte-equivalent to the SSE2 per-half checks.  testz(acc,acc) is
       the same predicate as cmpeq-with-zero == all-ones. */
    if (_mm256_testz_si256(acc, acc)) {
        for (k = 0; k < 8; k++)
            d[k] = s[0];
    } else {
        bink_idct_xf_avx2(d, s);
    }

    for (k = 0; k < 8; k++)
        _mm256_storeu_si256((__m256i *)(temp + k * 8), d[k]);
}

static __forceinline void bink_idct_rows_avx2(uint8_t *dst, int stride, const int temp[64],
                                      int do_add)
{
    __m256i R[8], x[4], y[4], o[8];
    __m256i c127 = _mm256_set1_epi32(0x7F);
    __m256i cff32 = _mm256_set1_epi32(0xFF);
    __m256i cff16 = _mm256_set1_epi16(0xFF);
    __m128i z16 = _mm_setzero_si128();
    int j;

    for (j = 0; j < 8; j++)
        R[j] = _mm256_loadu_si256((const __m256i *)(temp + j * 8));

    for (j = 0; j < 4; j++) {
        x[j] = _mm256_permute2x128_si256(R[j], R[j + 4], 0x20);
        y[j] = _mm256_permute2x128_si256(R[j], R[j + 4], 0x31);
    }
    bink_idct_t4_avx2(&x[0], &x[1], &x[2], &x[3]);
    bink_idct_t4_avx2(&y[0], &y[1], &y[2], &y[3]);
    for (j = 0; j < 4; j++) {
        o[j] = x[j];
        o[j + 4] = y[j];
    }

    bink_idct_xf_avx2(o, o);
    bink_idct_t4_avx2(&o[0], &o[1], &o[2], &o[3]);
    bink_idct_t4_avx2(&o[4], &o[5], &o[6], &o[7]);

    for (j = 0; j < 4; j++) {
        __m256i va = _mm256_and_si256(
            _mm256_srai_epi32(_mm256_add_epi32(o[j], c127), 8), cff32);
        __m256i vb = _mm256_and_si256(
            _mm256_srai_epi32(_mm256_add_epi32(o[j + 4], c127), 8), cff32);
        __m256i ww = _mm256_packs_epi32(va, vb);
        if (do_add) {
            __m128i d0 = _mm_loadl_epi64((const __m128i *)(dst + j * stride));
            __m128i d1 = _mm_loadl_epi64((const __m128i *)(dst + (j + 4) * stride));
            __m256i dw = _mm256_inserti128_si256(
                _mm256_castsi128_si256(_mm_unpacklo_epi8(d0, z16)),
                _mm_unpacklo_epi8(d1, z16), 1);
            ww = _mm256_and_si256(_mm256_add_epi16(dw, ww), cff16);
        }
        {
            __m256i bb = _mm256_packus_epi16(ww, ww);
            _mm_storel_epi64((__m128i *)(dst + j * stride),
                             _mm256_castsi256_si128(bb));
            _mm_storel_epi64((__m128i *)(dst + (j + 4) * stride),
                             _mm256_extracti128_si256(bb, 1));
        }
    }
}

void bink_idct_put_avx2(uint8_t *dst, int stride, int32_t block[64])
{
    int temp[64];

    bink_idct_col_avx2(temp, block);
    bink_idct_rows_avx2(dst, stride, temp, 0);
}

void bink_idct_add_avx2(uint8_t *dst, int stride, int32_t block[64])
{
    int temp[64];

    bink_idct_col_avx2(temp, block);
    bink_idct_rows_avx2(dst, stride, temp, 1);
}

#endif

static void bink_idct_put(uint8_t* dst, int stride, int32_t block[64])
{
#if defined(_M_IX86) || defined(_M_X64)
    if (g_idct_sse2 < 0) g_idct_sse2 = bink_idct_detect_sse2();
    if (g_idct_sse2) {
        if (g_idct_avx2 < 0) g_idct_avx2 = bink_idct_detect_avx2();
        if (g_idct_avx2) {
            bink_idct_put_avx2(dst, stride, block);
            return;
        }
        bink_idct_put_sse2(dst, stride, block);
        return;
    }
#endif
    bink_idct_put_scalar(dst, stride, block);
}

static BINK_NOINLINE void bink_idct_add(uint8_t* dst, int stride, int32_t block[64])
{
#if defined(_M_IX86) || defined(_M_X64)
    if (g_idct_sse2 < 0) g_idct_sse2 = bink_idct_detect_sse2();
    if (g_idct_sse2) {
        if (g_idct_avx2 < 0) g_idct_avx2 = bink_idct_detect_avx2();
        if (g_idct_avx2) {
            bink_idct_add_avx2(dst, stride, block);
            return;
        }
        bink_idct_add_sse2(dst, stride, block);
        return;
    }
#endif
    bink_idct_add_scalar(dst, stride, block);
}

// ============================================================================
// read_residue — read residue block for RESIDUE block type
// (matches orig sub_1002A010: mask stored in a *signed char* v63,
//  so for initial bits==7 the shifts are arithmetic: 0x80,0xC0,0xE0,...)
// ============================================================================

#define RES_SYNC() (bs->bits = _rBits, bs->bitCount = _rCount, \
                    bs->totalBitsRead = _rTotal, bs->error = _rErr)
#define RES_LOAD() (_rBits = bs->bits, _rCount = bs->bitCount, \
                    _rTotal = bs->totalBitsRead, _rErr = bs->error)
#define RES_BIT() (_rErr ? 0 : (_rCount > 0 ? \
    (_rOld = (int)(_rBits & 1), _rBits >>= 1, _rCount--, _rTotal++, _rOld) : \
    (RES_SYNC(), _rOld = bink_bs_read_bit_fast(bs), RES_LOAD(), _rOld)))
#define RES_BITS(n) (_rErr || (n) <= 0 ? 0 : \
    (_rCount >= (n) ? \
     (_rW = _rBits & ((1u << (n)) - 1), _rBits >>= (n), _rCount -= (n), \
      _rTotal += (n), _rW) : \
     (RES_SYNC(), _rW = bink_bs_read_bits_fast(bs, (n)), RES_LOAD(), _rW)))

static int read_residue(BINKBITSTREAM* bs, int16_t block[64], int masks_count) {
    uint32_t _rBits = bs->bits;
    int _rCount = bs->bitCount, _rTotal = bs->totalBitsRead, _rErr = bs->error;
    uint32_t _rW;
    int _rOld;

    int coef_list[512];
    int mode_list[512];
    int i, sign, ccoef, mode;
    int list_start = 64, list_end = 64, list_pos;
    int nz_coeff[512];
    int nz_coeff_count = 0;
    int bits, round;
    int8_t v63;

    coef_list[list_end] =  4; mode_list[list_end] = 0; list_end++;
    coef_list[list_end] = 24; mode_list[list_end] = 0; list_end++;
    coef_list[list_end] = 44; mode_list[list_end] = 0; list_end++;
    coef_list[list_end] =  0; mode_list[list_end] = 2; list_end++;

    bits = RES_BITS(3);
    v63 = (int8_t)(1 << bits);
    for (round = 0; round <= bits; round++, v63 = (int8_t)((v63 >> 1) | (v63 & 0x80 ? 0x80 : 0))) {
        for (i = 0; i < nz_coeff_count; i++) {
            if (!RES_BIT()) {  // NOLINT(bugprone-assignment-in-if-condition)
                continue;
            }
            if ((int8_t)block[nz_coeff[i]] < 0)
                block[nz_coeff[i]] = (int8_t)(block[nz_coeff[i]] - v63);  // NOLINT(bugprone-signed-char-misuse) -- deliberate signed 8-bit truncation
            else
                block[nz_coeff[i]] = (int8_t)(block[nz_coeff[i]] + v63);  // NOLINT(bugprone-signed-char-misuse) -- deliberate signed 8-bit truncation
            masks_count--;
            if (masks_count < 0) {
                RES_SYNC();
                return 0;
            }
        }
        list_pos = list_start;
        while (list_pos < list_end) {
            if (!(coef_list[list_pos] | mode_list[list_pos]) || !RES_BIT()) {  // NOLINT(bugprone-assignment-in-if-condition,bugprone-inc-dec-in-conditions)
                list_pos++;
                continue;
            }
            ccoef = coef_list[list_pos];
            mode  = mode_list[list_pos];
            switch (mode) {  // NOLINT(bugprone-switch-missing-default-case) -- unhandled modes are no-ops
            case 0:
                coef_list[list_pos] = ccoef + 4;
                mode_list[list_pos] = 1;
                /* fall through */
            case 2:
                if (mode == 2) {
                    coef_list[list_pos]   = 0;
                    mode_list[list_pos++] = 0;
                }
                for (i = 0; i < 4; i++, ccoef++) {
                    if (RES_BIT()) {  // NOLINT(bugprone-assignment-in-if-condition)
                        if (list_start > 0) {
                            coef_list[--list_start] = ccoef;
                            mode_list[  list_start] = 3;
                        }
                    } else {
                        if (nz_coeff_count < 512) {
                        nz_coeff[nz_coeff_count] = bink_scan[ccoef];
                        nz_coeff_count++;
                        }
                        sign = -RES_BIT();
                        block[bink_scan[ccoef]] = (int8_t)((v63 ^ sign) - sign);  // NOLINT(bugprone-signed-char-misuse) -- deliberate signed 8-bit truncation
                        masks_count--;
                        if (masks_count < 0) {
                            RES_SYNC();
                            return 0;
                        }
                    }
                }
                break;
            case 1:
                mode_list[list_pos] = 2;
                for (i = 0; i < 3; i++) {
                    ccoef += 4;
                    if (list_end < 512) {
                        coef_list[list_end]   = ccoef;
                        mode_list[list_end++] = 2;
                    }
                }
                break;
            case 3:
                if (nz_coeff_count < 512) {
                nz_coeff[nz_coeff_count] = bink_scan[ccoef];
                nz_coeff_count++;
                }
                sign = -RES_BIT();
                block[bink_scan[ccoef]] = (int8_t)((v63 ^ sign) - sign);  // NOLINT(bugprone-signed-char-misuse) -- deliberate signed 8-bit truncation
                coef_list[list_pos]   = 0;
                mode_list[list_pos++] = 0;
                masks_count--;
                if (masks_count < 0) {
                    RES_SYNC();
                    return 0;
                }
                break;
            }
        }
    }
    RES_SYNC();
    return 0;
}

#undef RES_BIT
#undef RES_BITS
#undef RES_SYNC
#undef RES_LOAD

// ============================================================================
// decode_sub_block — decode sub-block for SCALED block type
// (matches FFmpeg's SCALED_BLOCK handling in bink_decode_plane)
// ============================================================================

static int decode_sub_block(BINKVIDEODECODER* dec, BINKBITSTREAM* bs,
                             uint8_t* ublock, uint8_t* dst, int stride) {
    int blk = get_value(dec, BINK_SRC_SUB_BLOCK_TYPES);
    int i, j, v, col[2];
    const uint8_t* scan;
    int16_t block[64];
    int32_t dctblock[64];
    int coef_count, coef_idx[65], quant_idx;

    memset(block, 0, sizeof(block));
    memset(dctblock, 0, sizeof(dctblock));

    switch (blk) {
    case BINK_RUN:
    if (g_binkLog && bink_bs_bits_left(bs) < 4) {
        BINK_LOG( "  [subrun-reason] bits_left<4 pos=%d (orig: continue)\n",
                bink_bs_bits_read(bs));
        BINK_FFLUSH();
    }
        scan = bink_patterns[bs_getbits(bs, 4)];
        i = 0;
        do {
            int run = get_value(dec, BINK_SRC_RUN) + 1;
            i += run;
            if (i > 64) return -1;
            if (bs_getbit(bs)) {
                v = get_value(dec, BINK_SRC_COLORS);
                for (j = 0; j < run; j++)
                    ublock[*scan++] = (uint8_t)v;
            } else {
                for (j = 0; j < run; j++)
                    ublock[*scan++] = get_value(dec, BINK_SRC_COLORS);
            }
        } while (i < 63);
        if (i == 63)
            ublock[*scan++] = get_value(dec, BINK_SRC_COLORS);
        break;
    case BINK_INTRA:
        memset(dctblock, 0, sizeof(dctblock));
        dctblock[0] = get_value(dec, BINK_SRC_INTRA_DC);
        if ((quant_idx = read_dct_coeffs(dec, bs, dctblock, bink_scan, &coef_count, coef_idx, -1)) < 0)  // NOLINT(bugprone-assignment-in-if-condition)
            return quant_idx;
        unquantize_dct_coeffs(dctblock, intra_quant[quant_idx], coef_count, coef_idx, bink_scan);
        bink_idct_put(ublock, 8, dctblock);
        break;
    case BINK_FILL:
        v = get_value(dec, BINK_SRC_COLORS);
        memset(ublock, v, 64);
        break;
    case BINK_PATTERN:
        for (i = 0; i < 2; i++)
            col[i] = get_value(dec, BINK_SRC_COLORS);
        for (j = 0; j < 8; j++) {
            v = get_value(dec, BINK_SRC_PATTERN);
            for (i = 0; i < 8; i++, v >>= 1)
                ublock[i + j * 8] = (uint8_t)(col[v & 1]);
        }
        break;
    case BINK_RAW:
        for (j = 0; j < 8; j++)
            for (i = 0; i < 8; i++)
                ublock[i + j * 8] = get_value(dec, BINK_SRC_COLORS);
        break;
    default:
        return 0;
    }

    // Scale 8x8 sub-block to 16x16 destination
    // Copy ublock to dst with stride scaling
    if (blk != BINK_FILL) {
        for (j = 0; j < 8; j++) {
            for (i = 0; i < 8; i++) {
                int val = ublock[j * 8 + i];
                dst[j * 2 * stride + i * 2]     = (uint8_t)val;
                dst[j * 2 * stride + i * 2 + 1] = (uint8_t)val;
                dst[(j * 2 + 1) * stride + i * 2]     = (uint8_t)val;
                dst[(j * 2 + 1) * stride + i * 2 + 1] = (uint8_t)val;
            }
        }
    }
    return 0;
}

// ============================================================================
// scale_block — scale 8x8 block to 16x16 destination
// (simplified version of FFmpeg's binkdsp.scale_block)
// ============================================================================

static __forceinline void fill_8x8(uint8_t* dst, int stride, uint8_t v) {
#if defined(_M_IX86) || defined(_M_X64)
    __m128i fv = _mm_set1_epi8((char)v);
    int i;
    for (i = 0; i < 8; i++)
        _mm_storel_epi64((__m128i*)(dst + i * stride), fv);
#else
    int i;
    for (i = 0; i < 8; i++)
        memset(dst + i * stride, v, 8);
#endif
}

static __forceinline void fill_16x16(uint8_t* dst, int stride, uint8_t v) {
#if defined(_M_IX86) || defined(_M_X64)
    __m128i fv = _mm_set1_epi8((char)v);
    int i;
    for (i = 0; i < 16; i++)
        _mm_storeu_si128((__m128i*)(dst + i * stride), fv);
#else
    int i;
    for (i = 0; i < 16; i++)
        memset(dst + i * stride, v, 16);
#endif
}

static BINK_NOINLINE void scale_block(const uint8_t* ublock, uint8_t* dst, int stride) {
    int j;
#if defined(_M_IX86) || defined(_M_X64)
    for (j = 0; j < 8; j++) {
        __m128i q = _mm_loadl_epi64((const __m128i*)(ublock + j * 8));
        __m128i d = _mm_unpacklo_epi8(q, q);
        _mm_storeu_si128((__m128i*)(dst + (j * 2) * stride), d);
        _mm_storeu_si128((__m128i*)(dst + (j * 2 + 1) * stride), d);
    }
#else
    int i;
    for (j = 0; j < 8; j++) {
        for (i = 0; i < 8; i++) {
            int val = ublock[j * 8 + i];
            dst[j * 2 * stride + i * 2]     = (uint8_t)val;
            dst[j * 2 * stride + i * 2 + 1] = (uint8_t)val;
            dst[(j * 2 + 1) * stride + i * 2]     = (uint8_t)val;
            dst[(j * 2 + 1) * stride + i * 2 + 1] = (uint8_t)val;
        }
    }
#endif
}

// ============================================================================
// copy_block8 — copy an 8x8 block across `stride` rows.
// SSE2 movq pairs cut the instruction count vs the4x-movd memcpy(8) sequence
// on x86-32 (profile: skip=2.5M calls, motion=840k, residue/inter more).
// Byte-identical output; scalar fallback when SSE2 is unavailable (shares
// the idct detector — same ISA tier). The flag check is a perfectly
// predictable branch in the hot loop.
// ============================================================================

static int g_copy_sse2 = -1;

static void copy_block8_init(void) {
    g_copy_sse2 = (getenv("BINK_NO_COPY_SSE2") != NULL || !bink_simd_allows(1)) ? 0
                 : (g_idct_sse2 < 0 ? bink_idct_detect_sse2() : g_idct_sse2);
}

static __forceinline void copy_block8(uint8_t* dst, const uint8_t* src, int stride) {
    int i;
    if (g_copy_sse2 < 0)
        copy_block8_init();
    if (g_copy_sse2) {
        _mm_storel_epi64((__m128i*)dst,                _mm_loadl_epi64((const __m128i*)src));
        _mm_storel_epi64((__m128i*)(dst + stride),     _mm_loadl_epi64((const __m128i*)(src + stride)));
        _mm_storel_epi64((__m128i*)(dst + stride * 2), _mm_loadl_epi64((const __m128i*)(src + stride * 2)));
        _mm_storel_epi64((__m128i*)(dst + stride * 3), _mm_loadl_epi64((const __m128i*)(src + stride * 3)));
        _mm_storel_epi64((__m128i*)(dst + stride * 4), _mm_loadl_epi64((const __m128i*)(src + stride * 4)));
        _mm_storel_epi64((__m128i*)(dst + stride * 5), _mm_loadl_epi64((const __m128i*)(src + stride * 5)));
        _mm_storel_epi64((__m128i*)(dst + stride * 6), _mm_loadl_epi64((const __m128i*)(src + stride * 6)));
        _mm_storel_epi64((__m128i*)(dst + stride * 7), _mm_loadl_epi64((const __m128i*)(src + stride * 7)));
    } else {
        for (i = 0; i < 8; i++)
            memcpy(dst + i * stride, src + i * stride, 8);
    }
}

// copy_skip_run — copy `blocks` consecutive 8x8 SKIP blocks (blocks*8 px wide).
// SKIP is about 90% of copy_block8 calls and runs along a block row. One wide
// memcpy per row is faster than one 8-byte copy per block; bytes are identical.
// A full-width run has contiguous rows, so one memcpy covers all 8 rows.
static __forceinline void copy_skip_run(uint8_t* dst, const uint8_t* src, int stride, int blocks) {
    int row, width = blocks * 8;
    if (width == stride) {
        memcpy(dst, src, (size_t)stride * 8);
        return;
    }
    for (row = 0; row < 8; row++)
        memcpy(dst + row * stride, src + row * stride, (size_t)width);
}

// scan_skip_run — scan a long SKIP run (>= 9 blocks; the caller checked the
// next 8 block-type bytes) and advance the bundle cursor. Kept out of line to
// keep the decode loop's register use low.
static BINK_NOINLINE int scan_skip_run(BinkBundle* bt, int bx, int bw) {
    const uint8_t* p = bt->cur_ptr;
    const uint8_t* end = bt->cur_dec < bt->data_end ? bt->cur_dec : bt->data_end;
    int maxrun = bw - bx;
    int avail = (int)(end - p);
    int run = 1;
    if (maxrun > avail)
        maxrun = avail;
    /* Scan 8 bytes at a time while every byte is BINK_SKIP (0); BINK_SKIP is
       zero, so any nonzero word ends the run. The byte tail finds the exact
       end inside the last partial word. */
    while (run + 8 <= maxrun) {
        uint64_t w;
        memcpy(&w, p + run - 1, 8);
        if (w != 0)
            break;
        run += 8;
    }
    while (run < maxrun && p[run - 1] == BINK_SKIP)
        run++;
    bt->cur_ptr += run - 1;
    return run;
}

// copy_skip_blocks — copy a long SKIP run with one wide copy per row.
static BINK_NOINLINE int copy_skip_blocks(BinkBundle* bt, uint8_t* dst, const uint8_t* src, int stride, int bx, int bw) {
    int run = scan_skip_run(bt, bx, bw);
    copy_skip_run(dst, src, stride, run);
    return run;
}

// ============================================================================
// bink_decode_plane — decode one YUV plane
// (matches FFmpeg's bink_decode_plane() for version > 'b')
// ============================================================================

int bink_decode_plane(BINKVIDEODECODER* dec, uint8_t* dst, uint8_t* prev,
                       int stride, int planeW, int planeH, int isChroma, BINKBITSTREAM* bs) {
    int blk, ret;
    int i, j, bx, by;
    int v, col[2];
    const uint8_t* scan;
    int16_t block[64];
    uint8_t ublock[64];
    int32_t dctblock[64];
    int coordmap[64], quant_idx, coef_count, coef_idx[65];
    int width = planeW;
    int height = planeH;
    int bw = isChroma ? ((dec->width + 15) >> 4) : ((dec->width + 7) >> 3);
    int bh = isChroma ? ((dec->height + 15) >> 4) : ((dec->height + 7) >> 3);


    bink_log_init();
    dec->active_bs = bs;
    memset(block, 0, sizeof(block));
    memset(dctblock, 0, sizeof(dctblock));

    init_lengths(width > 8 ? width : 8, bw, dec->bundle);

    for (i = 0; i < BINK_NB_SRC; i++) {
        if ((ret = read_bundle(bs, &dec->bundle[i], i, dec)) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  read_bundle FAILED: bundle=%d ret=%d pos=%d bits_left=%d\n", i, ret, bink_bs_bits_read(bs), bink_bs_bits_left(bs));
            BINK_FFLUSH();
            goto cleanup;
        }
    }

    for (i = 0; i < 64; i++)
        coordmap[i] = (i & 7) + (i >> 3) * stride;

    const uint8_t* planeBase = prev ? prev : dst;
    int planeRows = isChroma ? ((dec->height + 15) >> 4) * 8 : ((planeH + 7) & ~7);
    size_t planeBytes = (size_t)stride * (size_t)planeRows;
    size_t sevenStride = (size_t)7 * (size_t)stride;

    uint8_t* const dirtyMap = dec->dirtyMap;
    const int dirtyStride = dec->dirtyStride;
    const int dirtyRows = dec->dirtyRows;

    for (by = 0; by < bh; by++) {
        {
        int _b0 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_block_types(bs, &dec->bundle[BINK_SRC_BLOCK_TYPES])) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d BT FAIL pos=%d bits_left=%d\n", by, _b0, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        int _b1 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_block_types(bs, &dec->bundle[BINK_SRC_SUB_BLOCK_TYPES])) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d SBT FAIL pos=%d bits_left=%d\n", by, _b1, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        int _b2 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_colors(bs, &dec->bundle[BINK_SRC_COLORS], dec)) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d CLR FAIL pos=%d bits_left=%d\n", by, _b2, bink_bs_bits_left(bs)); BINK_FFLUSH();
            goto cleanup; }
        int _b3 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_patterns(bs, &dec->bundle[BINK_SRC_PATTERN])) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d PAT FAIL pos=%d bits_left=%d\n", by, _b3, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        int _b4 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_motion_values(bs, &dec->bundle[BINK_SRC_X_OFF])) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d X_OFF FAIL pos=%d bits_left=%d\n", by, _b4, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        int _b5 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_motion_values(bs, &dec->bundle[BINK_SRC_Y_OFF])) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d Y_OFF FAIL pos=%d bits_left=%d\n", by, _b5, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        int _b6 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_dcs(bs, &dec->bundle[BINK_SRC_INTRA_DC], DC_START_BITS, 0)) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d IDC FAIL pos=%d bits_left=%d\n", by, _b6, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        int _b7 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_dcs(bs, &dec->bundle[BINK_SRC_INTER_DC], DC_START_BITS, 1)) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d IEDC FAIL pos=%d bits_left=%d\n", by, _b7, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        int _b8 = g_binkLog ? bink_bs_bits_read(bs) : 0;
        if ((ret = read_runs(bs, &dec->bundle[BINK_SRC_RUN])) < 0) {  // NOLINT(bugprone-assignment-in-if-condition)
            BINK_LOG( "  row %d RUN FAIL pos=%d bits_left=%d\n", by, _b8, bink_bs_bits_left(bs)); BINK_FFLUSH(); goto cleanup; }
        }
        if (g_binkLog) {
            BinkBundle* tb = &dec->bundle[BINK_SRC_BLOCK_TYPES];
            BINK_LOG("  row %d start pos=%d btPtr=%d btDec=%d\n", by, bink_bs_bits_read(bs),
                     (int)(tb->cur_ptr ? tb->cur_ptr - tb->data : -1),
                     (int)(tb->cur_dec ? tb->cur_dec - tb->data : -1));
            BINK_FFLUSH();
        }
        uint8_t* row_dst  = dst  + 8 * by * stride;
        uint8_t* row_prev = (prev ? prev : dst) + 8 * by * stride;
        int dirtyCy = isChroma ? by : (by >> 1);
        uint8_t* dirtyRow0 = (dirtyMap && dirtyCy < dirtyRows)
            ? dirtyMap + dirtyCy * dirtyStride : NULL;
        uint8_t* dirtyRow1 = (dirtyMap && isChroma && dirtyCy + 1 < dirtyRows)
            ? dirtyMap + (dirtyCy + 1) * dirtyStride : NULL;

        for (bx = 0; bx < bw; bx++, row_dst += 8, row_prev += 8) {
            int _bp0 = g_binkLog ? bink_bs_bits_read(bs) : 0;
            int _bx0 = bx, _t0;
            blk = get_value(dec, BINK_SRC_BLOCK_TYPES);
            _t0 = blk;
            // 16x16 block type on odd line means part of already decoded block
            if (blk == BINK_SCALED && ((by & 1) || (bx & 1))) {
                bx++;
                row_dst  += 8;
                row_prev += 8;
                continue;
            }

            if (!row_dst) { BINK_LOG( "  CRASH PREVENTED: null row_dst!\n"); BINK_FFLUSH(); ret = -1; goto cleanup; }
            int markBlk = blk;
            int markCx = isChroma ? bx : (bx >> 1);
            switch (blk) {
            case BINK_SKIP:
                if (prev) {
                    BinkBundle* bt = &dec->bundle[BINK_SRC_BLOCK_TYPES];
                    const uint8_t* p = bt->cur_ptr;
                    const uint8_t* end = bt->cur_dec < bt->data_end ? bt->cur_dec : bt->data_end;
                    int run = 0;
                    /* Only start the check at a run start. */
                    if ((bx == 0 || p[-2] != BINK_SKIP) && p + 8 <= end) {
                        uint64_t pat = 0x0101010101010101ULL * (uint64_t)(unsigned)BINK_SKIP;
                        uint64_t w0;
                        memcpy(&w0, p, 8);
                        if (w0 == pat)
                            run = copy_skip_blocks(bt, row_dst, row_prev, stride, bx, bw);
                    }
                    if (run) {
                        bx += run - 1;
                        row_dst += (run - 1) * 8;
                        row_prev += (run - 1) * 8;
                    } else {
                        copy_block8(row_dst, row_prev, stride);
                    }
                }
                break;
            case BINK_SCALED:
                blk = get_value(dec, BINK_SRC_SUB_BLOCK_TYPES);

                switch (blk) {
                case 3: // BINK_RUN
                    if (g_binkLog && bink_bs_bits_left(bs) < 4) {
                        BINK_LOG( "  [sca-run-reason] bits_left<4 pos=%d (orig: continue)\n",
                                bink_bs_bits_read(bs));
                        BINK_FFLUSH();
                    }
                    scan = bink_patterns[bs_getbits(bs, 4)];
                    i = 0;
                    do {
                        int run = get_value(dec, BINK_SRC_RUN) + 1;
                        i += run;
                        if (i > 64) { ret = -1; goto cleanup; }
                        if (bs_getbit(bs)) {
                            v = get_value(dec, BINK_SRC_COLORS);
                            for (j = 0; j < run; j++)
                                ublock[*scan++] = (uint8_t)v;
                        } else {
                            for (j = 0; j < run; j++)
                                ublock[*scan++] = get_value(dec, BINK_SRC_COLORS);
                        }
                    } while (i < 63);
                    if (i == 63)
                        ublock[*scan++] = get_value(dec, BINK_SRC_COLORS);
                    break;
                case 4: case 7: // BINK_SKIP inside SCALED — skip 8x8 sub-block
                    break;
                case 5: // BINK_INTRA
                    memset(dctblock, 0, sizeof(dctblock));
                    dctblock[0] = get_value(dec, BINK_SRC_INTRA_DC);
                    if ((quant_idx = read_dct_coeffs(dec, bs, dctblock, bink_scan, &coef_count, coef_idx, -1)) < 0)  // NOLINT(bugprone-assignment-in-if-condition)
                        { ret = quant_idx; goto cleanup; }
                    unquantize_dct_coeffs(dctblock, intra_quant[quant_idx], coef_count, coef_idx, bink_scan);
                    bink_idct_put(ublock, 8, dctblock);
                    break;
                case 6: // BINK_FILL
                    v = get_value(dec, BINK_SRC_COLORS);
                    fill_16x16(row_dst, stride, (uint8_t)v);
                    break;
                case 8: // BINK_PATTERN
                    for (i = 0; i < 2; i++)
                        col[i] = get_value(dec, BINK_SRC_COLORS);
                    for (j = 0; j < 8; j++) {
                        v = get_value(dec, BINK_SRC_PATTERN);
                        for (i = 0; i < 8; i++, v >>= 1)
                            ublock[i + j * 8] = (uint8_t)(col[v & 1]);
                    }
                    break;
                case 9: // BINK_RAW
                    for (j = 0; j < 8; j++)
                        for (i = 0; i < 8; i++)
                            ublock[i + j * 8] = get_value(dec, BINK_SRC_COLORS);
                    break;
                default:
                    /* Unhandled sub-block types scale a zero block. */
                    memset(ublock, 0, sizeof(ublock));
                    break;
                }
                if (blk < 10 && blk != 6 && blk != 4 && blk != 7)
                    scale_block(ublock, row_dst, stride);
                bx++;
                row_dst  += 8;
                row_prev += 8;
                break;
            case BINK_MOTION: {
                if (prev) {
                    int _xo = get_value(dec, BINK_SRC_X_OFF);
                    int _yo = get_value(dec, BINK_SRC_Y_OFF);
                    uint8_t* ref = row_prev + _xo + _yo * stride;
                    // Bounds-check ref so a hostile offset cannot read past the
                    // plane (orig does not, but ASan/UB require it).
                    if (ref >= planeBase && (size_t)(ref - planeBase) +
                        sevenStride + 8 <= planeBytes)
                        copy_block8(row_dst, ref, stride);
                }
                break;
            }
            case BINK_RUN: {
                int _pat = bs_getbits(bs, 4);
                const uint8_t* pat = bink_patterns[_pat];
                int si = 0;
                i = 0;
                do {
                    int run = get_value(dec, BINK_SRC_RUN) + 1;
                    i += run;
                    if (bs_getbit(bs)) {
                        v = get_value(dec, BINK_SRC_COLORS);
                        for (j = 0; j < run; j++) {
                            int idx = (si < 64) ? si : 63;
                            row_dst[coordmap[pat[idx]]] = (uint8_t)v;
                            si++;
                        }
                    } else {
                        for (j = 0; j < run; j++) {
                            int idx = (si < 64) ? si : 63;
                            row_dst[coordmap[pat[idx]]] = get_value(dec, BINK_SRC_COLORS);
                            si++;
                        }
                    }
                } while (i < 63);
                if (i == 63) {
                    int idx = (si < 64) ? si : 63;
                    row_dst[coordmap[pat[idx]]] = get_value(dec, BINK_SRC_COLORS);
                    si++;
                }
                break;
            }
            case BINK_RESIDUE: {
                if (prev) {
                    int _xo = get_value(dec, BINK_SRC_X_OFF);
                    int _yo = get_value(dec, BINK_SRC_Y_OFF);
                    uint8_t* ref = row_prev + _xo + _yo * stride;
                    if (ref >= planeBase && (size_t)(ref - planeBase) +
                        sevenStride + 8 <= planeBytes)
                        copy_block8(row_dst, ref, stride);
                }
                memset(block, 0, sizeof(block));
                v = bs_getbits(bs, 7);
                read_residue(bs, block, v);
                for (i = 0; i < 8; i++)
                    for (j = 0; j < 8; j++) {
                        row_dst[i * stride + j] += (uint8_t)block[i * 8 + j];
                    }
                break;
            }
            case BINK_INTRA:
                memset(dctblock, 0, sizeof(dctblock));
                dctblock[0] = get_value(dec, BINK_SRC_INTRA_DC);
                if ((quant_idx = read_dct_coeffs(dec, bs, dctblock, bink_scan, &coef_count, coef_idx, -1)) < 0)  // NOLINT(bugprone-assignment-in-if-condition)
                    { ret = quant_idx; goto cleanup; }
                unquantize_dct_coeffs(dctblock, intra_quant[quant_idx], coef_count, coef_idx, bink_scan);
                bink_idct_put(row_dst, stride, dctblock);
                break;
            case BINK_FILL:
                v = get_value(dec, BINK_SRC_COLORS);
                fill_8x8(row_dst, stride, (uint8_t)v);
                break;
            case BINK_INTER: {
                if (prev) {
                    int _xo = get_value(dec, BINK_SRC_X_OFF);
                    int _yo = get_value(dec, BINK_SRC_Y_OFF);
                    uint8_t* ref = row_prev + _xo + _yo * stride;
                    if (ref >= planeBase && (size_t)(ref - planeBase) +
                        sevenStride + 8 <= planeBytes)
                        copy_block8(row_dst, ref, stride);
                }
                memset(dctblock, 0, sizeof(dctblock));
                dctblock[0] = get_value(dec, BINK_SRC_INTER_DC);
                if ((quant_idx = read_dct_coeffs(dec, bs, dctblock, bink_scan, &coef_count, coef_idx, -1)) < 0)  // NOLINT(bugprone-assignment-in-if-condition)
                    { ret = quant_idx; goto cleanup; }
                unquantize_dct_coeffs(dctblock, inter_quant[quant_idx], coef_count, coef_idx, bink_scan);
                bink_idct_add(row_dst, stride, dctblock);
                break;
            }
            case BINK_PATTERN:
                for (i = 0; i < 2; i++)
                    col[i] = get_value(dec, BINK_SRC_COLORS);
                for (i = 0; i < 8; i++) {
                    v = get_value(dec, BINK_SRC_PATTERN);
                    for (j = 0; j < 8; j++, v >>= 1)
                        row_dst[i * stride + j] = (uint8_t)(col[v & 1]);
                }
                break;
            case BINK_RAW: {
                const uint8_t* raw = dec->bundle[BINK_SRC_COLORS].cur_ptr;
#if defined(_M_IX86) || defined(_M_X64)
                for (i = 0; i < 8; i++)
                    _mm_storel_epi64((__m128i*)(row_dst + i * stride),
                                     _mm_loadl_epi64((const __m128i*)(raw + i * 8)));
#else
                for (i = 0; i < 8; i++)
                    memcpy(row_dst + i * stride, raw + i * 8, 8);
#endif
                dec->bundle[BINK_SRC_COLORS].cur_ptr += 64;
                break;
            }
            default:
                // blk > 9 (orig `cmp ecx,9 / ja 10002F66`): pure skip —
                // pointer advances only, no pixel write, no mark.
                break;
            }
            if (g_binkLog && bink_bs_bits_read(bs) != _bp0) {
                BINK_LOG("  bp r=%d bx=%d t=%d %d..%d\n", by, _bx0, _t0,
                         _bp0, bink_bs_bits_read(bs));
                BINK_FFLUSH();
            }
            // BinkGetRects dirty map: every block that touched its cell marks
            // it (orig sub_10002860 marks per written block case; BINK_SKIP
            // copies without changing anything and stays unmarked, which is
            // why inter frames report a smaller rect count than keyframes).
            // Cell = 16x16 luma: luma blocks are 8x8 (cell = bx>>1, by>>1),
            // chroma blocks cover 8x8 chroma px = 16x16 luma (cell = bx, by).
            // Chroma SCALED spans 16x16 chroma = 2x2 cells: orig case1
            // dual-marks (bx, bx+1) on each of the two rows -> 4 cells.
            // Unknown types (blk > 9) hit orig's `cmp ecx,9 / ja 10002F66`
            // default: no pixel write, no map store -> unmarked.
            if (markBlk != BINK_SKIP && markBlk <= BINK_RAW && dirtyRow0) {
                int span2 = isChroma && markBlk == BINK_SCALED;
                if (markCx < dirtyStride)
                    dirtyRow0[markCx] = 1;
                if (span2) {
                    if (markCx + 1 < dirtyStride)
                        dirtyRow0[markCx + 1] = 1;
                    if (dirtyRow1) {
                        if (markCx < dirtyStride)
                            dirtyRow1[markCx] = 1;
                        if (markCx + 1 < dirtyStride)
                            dirtyRow1[markCx + 1] = 1;
                    }
                }
            }
        }
    }

    ret = 0;
cleanup:

    return ret;
}

// ============================================================================
// bink_video_decoder_init — initialize decoder
// ============================================================================

int bink_video_decoder_init(BINKVIDEODECODER* dec, int width, int height, int fpsNum, int fpsDen) {
    uint8_t* tmp;

    memset(dec, 0, sizeof(BINKVIDEODECODER));

    dec->width = width;
    dec->height = height;
    dec->yStride = ((width + 15) & ~15);
    dec->uvStride = dec->yStride >> 1;

    int uvBH = ((height + 15) >> 4) * 8;
    // Luma rows must cover whole 8-px block rows: decode writes unclipped to
    // row 8*bh-1 (e.g. height 50 -> rows 50..55), and the ref window
    // (ref_end = 8*bh rows) may read them. height*stride + 4096 fell 128 B
    // short at 694x50 -> heap corruption (0xC0000374); heights divisible by
    // 8 (240/600/720/1080) masked this — found via volkon.bik.
    int yRows = (height + 7) & ~7;
    int ySize = dec->yStride * yRows + 4096;
    int uvSize = dec->uvStride * uvBH + 4096;

    {
        int g1, g2, g3, g4, g5, g6;
        dec->yPlane = (uint8_t*)bink_plane_alloc(ySize, &g1);
        dec->uPlane = (uint8_t*)bink_plane_alloc(uvSize, &g2);
        dec->vPlane = (uint8_t*)bink_plane_alloc(uvSize, &g3);
        dec->refY = (uint8_t*)bink_plane_alloc(ySize, &g4);
        dec->refU = (uint8_t*)bink_plane_alloc(uvSize, &g5);
        dec->refV = (uint8_t*)bink_plane_alloc(uvSize, &g6);
        dec->planesGuarded = g1;
    }
    dec->aPlane = NULL;
    dec->refA = NULL;
    if (!dec->yPlane || !dec->uPlane || !dec->vPlane ||
        !dec->refY || !dec->refU || !dec->refV) {
        bink_video_decoder_free(dec);
        return 0;
    }
    // Y alloc init = black (0); chroma = 128 (neutral → Y=0/U=V=128 = RGB
    // black). Keyframe path black-fills ref before swap, so unwritten
    // target cells stay Y=0 — div_0026 liveY dump proves orig's unwritten
    // Y cells are uniformly 0 (gray fill made ours 128 → 27602 px diff,
    // plus 62 motion-predicted px at +128). Chroma keeps 128: orig's RGB
    // =0000 at Y-unwritten pixels only holds for U=V=128.
    // div_0002 F1 type13 cells show Y=0 on orig (no-write per `ja 10002F66`,
    // so init shows through); div_0053 F2 target reuses F0's buffer and
    // shows F0 content at type13 cells — both match with no-write + black Y.
    memset(dec->yPlane, 0, ySize);
    memset(dec->uPlane, 128, uvSize);
    memset(dec->vPlane, 128, uvSize);
    memset(dec->refY, 0, ySize);
    memset(dec->refU, 128, uvSize);
    memset(dec->refV, 128, uvSize);

    // Initialize VLC tables
    bink_vlc_init();

    // Allocate bundle data — replicate orig's allocation exactly:
    // ExpandBundleSizes() computes each bundle's raw size, then the deferred
    // bump allocator (sub_10007D50 record / sub_10007DB0 one-block assign)
    // places records in a single zeroed block in call order with its pad
    // formula:  R = (size + 15) & ~15
    //            v2 = R + 32 * (((bump >> 5) - ((R >> 5) & 31) + 1) & 31)
    // 8 records precede the bundles (v36[55] frame buffer + 7 x 4*v9), then
    // BT..RUN in enum order. Cross-bundle OOB reads/writes must see the same
    // bytes as orig (f10 RAW reads past CLR land in PAT/X).

    {
        /* per bundle: widthArg = plane width or width/2, bits, multiplier */
        static const int bundleArgs[BINK_NB_SRC][3] = {
            { 0, 4,   1 },   /* BT    (width)       */
            { 1, 4,   1 },   /* SBT   (width / 2)   */
            { 0, 8,  64 },   /* CLR   (width)       */
            { 0, 8,   8 },   /* PAT   (width)       */
            { 0, 5,   1 },   /* X     (width)       */
            { 0, 5,   1 },   /* Y     (width)       */
            { 0, 0xB, 1 },   /* IDC   (width)       */
            { 0, 0xB, 1 },   /* IEDC  (width)       */
            { 0, 4,  48 },   /* RUN   (width)       */
        };
        unsigned bump = 0;
        unsigned offs[BINK_NB_SRC];
        unsigned sizes[BINK_NB_SRC];
        unsigned wB = 2u * (((((unsigned)width + 1) >> 1) + 7) & ~7u);
        unsigned hB = 2u * (((((unsigned)height + 1) >> 1) + 7) & ~7u);
        unsigned v9 = (fpsDen > 0)
            ? ((unsigned)fpsNum + ((unsigned)fpsDen >> 1)) / (unsigned)fpsDen
            : 0u;
        unsigned recSizes[8];
        unsigned total;
        int i;

        recSizes[0] = (unsigned)(((hB * (wB >> 4)) >> 4) + 16);
        for (i = 1; i <= 7; i++)
            recSizes[i] = 4 * v9;

        for (i = 0; i < 8; i++) {
            unsigned R = (recSizes[i] + 15u) & ~15u;
            bump += R + 32u * ((((bump >> 5) - ((R >> 5) & 31u) + 1u) & 31u));
        }
        for (i = 0; i < BINK_NB_SRC; i++) {
            unsigned wArg = bundleArgs[i][0] ? (wB >> 1) : wB;
            unsigned bits = (unsigned)bundleArgs[i][1];
            unsigned mult = (unsigned)bundleArgs[i][2];
            unsigned v4 = (bits > 8) ? ((bits < 16) ? 16u : bits) : 8u;
            unsigned R;
            sizes[i] = (unsigned)((((mult * v4 * (wArg >> 3)) >> 3)
                        + ((v4 * 512u) >> 3) + 3u) & ~3u);
            R = (sizes[i] + 15u) & ~15u;
            offs[i] = bump;
            bump += R + 32u * ((((bump >> 5) - ((R >> 5) & 31u) + 1u) & 31u));
        }

        /* slack tail absorbs fill overruns the way orig's heap tail did.
         * Guarded like the planes when no RADSetMemory hook is set: orig's
         * bundle records sit in the SAME combined pool as the staging block,
         * so a runaway bundle cursor (div_0021: corrupted RUN counts ->
         * main-RUN path B literal reads @0x2DCC) walks the pool tail and
         * faults at its end; CRT malloc would swallow the same overrun
         * silently. Tail = one page: orig's observed fault at div_0021 bounds
         * the pool tail so that the frame0 literal runaway (RUN abs 27483)
         * crosses the region end (pageRound(19056+4096)=24576) while the
         * legit excursion (<= bump 19056) and div_0002's overrun (20903)
         * stay inside. */
        total = bump + 4096;
        tmp = (uint8_t*)bink_plane_alloc(total, &dec->planesGuarded);
        if (!tmp) {
            bink_video_decoder_free(dec);
            return 0;
        }
        memset(tmp, 0, total);
        dec->bundleData = tmp;
        dec->bundlePoolBump = bump;
        dec->bundlePoolTotal = total;
        for (i = 0; i < BINK_NB_SRC; i++) {
            dec->bundle[i].data     = tmp + offs[i];
            dec->bundle[i].data_end = tmp + offs[i] + sizes[i];
            dec->bundle[i].cur_dec  = NULL;
            dec->bundle[i].cur_ptr  = NULL;
        }
        if (g_binkLog) {
            BINK_LOG("  bundle layout: wB=%u hB=%u v9=%u bump0=%u total=%u\n", wB, hB, v9, recSizes[0], total);
            for (i = 0; i < BINK_NB_SRC; i++)
                BINK_LOG("    bundle %d offs=%u size=%u end=%u\n", i, offs[i], sizes[i],
                         (i + 1 < BINK_NB_SRC) ? offs[i + 1] : bump);
            BINK_FFLUSH();
        }
    }

    dec->currentFrame = 0;
    dec->frameReady = 0;

    return 1;
}

// ============================================================================
// bink_video_decoder_decode_frame — decode one video frame
// ============================================================================

// Absolute seek within the frame buffer (memory mode).
// Repositions reader to bitpos (measured from frameStart), works forward/backward.
static BINK_NOINLINE void bs_seek_abs(BINKBITSTREAM* bs, uint8_t* frameStart, int frameBytes, uint32_t bitpos) {
    uint32_t bytePos = bitpos >> 3;
    int bitOff = (int)(bitpos & 7u);
    bs->bits = 0;
    bs->bitCount = 0;
    bs->error = 0;
    bs->buffer = frameStart + bytePos;
    bs->bufferRemaining = frameBytes - (int)bytePos;
    bs->totalBitsRead = (int)bitpos - bitOff;
    if (bitOff > 0) bink_bs_skip(bs, bitOff);
}

int bink_video_decoder_decode_frame(BINKVIDEODECODER* dec, BINKBITSTREAM* bs, int keyframe) {
    if (!dec || !bs) return 0;
    dec->keyframe = keyframe;

    int plane_idx;
    uint8_t* frameStart = bs->buffer;
    int frameBytes = bs->bufferRemaining;

    // On keyframe, clear reference buffers to prevent stale data in MOTION/SKIP blocks
    if (keyframe) {
        memset(dec->refY, 0, dec->yStride * dec->height);
        memset(dec->refU, 128, dec->uvStride * (dec->height / 2));
        memset(dec->refV, 128, dec->uvStride * (dec->height / 2));
        if (dec->hasAlpha && dec->refA) {
            // 255 = opaque: a SKIP/MOTION block that reads refA on the first
            // frame must not make the picture transparent.
            memset(dec->refA, 255, dec->yStride * ((dec->height + 7) & ~7));
        }
    }

    // Swap current and reference planes (ping-pong)
    uint8_t* tmpY = dec->refY;
    uint8_t* tmpU = dec->refU;
    uint8_t* tmpV = dec->refV;
    dec->refY = dec->yPlane;
    dec->refU = dec->uPlane;
    dec->refV = dec->vPlane;
    dec->yPlane = tmpY;
    dec->uPlane = tmpU;
    dec->vPlane = tmpV;
    if (dec->hasAlpha && dec->aPlane && dec->refA) {
        uint8_t* tmpA = dec->refA;
        dec->refA = dec->aPlane;
        dec->aPlane = tmpA;
    }

    // Alpha plane (bitstream order: [32-bit size][alpha plane][align32]
    // [32-bit Y size][Y][align32][V][align32][U]) — FFmpeg decode_frame
    // with BINK_FLAG_ALPHA: skip 32, bink_decode_plane(plane 3, isChroma=0).
    // Alpha is full-resolution like Y; motion refs prev frame's alpha.
    if (dec->hasAlphaStream) {
        if (dec->hasAlpha && dec->aPlane) {
            int alphaRet;
            // FFmpeg: skip the 32-bit alpha size prefix only for version >= 'i';
            // BIKf/g/h have no prefix (old format + alpha does not exist in the
            // wild).
            if (!dec->oldFrameFormat)
                bink_bs_skip(bs, 32); // alpha plane size prefix
            alphaRet = bink_decode_plane(dec, dec->aPlane, dec->refA,
                                         dec->yStride, dec->width, dec->height,
                                         0, bs);
            if (alphaRet < 0) {
                int y, yRowsA = (dec->height + 7) & ~7;
                for (y = 0; y < yRowsA; y++)
                    memset(dec->aPlane + y * dec->yStride, 255, dec->width);
            }
            {
                int bits_read = bink_bs_bits_read(bs);
                if (bits_read & 0x1F)
                    bink_bs_skip(bs, 32 - (bits_read & 0x1F));
            }
        } else if (!dec->oldFrameFormat) {
            // Header has alpha but the open flags did not enable it (orig
            // needs BINKALPHA in both): skip the alpha section with the
            // 32-bit size prefix, the same size-jump orig ExpandBink uses.
            uint32_t alphaSize = bs_getbits(bs, 32);
            if (alphaSize <= (uint32_t)frameBytes)
                bs_seek_abs(bs, frameStart, frameBytes, alphaSize * 8u);
            else {
                int bits_read = bink_bs_bits_read(bs);
                if (bits_read & 0x1F)
                    bink_bs_skip(bs, 32 - (bits_read & 0x1F));
            }
        }
    }

    // Read 32-bit Y size prefix before Y plane (new format only: orig
    // ExpandBink skips the +4 / size-jump entirely when flags & 0x8000 —
    // old frame format planes are separated by align32 alone; FFmpeg also
    // skips the read for version < 'i').
    uint32_t ySize = 0;
    if (!dec->oldFrameFormat)
        ySize = bs_getbits(bs, 32);

    // Decode 3 planes: Y(0), U(1), V(2)
    // Version 'i' uses YUV plane order
    // Grayscale (BINKGRAYSCALE): file encodes only Y; orig ExpandBink :9119
    // skips U/V decode entirely when (flags & 0x20000).
    int numPlanes = dec->isGrayscale ? 1 : 3;
    for (plane_idx = 0; plane_idx < numPlanes; plane_idx++) {
        uint8_t* dst;
        uint8_t* prev;
        int stride;
        int planeW, planeH;
        int isChroma;

        switch (plane_idx) {
        case 0: // Y
            dst = dec->yPlane;
            prev = dec->refY;
            stride = dec->yStride;
            planeW = dec->width;
            planeH = dec->height;
            isChroma = 0;
            break;
        case 1: // First chroma plane in bitstream: V for version >= 'h'
            // (BIKi/BIKh, swapPlanes); U for BIKf/BIKg (FFmpeg).
            if (dec->swapPlanes) {
                dst = dec->vPlane;
                prev = dec->refV;
            } else {
                dst = dec->uPlane;
                prev = dec->refU;
            }
            stride = dec->uvStride;
            planeW = dec->width / 2;
            planeH = dec->height / 2;
            isChroma = 1;
            break;
        case 2: // Second chroma plane in bitstream: U for version >= 'h';
                // V for BIKf/BIKg.
            if (dec->swapPlanes) {
                dst = dec->uPlane;
                prev = dec->refU;
            } else {
                dst = dec->vPlane;
                prev = dec->refV;
            }
            stride = dec->uvStride;
            planeW = dec->width / 2;
            planeH = dec->height / 2;
            isChroma = 1;
            break;
        default:
            continue;
        }

        int decResult = bink_decode_plane(dec, dst, prev, stride, planeW, planeH, isChroma, bs);
        if (decResult < 0) {
            BINK_LOG( "  Plane %d DECODE FAILED (ret=%d) — filling with zeros\n", plane_idx, decResult);
            BINK_FFLUSH();
            for (int y = 0; y < planeH; y++)
                memset(dst + y * stride, 128, planeW);
        }

        BINK_LOG( "  Plane %d done at pos=%d bits, left=%d\n", plane_idx, bink_bs_bits_read(bs), bink_bs_bits_left(bs));
        if (g_binkLog) {
            int bi;
            for (bi = 0; bi < BINK_NB_SRC; bi++) {
                if (dec->bundle[bi].data && dec->bundle[bi].cur_ptr) {
                    int exc = (int)(dec->bundle[bi].cur_ptr - dec->bundle[bi].data);
                    int sz  = (int)(dec->bundle[bi].data_end - dec->bundle[bi].data);
                    BINK_LOG( "    [cursor] bundle %d exc=%d size=%d over=%d\n",
                            bi, exc, sz, exc - sz);
                }
            }
            BINK_FFLUSH();
        }

        // Between planes (except after last plane):
        //  - Y->U: orig (ExpandBink, !(flags&0x8000)) jumps to video_start + y_size
        //    (size-prefix based), independent of Y bit consumption.
        //  - U->V: orig uses the plane decoder's dword-granular end pointer,
        //    which equals ceil32(consumption) — same as align below.
        if (plane_idx < 2) {
            if (plane_idx == 0 && !dec->hasAlphaStream && !dec->oldFrameFormat) {
                uint32_t target = ySize * 8u;
                int bits_read = bink_bs_bits_read(bs);
                int aligned = (bits_read + 31) & ~31;
                if ((int)target <= frameBytes * 8) {
                    if (target != (uint32_t)aligned) {
                        BINK_LOG( "  plane0 size-jump: consumed=%d align32=%d target=%u\n",
                                bits_read, aligned, target);
                        BINK_FFLUSH();
                    }
                    bs_seek_abs(bs, frameStart, frameBytes, target);
                } else {
                    BINK_LOG( "  plane0 size-jump INVALID ySize=%u (frameBits=%d) — align32 fallback\n",
                            ySize, frameBytes * 8);
                    BINK_FFLUSH();
                    if (bits_read & 0x1F) {
                        bink_bs_skip(bs, 32 - (bits_read & 0x1F));
                    }
                }
            } else {
                int bits_read = bink_bs_bits_read(bs);
                if (bits_read & 0x1F) {
                    bink_bs_skip(bs, 32 - (bits_read & 0x1F));
                }
            }
        }
    }

    dec->frameReady = 1;
    dec->currentFrame++;
    return 1;
}

// ============================================================================
// bink_video_decoder_free — free decoder resources
// ============================================================================

void bink_video_decoder_free(BINKVIDEODECODER* dec) {
    if (!dec) return;
    bink_plane_free(dec->yPlane, dec->planesGuarded);
    bink_plane_free(dec->uPlane, dec->planesGuarded);
    bink_plane_free(dec->vPlane, dec->planesGuarded);
    bink_free(dec->aPlane);
    bink_plane_free(dec->refY, dec->planesGuarded);
    bink_plane_free(dec->refU, dec->planesGuarded);
    bink_plane_free(dec->refV, dec->planesGuarded);
    bink_free(dec->refA);
    // pub* may alias decoder-owned planes or non-owned (hostile-input) pointers;
    // only free when distinct from every plane the decoder owns itself.
    if (dec->pubY != dec->yPlane && dec->pubY != dec->refY && dec->pubY != dec->uPlane &&
        dec->pubY != dec->refU && dec->pubY != dec->vPlane && dec->pubY != dec->refV &&
        dec->pubY != dec->aPlane && dec->pubY != dec->refA)
        bink_free(dec->pubY);
    if (dec->pubU != dec->yPlane && dec->pubU != dec->refY && dec->pubU != dec->uPlane &&
        dec->pubU != dec->refU && dec->pubU != dec->vPlane && dec->pubU != dec->refV &&
        dec->pubU != dec->aPlane && dec->pubU != dec->refA)
        bink_free(dec->pubU);
    if (dec->pubV != dec->yPlane && dec->pubV != dec->refY && dec->pubV != dec->uPlane &&
        dec->pubV != dec->refU && dec->pubV != dec->vPlane && dec->pubV != dec->refV &&
        dec->pubV != dec->aPlane && dec->pubV != dec->refA)
        bink_free(dec->pubV);
    bink_plane_free(dec->bundleData, dec->planesGuarded);
    memset(dec, 0, sizeof(BINKVIDEODECODER));
}
