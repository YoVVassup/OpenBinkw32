// ============================================================================
// bink_vlc.c — Bink video VLC table implementation
//
// Builds flat lookup tables from the static Bink code tables.
// Each tree has a 128-entry lookup table (7 bits max code length).
// For each possible 7-bit pattern, the table stores the decoded symbol
// and the number of bits consumed.
// ============================================================================

#include "bink_vlc.h"
#include <string.h>
#include <stdio.h>

// Static code data from Bink specification (public data)
// bink_tree_lens[i][s] = code length for symbol s in tree i
// bink_tree_bits[i][s] = code bits for symbol s in tree i (LSB-first)

static const uint8_t bink_tree_bits[16][16] = {
    { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
      0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F },
    { 0x00, 0x01, 0x03, 0x05, 0x07, 0x09, 0x0B, 0x0D,
      0x0F, 0x13, 0x15, 0x17, 0x19, 0x1B, 0x1D, 0x1F },
    { 0x00, 0x02, 0x01, 0x09, 0x05, 0x15, 0x0D, 0x1D,
      0x03, 0x13, 0x0B, 0x1B, 0x07, 0x17, 0x0F, 0x1F },
    { 0x00, 0x02, 0x06, 0x01, 0x09, 0x05, 0x0D, 0x1D,
      0x03, 0x13, 0x0B, 0x1B, 0x07, 0x17, 0x0F, 0x1F },
    { 0x00, 0x04, 0x02, 0x06, 0x01, 0x09, 0x05, 0x0D,
      0x03, 0x13, 0x0B, 0x1B, 0x07, 0x17, 0x0F, 0x1F },
    { 0x00, 0x04, 0x02, 0x0A, 0x06, 0x0E, 0x01, 0x09,
      0x05, 0x0D, 0x03, 0x0B, 0x07, 0x17, 0x0F, 0x1F },
    { 0x00, 0x02, 0x0A, 0x06, 0x0E, 0x01, 0x09, 0x05,
      0x0D, 0x03, 0x0B, 0x1B, 0x07, 0x17, 0x0F, 0x1F },
    { 0x00, 0x01, 0x05, 0x03, 0x13, 0x0B, 0x1B, 0x3B,
      0x07, 0x27, 0x17, 0x37, 0x0F, 0x2F, 0x1F, 0x3F },
    { 0x00, 0x01, 0x03, 0x13, 0x0B, 0x2B, 0x1B, 0x3B,
      0x07, 0x27, 0x17, 0x37, 0x0F, 0x2F, 0x1F, 0x3F },
    { 0x00, 0x01, 0x05, 0x0D, 0x03, 0x13, 0x0B, 0x1B,
      0x07, 0x27, 0x17, 0x37, 0x0F, 0x2F, 0x1F, 0x3F },
    { 0x00, 0x02, 0x01, 0x05, 0x0D, 0x03, 0x13, 0x0B,
      0x1B, 0x07, 0x17, 0x37, 0x0F, 0x2F, 0x1F, 0x3F },
    { 0x00, 0x01, 0x09, 0x05, 0x0D, 0x03, 0x13, 0x0B,
      0x1B, 0x07, 0x17, 0x37, 0x0F, 0x2F, 0x1F, 0x3F },
    { 0x00, 0x02, 0x01, 0x03, 0x13, 0x0B, 0x1B, 0x3B,
      0x07, 0x27, 0x17, 0x37, 0x0F, 0x2F, 0x1F, 0x3F },
    { 0x00, 0x01, 0x05, 0x03, 0x07, 0x27, 0x17, 0x37,
      0x0F, 0x4F, 0x2F, 0x6F, 0x1F, 0x5F, 0x3F, 0x7F },
    { 0x00, 0x01, 0x05, 0x03, 0x07, 0x17, 0x37, 0x77,
      0x0F, 0x4F, 0x2F, 0x6F, 0x1F, 0x5F, 0x3F, 0x7F },
    { 0x00, 0x02, 0x01, 0x05, 0x03, 0x07, 0x27, 0x17,
      0x37, 0x0F, 0x2F, 0x6F, 0x1F, 0x5F, 0x3F, 0x7F },
};

static const uint8_t bink_tree_lens[16][16] = {
    { 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4 },
    { 1, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5 },
    { 2, 2, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5 },
    { 2, 3, 3, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5 },
    { 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5 },
    { 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5 },
    { 2, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5 },
    { 1, 3, 3, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6 },
    { 1, 2, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6 },
    { 1, 3, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6 },
    { 2, 2, 3, 4, 4, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6 },
    { 1, 4, 4, 4, 4, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6 },
    { 2, 2, 2, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6 },
    { 1, 3, 3, 3, 6, 6, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7 },
    { 1, 3, 3, 3, 5, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7 },
    { 2, 2, 3, 3, 3, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 7 },
};

// ============================================================================
// Lookup table entry: symbol + code length
// ============================================================================

#define VLC_MAX_BITS 7
#define VLC_TABLE_SIZE (1 << VLC_MAX_BITS)

typedef struct {
    uint8_t symbol;
    uint8_t bits;
} VlcEntry;

static VlcEntry vlc_tables[16][VLC_TABLE_SIZE];
static int vlc_initialized = 0;

// ============================================================================
// Initialize VLC tables
// ============================================================================

void bink_vlc_init(void) {
    if (vlc_initialized) return;

    for (int t = 0; t < 16; t++) {
        // Fill lookup table
        for (int entry = 0; entry < VLC_TABLE_SIZE; entry++) {
            vlc_tables[t][entry].symbol = 0;
            vlc_tables[t][entry].bits = 0;
        }

        // For each symbol, fill all matching entries
        for (int s = 0; s < 16; s++) {
            int len = bink_tree_lens[t][s];
            int code = bink_tree_bits[t][s] & ((1 << len) - 1);

            // Fill all entries that match this code pattern
            int stride = 1 << len;
            for (int i = code; i < VLC_TABLE_SIZE; i += stride) {
                vlc_tables[t][i].symbol = (uint8_t)s;
                vlc_tables[t][i].bits = (uint8_t)len;
            }
        }
    }

    vlc_initialized = 1;
}

void bink_vlc_dump_table(int tree_num) {
    fprintf(stderr, "  VLC table %d: maxbits=%d\n", tree_num, bink_tree_lens[tree_num][15]);
    fprintf(stderr, "  bink_tree_bits[%d]: ", tree_num);
    for (int i = 0; i < 16; i++) fprintf(stderr, "%02X ", bink_tree_bits[tree_num][i]);
    fprintf(stderr, "\n  bink_tree_lens[%d]: ", tree_num);
    for (int i = 0; i < 16; i++) fprintf(stderr, "%d ", bink_tree_lens[tree_num][i]);
    fprintf(stderr, "\n  Lookup[0..31]: ");
    for (int i = 0; i < 32; i++)
        fprintf(stderr, "%d(%d) ", vlc_tables[tree_num][i].symbol, vlc_tables[tree_num][i].bits);
    fprintf(stderr, "\n");
}

// ============================================================================
// Decode one symbol from the bitstream using tree t
// ============================================================================

int bink_vlc_decode(BINKBITSTREAM* bs, int tree_num) {
    int maxbits = bink_tree_lens[tree_num][15];

    if (!bs->error && bs->bitCount >= maxbits) {
        uint32_t idx = bs->bits & ((1u << maxbits) - 1);
        VlcEntry e = vlc_tables[tree_num][idx & (VLC_TABLE_SIZE - 1)];
        bs->bits >>= e.bits;
        bs->bitCount -= e.bits;
        bs->totalBitsRead += e.bits;
        return e.symbol;
    }

    uint32_t peek = bink_bs_peek_bits(bs, maxbits);

    VlcEntry e = vlc_tables[tree_num][peek & (VLC_TABLE_SIZE - 1)];
    bink_bs_skip(bs, e.bits);
    return e.symbol;
}
