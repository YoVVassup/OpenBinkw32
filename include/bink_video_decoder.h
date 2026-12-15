#pragma once
// ============================================================================
// bink_video_decoder.h — Bink 1.x video decoder
//
// Architecture based on FFmpeg's bink.c (version 'i' = Bink 1.x):
//   1. For each plane (Y, U, V):
//      a. Read 9 Huffman trees from bitstream (read_tree)
//      b. Compute bundle lengths (init_lengths)
//      c. For each row of 8×8 blocks:
//         - Read all 9 bundles from bitstream
//         - For each block: read type from bundle, dispatch
//   2. Align to 32-bit boundary between planes
//
// Block types (enum BlockTypes):
//   0: SKIP    — copy from previous frame
//   1: SCALED  — 16×16 block (sub-block types decode)
//   2: MOTION  — copy from previous frame with offset
//   3: RUN     — run-length color fill with scan pattern
//   4: RESIDUE — motion copy + residue
//   5: INTRA   — intra DCT block
//   6: FILL    — fill 8×8 with single color
//   7: INTER   — motion copy + DCT residue
//   8: PATTERN — 2-color pattern fill
//   9: RAW     — uncoded 8×8 block (raw colors)
// ============================================================================

#ifndef BINK_VIDEO_DECODER_H
#define BINK_VIDEO_DECODER_H

#include "bink_bitstream.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Block types
// ============================================================================

enum BinkBlockType {
    BINK_SKIP    = 0,
    BINK_SCALED  = 1,
    BINK_MOTION  = 2,
    BINK_RUN     = 3,
    BINK_RESIDUE = 4,
    BINK_INTRA   = 5,
    BINK_FILL    = 6,
    BINK_INTER   = 7,
    BINK_PATTERN = 8,
    BINK_RAW     = 9,
};

// ============================================================================
// Data source bundles (9 types)
// ============================================================================

enum BinkBundleType {
    BINK_SRC_BLOCK_TYPES = 0,
    BINK_SRC_SUB_BLOCK_TYPES,
    BINK_SRC_COLORS,
    BINK_SRC_PATTERN,
    BINK_SRC_X_OFF,
    BINK_SRC_Y_OFF,
    BINK_SRC_INTRA_DC,
    BINK_SRC_INTER_DC,
    BINK_SRC_RUN,
    BINK_NB_SRC
};

// ============================================================================
// Huffman tree (4-bit VLC + 16-symbol permutation)
// ============================================================================

typedef struct {
    int     vlc_num;    // tree number (0-15), 0 = identity mapping
    uint8_t maxbits;    // max code length (= bink_tree_lens_table[vlc_num][15])
    uint8_t syms[16];   // leaf value to symbol mapping
    // combined decode LUT: val = syms[vlc symbol], bits = code length,
    // indexed by maxbits-bit peek (built by read_tree)
    struct { uint8_t val; uint8_t bits; } lut[128];
} BinkTree;

// ============================================================================
// Bundle — stores decoded symbols for one data type
// ============================================================================

typedef struct {
    int      len;        // number of bits for count field
    BinkTree tree;       // Huffman tree
    uint8_t* data;       // decoded data buffer
    uint8_t* data_end;   // buffer end
    uint8_t* cur_dec;    // write pointer (during decode)
    uint8_t* cur_ptr;    // read pointer (during block processing)
} BinkBundle;

// ============================================================================
// Scan order tables
// ============================================================================

extern const uint8_t bink_scan[64];
extern const uint8_t bink_patterns[17][64];

// ============================================================================
// Video decoder context
// ============================================================================

typedef struct {
    // Dimensions
    int width;
    int height;
    int yStride;
    int uvStride;

    // YUV planes (current frame)
    uint8_t* yPlane;
    uint8_t* uPlane;
    uint8_t* vPlane;

    // Alpha plane (current frame)
    uint8_t* aPlane;

    // Reference planes (previous frame)
    uint8_t* refY;
    uint8_t* refU;
    uint8_t* refV;

    // Reference alpha plane (previous frame)
    uint8_t* refA;

    // Stable public planes transferred from BINKSTRUCT at first publication
    // (replaces the per-frame full-plane copy; freed by decoder_free).
    uint8_t* pubY;
    uint8_t* pubU;
    uint8_t* pubV;

    // Alpha support
    int hasAlpha;       // alpha plane allocated/decoded (open flag AND header)
    int hasAlphaStream; // header Flags has BINKALPHA: frame has alpha section

    // Grayscale: file encodes only Y; orig ExpandBink Hex-Rays :9119 skips
    // U/V decode when (a13 & 0x20000) (BINKGRAYSCALE).
    int isGrayscale;

    // Old frame format (BIKf/BIKg/BIKh markers -> BINKOLDFRAMEFORMAT 0x8000,
    // orig Hex-Rays :14387-14729 ORs it from the MARKER, not the header
    // Flags word).  Old format: no Y size-prefix / size-jump (planes are
    // separated by align32 only).
    int oldFrameFormat;

    // Plane order in the bitstream: version >= 'h' (BIKh/BIKi) reads Y,V,U;
    // BIKf/BIKg read Y,U,V (FFmpeg swap_planes).
    int swapPlanes;

    // Color values carry the pre-'i' sign-extend bias ((v&0x7F)^sign - sign
    // + 0x80); BIKf/BIKg/BIKh only.
    int oldColors;

    // Bundles for current plane
    BinkBundle bundle[BINK_NB_SRC];

    // Active bitstream (for lazy bundle refill inside get_value)
    BINKBITSTREAM* active_bs;

    // Bundle data storage
    uint8_t* bundleData;
    // Pool layout. Orig allocates BINKSTRUCT(0x3A0) | bundle records (bump) |
    // frame index as ONE block, so the frame-offset table sits at exactly
    // bundlePoolBump into the pool (div_0025: handle+0x3A0+19056 =
    // handle+0x4E10 = fo, RUN data at handle+0x40D0 = pool+15664). BinkOpen
    // parks FrameOffsets there so a runaway RUN fill overruns into it the
    // same way orig's does.
    unsigned bundlePoolBump;    // bytes of records before the pool tail
    unsigned bundlePoolTotal;   // allocation size (bump + tail)

    // Color high nibble trees (16 trees for COLORS bundle)
    BinkTree colHigh[16];
    int colLastVal;

    // Frame state
    int currentFrame;
    int totalFrames;
    int frameReady;

    // BinkGetRects dirty map (orig ExpandBink marks written blocks inside
    // sub_10002860): 1 byte per 16x16 cell, stride = cells per row, rows =
    // cell rows. Set by bink_do_frame_impl around the decode and NULLed
    // afterwards, so standalone decode_plane calls never mark anything.
    uint8_t* dirtyMap;
    int dirtyStride;
    int dirtyRows;

    // Plane buffers were allocated as one guarded reserve+commit region
    // (bink_plane_alloc with no RADSetMemory hook set) rather than via the
    // CRT heap — free them with VirtualFree (bink_video_decoder_free).
    int planesGuarded;
} BINKVIDEODECODER;

// ============================================================================
// API
// ============================================================================

int bink_video_decoder_init(BINKVIDEODECODER* dec, int width, int height, int fpsNum, int fpsDen);
int bink_video_decoder_decode_frame(BINKVIDEODECODER* dec, BINKBITSTREAM* bs, int keyframe);
void bink_video_decoder_free(BINKVIDEODECODER* dec);

// Internal functions (exposed for testing/comparison)
int read_bundle(BINKBITSTREAM* bs, BinkBundle* b, int bundle_num, BINKVIDEODECODER* dec);
int read_block_types(BINKBITSTREAM* bs, BinkBundle* b);
int bink_decode_plane(BINKVIDEODECODER* dec, uint8_t* dst, uint8_t* prev,
                       int stride, int planeW, int planeH, int isChroma, BINKBITSTREAM* bs);
void init_lengths(int width, int bw, BinkBundle* bundle);

#ifdef __cplusplus
}
#endif

#endif // BINK_VIDEO_DECODER_H
