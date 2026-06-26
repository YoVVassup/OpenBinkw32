#pragma once
// ============================================================================
// bink_video_decoder.h — Bink video frame decoder
//
// Based on reverse engineering of binkw32_1.0q.dll (Hex-Rays decompilation).
//
// Architecture (sub_40A410):
//   1. Initialize 9 Huffman tables (block types, motion vectors, DCT coefficients)
//   2. For each 8x8 block in the frame:
//      a. Read block type via Huffman table 0
//      b. Dispatch to appropriate decoder (intra/inter/motion/special)
//      c. Decode DCT coefficients via Huffman table 2
//      d. Apply inverse DCT
//      e. For inter blocks: apply motion compensation from reference frame
//   3. Store decoded YUV planes in output buffer
//
// Frame types (from switch in sub_40A410, line 12785):
//   0: Intra block — copy from previous frame
//   1: Inter block with motion compensation
//   2-15: Various special frame types (fill, skip, etc.)
//
// Block structure:
//   - 8x8 blocks in raster scan order
//   - Y plane: width/8 × height/8 blocks
//   - U/V planes: width/16 × height/16 blocks (subsampled)
// ============================================================================

#ifndef BINK_VIDEO_DECODER_H
#define BINK_VIDEO_DECODER_H

#include "bink_bitstream.h"
#include "bink_huffman.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Video decoder context
// ============================================================================

typedef struct {
    // Dimensions
    int width;
    int height;
    int yStride;        // Y plane stride (16-byte aligned)
    int uvStride;       // U/V plane stride (16-byte aligned)

    // YUV planes (current frame)
    uint8_t* yPlane;
    uint8_t* uPlane;
    uint8_t* vPlane;

    // Reference planes (previous frame)
    uint8_t* refY;
    uint8_t* refU;
    uint8_t* refV;

    // Block type map (width/8 × height/8 entries)
    uint8_t* blockTypes;

    // Huffman context
    BINKHUFFCONTEXT huffCtx;

    // Bitstream
    BINKBITSTREAM bs;

    // Frame state
    int currentFrame;
    int totalFrames;
    int frameReady;
} BINKVIDEODECODER;

// ============================================================================
// API
// ============================================================================

// Initialize decoder for given dimensions
int bink_video_decoder_init(BINKVIDEODECODER* dec, int width, int height);

// Decode one frame from bitstream
// Returns 1 on success, 0 on error
int bink_video_decoder_decode_frame(BINKVIDEODECODER* dec, BINKBITSTREAM* bs);

// Free decoder resources
void bink_video_decoder_free(BINKVIDEODECODER* dec);

#ifdef __cplusplus
}
#endif

#endif // BINK_VIDEO_DECODER_H
