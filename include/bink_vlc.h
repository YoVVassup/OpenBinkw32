#pragma once
// ============================================================================
// bink_vlc.h — Bink video VLC (Huffman) tables
//
// 16 static code tables for symbol decoding.
// Each table maps variable-length codes (1-7 bits) to 4-bit symbols.
// Codes are read LSB-first (VLC_INIT_LE in FFmpeg).
//
// Based on bink_tree_lens[16][16] and bink_tree_bits[16][16] from
// the Bink video specification (public data, not copyrighted code).
// ============================================================================

#ifndef BINK_VLC_H
#define BINK_VLC_H

#include "bink_bitstream.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Initialize all VLC tables (call once at startup)
void bink_vlc_init(void);

// Decode one symbol using the specified tree
// Returns the symbol value (0-15)
int bink_vlc_decode(BINKBITSTREAM* bs, int tree_num);

// Dump VLC table contents for debugging
void bink_vlc_dump_table(int tree_num);

#ifdef __cplusplus
}
#endif

#endif // BINK_VLC_H
