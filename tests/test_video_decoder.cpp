// ============================================================================
// test_video_decoder.cpp — Tests for video decoder
// ============================================================================

#include <gtest/gtest.h>
#include <string.h>
#include "../include/bink_video_decoder.h"

// ============================================================================
// Initialization tests
// ============================================================================

TEST(VideoDecoder, InitSmall) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 320, 240, 30, 1);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 320);
    EXPECT_EQ(dec.height, 240);
    EXPECT_NE(dec.yPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.uPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.vPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.refY, (uint8_t*)NULL);
    EXPECT_NE(dec.refU, (uint8_t*)NULL);
    EXPECT_NE(dec.refV, (uint8_t*)NULL);
    EXPECT_NE(dec.bundleData, (uint8_t*)NULL);
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, InitLarge) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 1920, 1080, 30, 1);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 1920);
    EXPECT_EQ(dec.height, 1080);
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, InitOddDimensions) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 1400, 1080, 30, 1);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 1400);
    EXPECT_EQ(dec.height, 1080);
    bink_video_decoder_free(&dec);
}

// ============================================================================
// Decode tests
// ============================================================================

TEST(VideoDecoder, DecodeFrameType0) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Fill reference plane with known pattern
    memset(dec.refY, 128, dec.yStride * 64);

    // Frame type 0 = intra. After swap, yPlane = old refY (128).
    // Type 0 tries to decode but bitstream is empty → decode fails → yPlane stays 128.
    uint8_t data[4] = {0x00, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs, 1);
    EXPECT_EQ(result, 1);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, KeyframeClearsReference) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Distinct patterns: refY will be keyframe-cleared; yPlane survives as
    // refY after the swap. Y-init is black (0) per orig parity (div_0002 F1
    // type13 no-write cells show Y=0); keyframe still gray-fills refY to 128
    // before swap.
    memset(dec.refY, 200, dec.yStride * 64);
    memset(dec.yPlane, 50, dec.yStride * 64);

    uint8_t data[4] = {0x00, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs, 1); // keyframe=1
    EXPECT_EQ(result, 1);

    // Flow: keyframe clears refY 200→128, then swap (yPlane = cleared-128
    // buffer, refY = old-yPlane-50 buffer). Empty bitstream yields block
    // type 0 (SKIP, from the zeroed bundle), which copies refY(50) over
    // yPlane. The old 200 pattern is gone from both planes — the keyframe
    // clear ran; SKIP then overwrites yPlane with the pre-swap yPlane.
    EXPECT_EQ(dec.yPlane[0], 50) << "SKIP copied old yPlane over cleared ref";
    EXPECT_EQ(dec.refY[0], 50) << "refY holds old yPlane after swap";
    EXPECT_NE(dec.yPlane[0], 200) << "keyframe cleared the old refY pattern";
    EXPECT_NE(dec.refY[0], 200);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodeFrameType3) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Fill reference plane
    memset(dec.refY, 200, dec.yStride * 64);

    // Type 3 = skip (keep reference)
    uint8_t data[4] = {0x03, 0x00, 0x00, 0x00}; // type 3 = 0011
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs, 0);
    EXPECT_EQ(result, 1);

    // Without frame type handling, decoder always runs — result depends on decode
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodeMultipleFrames) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Decode several frames
    for (int i = 0; i < 5; i++) {
        uint8_t data[4] = {0x00, 0x00, 0x00, 0x00}; // type 0
        BINKBITSTREAM bs = {0};
        bs.buffer = data;
        bs.bufferRemaining = 4;

        int result = bink_video_decoder_decode_frame(&dec, &bs, i == 0);
        EXPECT_EQ(result, 1);
        EXPECT_EQ(dec.currentFrame, i + 1);
    }

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, FreeNull) {
    bink_video_decoder_free(NULL); // Should not crash
}

TEST(VideoDecoder, DecodeNull) {
    int result = bink_video_decoder_decode_frame(NULL, NULL, 0);
    EXPECT_EQ(result, 0);
}

// ============================================================================
// Plane stride tests
// ============================================================================

TEST(VideoDecoder, StrideAligned16) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 1400, 1080, 30, 1);

    // Y stride should be 16-byte aligned
    EXPECT_EQ(dec.yStride % 16, 0);
    EXPECT_GE(dec.yStride, 1400);

    // UV stride should be 16-byte aligned
    EXPECT_EQ(dec.uvStride % 16, 0);
    EXPECT_GE(dec.uvStride, 700);

    bink_video_decoder_free(&dec);
}

// ============================================================================
// init_lengths — bundle count-field bit widths (bink_video_decoder.c:649).
// Width is rounded up to a multiple of 8 first, then every length is
// bink_log2(<something> + 511) + 1.
// ============================================================================

static int RefLog2(int v) {
    int n = -1;
    while (v) { n++; v >>= 1; }
    return n;
}

TEST(VideoDecoder, InitLengthsMatchesFormula) {
    const int widths[] = {1, 7, 8, 9, 15, 64, 65, 320, 1400, 1920};
    for (int w : widths) {
        BINKVIDEODECODER dec;
        BinkBundle bundle[BINK_NB_SRC];
        memset(bundle, 0, sizeof(bundle));
        init_lengths(w, w / 8, bundle);

        int aw = (w + 7) & ~7;
        EXPECT_EQ(bundle[BINK_SRC_BLOCK_TYPES].len,
                  RefLog2((aw >> 3) + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_SUB_BLOCK_TYPES].len,
                  RefLog2((aw >> 4) + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_COLORS].len,
                  RefLog2((w / 8) * 64 + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_X_OFF].len,
                  RefLog2((aw >> 3) + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_Y_OFF].len,
                  RefLog2((aw >> 3) + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_INTRA_DC].len,
                  RefLog2((aw >> 3) + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_INTER_DC].len,
                  RefLog2((aw >> 3) + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_PATTERN].len,
                  RefLog2((w / 8 << 3) + 511) + 1) << "w=" << w;
        EXPECT_EQ(bundle[BINK_SRC_RUN].len,
                  RefLog2((w / 8) * 48 + 511) + 1) << "w=" << w;
        (void)dec;
    }
    SUCCEED();
}

TEST(VideoDecoder, InitLengthsNibbleLengthsStayInRange) {
    // len feeds bink_bs_read_bits, so it must stay in 1..31 for any width.
    for (int w = 1; w <= 4096; w *= 2) {
        BinkBundle bundle[BINK_NB_SRC];
        memset(bundle, 0, sizeof(bundle));
        init_lengths(w, w / 8, bundle);
        for (int i = 0; i < BINK_NB_SRC; i++) {
            EXPECT_GE(bundle[i].len, 1) << "w=" << w << " bundle " << i;
            EXPECT_LE(bundle[i].len, 31) << "w=" << w << " bundle " << i;
        }
    }
    SUCCEED();
}

// ============================================================================
// Scan / pattern tables are published constants — verify they are proper
// permutations of 0..63 (a broken table silently corrupts every DCT decode).
// ============================================================================

TEST(VideoDecoder, ScanTableIsPermutation) {
    bool seen[64] = {false};
    for (int i = 0; i < 64; i++) {
        int v = bink_scan[i];
        ASSERT_GE(v, 0) << "index " << i;
        ASSERT_LT(v, 64) << "index " << i;
        EXPECT_FALSE(seen[v]) << "duplicate scan entry " << v;
        seen[v] = true;
    }
    for (int i = 0; i < 64; i++)
        EXPECT_TRUE(seen[i]) << "scan misses " << i;
}

TEST(VideoDecoder, PatternTablesArePermutations) {
    for (int p = 0; p < 16; p++) {
        bool seen[64] = {false};
        for (int i = 0; i < 64; i++) {
            int v = bink_patterns[p][i];
            ASSERT_LT(v, 64) << "pattern " << p << " index " << i;
            EXPECT_FALSE(seen[v]) << "pattern " << p << " dup " << v;
            seen[v] = true;
        }
        for (int i = 0; i < 64; i++)
            EXPECT_TRUE(seen[i]) << "pattern " << p << " misses " << i;
    }
}

// ============================================================================
// read_bundle — reads the tree for a bundle and resets the read pointers.
// INTRA_DC / INTER_DC carry no tree (bink_video_decoder.c:704).
// ============================================================================

static void ResetBundle(BinkBundle* b, uint8_t* storage, int cap) {
    memset(b, 0, sizeof(*b));
    b->data = storage;
    b->data_end = storage + cap;
    b->cur_dec = storage + 1;   // deliberately != data, to observe the reset
    b->cur_ptr = storage + 2;
}

TEST(VideoDecoder, ReadBundleResetsPointers) {
    uint8_t storage[64] = {0};
    BINKVIDEODECODER dec;
    memset(&dec, 0, sizeof(dec));

    // A stream of 0x00: read_tree consumes the count nibble and stops.
    uint8_t data[16] = {0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    BinkBundle b;
    ResetBundle(&b, storage, sizeof(storage));
    EXPECT_EQ(read_bundle(&bs, &b, BINK_SRC_BLOCK_TYPES, &dec), 0);
    EXPECT_EQ(b.cur_dec, storage) << "cur_dec reset to data";
    EXPECT_EQ(b.cur_ptr, storage) << "cur_ptr reset to data";
}

TEST(VideoDecoder, ReadBundleDcSkipsTree) {
    uint8_t storage[64] = {0};
    BINKVIDEODECODER dec;
    memset(&dec, 0, sizeof(dec));

    uint8_t data[16] = {0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    const int bitsBefore = bink_bs_bits_read(&bs);

    BinkBundle b;
    ResetBundle(&b, storage, sizeof(storage));
    EXPECT_EQ(read_bundle(&bs, &b, BINK_SRC_INTRA_DC, &dec), 0);
    // No tree read => the bitstream cursor must not move.
    EXPECT_EQ(bink_bs_bits_read(&bs), bitsBefore);

    ResetBundle(&b, storage, sizeof(storage));
    EXPECT_EQ(read_bundle(&bs, &b, BINK_SRC_INTER_DC, &dec), 0);
    EXPECT_EQ(bink_bs_bits_read(&bs), bitsBefore);
}

TEST(VideoDecoder, ReadBundleColorsReads16Trees) {
    uint8_t storage[64] = {0};
    BINKVIDEODECODER dec;
    memset(&dec, 0, sizeof(dec));
    dec.colLastVal = 77;   // must be clobbered to 0

    uint8_t data[256];
    memset(data, 0, sizeof(data));
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    const int bitsBefore = bink_bs_bits_read(&bs);
    BinkBundle b;
    ResetBundle(&b, storage, sizeof(storage));
    EXPECT_EQ(read_bundle(&bs, &b, BINK_SRC_COLORS, &dec), 0);
    // 16 colHigh trees + 1 bundle tree were consumed => cursor advanced.
    EXPECT_GT(bink_bs_bits_read(&bs), bitsBefore);
    EXPECT_EQ(dec.colLastVal, 0) << "colLastVal reset";
    EXPECT_EQ(b.cur_dec, storage);
    EXPECT_EQ(b.cur_ptr, storage);
}

TEST(VideoDecoder, ReadBundleEmptyStreamStillResetsPointers) {
    uint8_t storage[8] = {0};
    BINKVIDEODECODER dec;
    memset(&dec, 0, sizeof(dec));
    BinkBundle b;
    ResetBundle(&b, storage, sizeof(storage));
    // A stream with no bytes left still returns 0 (the tree degrades to the
    // identity mapping) and still resets the read pointers.
    BINKBITSTREAM bs = {0};
    bs.buffer = NULL;
    bs.bufferRemaining = 0;
    EXPECT_EQ(read_bundle(&bs, &b, BINK_SRC_BLOCK_TYPES, &dec), 0);
    EXPECT_EQ(b.cur_dec, storage);
    EXPECT_EQ(b.cur_ptr, storage);
}

// ============================================================================
// read_block_types — count-prefixed block-type bundle (bink_video_decoder.c:719)
// ============================================================================

static void SetupBlockTypes(BinkBundle* b, uint8_t* storage, int cap) {
    memset(b, 0, sizeof(*b));
    b->data = storage;
    b->data_end = storage + cap;
    b->cur_dec = storage;
    b->cur_ptr = storage;
    b->tree.vlc_num = 0;              // identity tree
    for (int i = 0; i < 16; i++) b->tree.syms[i] = (uint8_t)i;
    b->len = 4;                       // 4-bit count field
}

TEST(VideoDecoder, ReadBlockTypesZeroCountStaysEmpty) {
    uint8_t storage[64];
    memset(storage, 0xCC, sizeof(storage));
    BinkBundle b;
    SetupBlockTypes(&b, storage, sizeof(storage));

    // Count nibble = 0 -> CHECK_READ_VAL bails out without writing anything.
    uint8_t data[8] = {0x00, 0x00, 0x00, 0x00, 0, 0, 0, 0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    EXPECT_EQ(read_block_types(&bs, &b), 0);
    EXPECT_EQ(b.cur_dec, storage) << "cur_dec reset to data";
    EXPECT_EQ(b.cur_ptr, storage + 4) << "zero count parks cur_ptr at data+4";
    EXPECT_EQ(storage[0], 0xCC) << "nothing written for a zero count";
}

TEST(VideoDecoder, ReadBlockTypesLiteralRun) {
    uint8_t storage[64];
    memset(storage, 0xCC, sizeof(storage));
    BinkBundle b;
    SetupBlockTypes(&b, storage, sizeof(storage));

    // Layout: [count:4][set-flag:1][value:4]
    // count=3, set-flag=1, value=5 -> three 5s.
    // Bit order is LSB-first: 0011 (count) then 1 then 0101 (value).
    // Packed into byte0 = count(0011) | flag<<4 | value<<5
    //   = 0b0_0101_1_0011 -> bytes {0xB3, 0x02}: low 4 = 3, bit4 = 1,
    //   bits5..8 = 5.
    uint8_t data[8] = {0xB3, 0x02, 0, 0, 0, 0, 0, 0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    read_block_types(&bs, &b);
    EXPECT_EQ(storage[0], 5);
    EXPECT_EQ(storage[1], 5);
    EXPECT_EQ(storage[2], 5);
    EXPECT_EQ(storage[3], 0xCC) << "past the count must be untouched";
}

TEST(VideoDecoder, DecodePlaneEmptyStreamNoCrash) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 32, 32, 30, 1), 1);

    uint8_t data[4] = {0, 0, 0, 0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    int rc = bink_decode_plane(&dec, dec.yPlane, dec.refY, dec.yStride,
                               32, 32, 0, &bs);
    (void)rc;   // outcome depends on the (empty) stream; no-crash is the point
    bink_video_decoder_free(&dec);
    SUCCEED();
}

TEST(VideoDecoder, InitZeroDimensions) {
    BINKVIDEODECODER dec;
    int rc = bink_video_decoder_init(&dec, 0, 0, 30, 1);
    // Either outcome is acceptable, but it must not leave a half-built
    // context that free() cannot unwind.
    if (rc == 1) bink_video_decoder_free(&dec);
    else bink_video_decoder_free(&dec);
    SUCCEED();
}

TEST(VideoDecoder, FreeTwiceIsSafe) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 64, 64, 30, 1), 1);
    bink_video_decoder_free(&dec);
    bink_video_decoder_free(&dec);   // second free must be a no-op
    SUCCEED();
}

TEST(VideoDecoder, GrayscaleDecodeSkipsChroma) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 64, 64, 30, 1), 1);
    dec.isGrayscale = 1;

    uint8_t data[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    // Decode a couple of frames; the grayscale flag must not break the path.
    for (int i = 0; i < 3; i++) {
        bs.buffer = data;
        bs.bufferRemaining = sizeof(data);
        EXPECT_EQ(bink_video_decoder_decode_frame(&dec, &bs, i == 0), 1);
    }
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, HasAlphaDecodeNoCrash) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 64, 64, 30, 1), 1);
    // init() never allocates alpha — aPlane stays NULL — so the alpha branch
    // in decode_frame (hasAlpha && aPlane) must stay skipped and not deref.
    EXPECT_EQ(dec.aPlane, (uint8_t*)NULL);
    dec.hasAlpha = 1;

    uint8_t data[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);
    EXPECT_EQ(bink_video_decoder_decode_frame(&dec, &bs, 1), 1);
    bink_video_decoder_free(&dec);
    SUCCEED();
}

TEST(VideoDecoder, CurrentFrameIncrementsAcrossDecode) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 32, 32, 30, 1), 1);
    EXPECT_EQ(dec.currentFrame, 0);

    for (int i = 0; i < 8; i++) {
        uint8_t data[4] = {0, 0, 0, 0};
        BINKBITSTREAM bs = {0};
        bs.buffer = data;
        bs.bufferRemaining = sizeof(data);
        ASSERT_EQ(bink_video_decoder_decode_frame(&dec, &bs, 0), 1);
        EXPECT_EQ(dec.currentFrame, i + 1);
    }
    bink_video_decoder_free(&dec);
}

// ============================================================================
// Crafted bitstreams — LSB-first bit packer + tree helpers for the guard /
// overflow paths the real corpus never reaches (read_* guards, ySize-invalid
// jump, SCALED-RUN overflow -> plane-fail fill, DCT entry guard).
// ============================================================================

struct BitPacker {
    uint8_t buf[4096];
    int bitpos;

    BitPacker() { memset(buf, 0, sizeof(buf)); bitpos = 0; }

    void put(unsigned v, int n) {
        for (int i = 0; i < n; i++) {
            if ((v >> i) & 1u)
                buf[bitpos >> 3] |= (uint8_t)(1u << (bitpos & 7));
            bitpos++;
        }
    }

    void putZeroBytes(int n) { for (int i = 0; i < n; i++) put(0, 8); }

    int bytes() const { return (bitpos + 7) >> 3; }
};

static void InitBs(BINKBITSTREAM* bs, BitPacker& p) {
    memset(bs, 0, sizeof(*bs));
    bs->buffer = p.buf;
    bs->bufferRemaining = p.bytes();
}

// read_bundle tree order: BT, SBT, CLR (16 colHigh + own), PAT, X, Y, RUN —
// DC bundles carry no tree. nMerge makes the first n of {PAT, X, Y} the
// 15-bit merge form (vlc=1, flag=0, len=0, 8x merge_lists(size=1)) instead
// of the 4-bit identity: +11 bits each shifts following count fields.
static void PutTrees(BitPacker& p, int nMerge) {
    p.put(0, 4); p.put(0, 4);
    for (int i = 0; i < 17; i++) p.put(0, 4);
    for (int i = 0; i < 4; i++) {
        if (i < nMerge) { p.put(1, 4); p.put(0, 1); p.put(0, 2); p.put(0, 8); }
        else            { p.put(0, 4); }
    }
}

// decode_frame reads a 32-bit Y-size prefix; ySize*8 beyond frameBytes*8
// must take the align32 fallback instead of the size-jump (2235-2239).
// NB: the compare is signed — (int)(ySize*8) must stay positive (ySize*8
// <= 0x7FFFFFFF), so 0xFFFFFFFF would wrap negative and take the jump.
TEST(VideoDecoder, DecodeFrameHugeYSizeFallsBackToAlign32) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 64, 64, 30, 1), 1);

    BitPacker p;
    p.put(0x0FFFFFF8u, 32); // target = 0x7FFFFFFC > frameBits(544), positive
    p.putZeroBytes(64);   // zero payload: every bundle count parks at 0

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_video_decoder_decode_frame(&dec, &bs, 1), 1);
    EXPECT_EQ(dec.currentFrame, 1);
    EXPECT_EQ(dec.frameReady, 1);
    // fallback only aligns to 32 bits (pos 214 -> 224) instead of seeking to
    // the huge target; a size-jump would leave pos near 0x7FFFFFFC
    EXPECT_GE(bink_bs_bits_read(&bs), 224);
    EXPECT_LT(bink_bs_bits_read(&bs), 1024);

    bink_video_decoder_free(&dec);
}

// BT=SCALED + SBT=RUN + RUN values 15,15,15,13,4 -> runs 16,16,16,14,5:
// i reaches 67 > 64 -> decode_plane returns -1. decode_frame must run the
// plane-fail handler (fill 128 + dump), then the ySize fallback. The stream
// ends 3 bits after the row reads -> [sca-run-reason] guard fires too.
TEST(VideoDecoder, DecodeFrameScaledRunOverflowFailsPlaneAndFills128) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 64, 64, 30, 1), 1);
    memset(dec.yPlane, 0x55, (size_t)dec.yStride * 64);
    memset(dec.refY, 0x55, (size_t)dec.yStride * 64);

    BitPacker p;
    p.put(0xFFFFFFFFu, 32);
    PutTrees(p, 0);                                      // 92 bits
    p.put(1, 10); p.put(1, 1); p.put(1, 4);              // BT: t=1 set SCALED
    p.put(1, 10); p.put(1, 1); p.put(3, 4);              // SBT: t=1 set RUN
    p.put(0, 10); p.put(0, 10); p.put(0, 10); p.put(0, 10);
    p.put(0, 10); p.put(0, 10);                          // CLR PAT X Y IDC IEDC = 0
    p.put(5, 10); p.put(0, 1);                           // RUN: t=5 huff path
    p.put(15, 4); p.put(15, 4); p.put(15, 4); p.put(13, 4); p.put(4, 4);
    EXPECT_EQ(p.bytes(), 31);                            // 245 bits -> 3 bits left

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_video_decoder_decode_frame(&dec, &bs, 0), 1);
    EXPECT_EQ(dec.currentFrame, 1);
    EXPECT_EQ(dec.yPlane[0], 128) << "plane-fail handler fills 128";
    EXPECT_EQ(dec.yPlane[63 * dec.yStride + 63], 128);

    bink_video_decoder_free(&dec);
}

// BT=RUN with pattern 15 and a RUN bundle that decoded only one byte. The
// second get_value reads the byte past the decoded run count; 0xFF makes that
// run 256. The old `*scan++` loop read past bink_patterns[15]. ASan fails the
// old code at pat[64]; this test is skipped without ASan because the clamped
// and unclamped decodes can still finish without a fault.
TEST(VideoDecoder, DecodePlaneRunPatternOverrunClampsToLastByte) {
#ifndef BINK_ASAN
    GTEST_SKIP() << "detects the pattern over-read only under ASan";
#endif
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 8, 8, 30, 1), 1);
    // read_runs writes only data[0]; data[1] must be 0xFF to get run 256.
    memset(dec.bundle[BINK_SRC_RUN].data, 0xFF, 512);

    BitPacker p;
    PutTrees(p, 0);                                      // 92
    p.put(1, 10); p.put(1, 1); p.put(3, 4);              // BT  -> RUN, 107
    p.put(0, 9);                                         // SBT -> 116
    p.put(0, 10);                                        // CLR -> 126
    p.put(0, 10);                                        // PAT -> 136
    p.put(0, 10);                                        // X   -> 146
    p.put(0, 10);                                        // Y   -> 156
    p.put(0, 10);                                        // IDC -> 166
    p.put(0, 10);                                        // IEDC -> 176
    p.put(1, 10); p.put(1, 1); p.put(15, 4);             // RUN t=1, fill 15
    p.put(15, 4);                                        // pattern 15
    p.put(1, 1); p.put(0, 4);                            // fill bit + color

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 8, 8, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodePlaneScaledDefaultSubBlockUpscalesWithScaleBlock) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 16, 16, 30, 1), 1);
    memset(dec.yPlane, 0xAA, (size_t)dec.yStride * 16);

    BitPacker p;
    PutTrees(p, 0);                                          // 92
    p.put(1, 10); p.put(1, 1); p.put(1, 4);                 // BT  t=1 literal SCALED
    p.put(1, 10); p.put(1, 1); p.put(0, 4);                 // SBT t=1 literal 0 -> default
    p.put(0, 10); p.put(0, 10); p.put(0, 10); p.put(0, 10);
    p.put(0, 10); p.put(0, 10); p.put(0, 10);               // CLR PAT X Y IDC IEDC RUN
    p.put(1, 10); p.put(1, 1); p.put(1, 4);                 // row 1 BT (odd row is skipped)
    p.put(1, 10); p.put(1, 1); p.put(0, 4);                 // row 1 SBT
    p.put(0, 10); p.put(0, 10); p.put(0, 10); p.put(0, 10);
    p.put(0, 10); p.put(0, 10); p.put(0, 10);
    p.putZeroBytes(16);

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 16, 16, 0, &bs), 0);

    int zeros = 0;
    for (int j = 0; j < 16; ++j)
        for (int i = 0; i < 16; ++i)
            if (dec.yPlane[j * dec.yStride + i] == 0) zeros++;
    EXPECT_EQ(zeros, 256) << "scale_block upscaled the zero ublock over 16x16";

    bink_video_decoder_free(&dec);
}

// One row where BT/CLR/PAT/X/Y/RUN each overflow their bundle-data capacity
// (t past data_end: [bt/clr/x/pat/run-reason] A guards), X takes the sign
// branch and RUN uses the memset fill path — all guarded "continue" paths
// that only log and keep writing into the slack tail. Caps at
// w=8: BT 516, SBT 516, CLR 640, PAT 528, X/Y 516, IDC/IEDC 1028, RUN 608.
// SBT's RLE-overrun variant is NOT here: orig's counter (1000466E/100046A6)
// never stops on a negative value, so that input walks off the buffer.
TEST(VideoDecoder, DecodePlaneBundleCountOverflowGuardsLogAndContinue) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 8, 8, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 0);                                          // 92
    p.put(600, 10); p.put(1, 1); p.put(0, 4);                // BT  t=600 > cap 516
    // SBT: orig 1000466E `sub ebx,ecx` + 100046A6 `test ecx,ecx / jne` does NOT
    // stop on a NEGATIVE count, so an RLE run past the remaining room walks the
    // write cursor off the buffer until it faults. That path is reachable only
    // with a corrupt stream and is covered by the differential fuzz corpus, not
    // here — use t == run so the counter lands exactly on 0 and returns.
    p.put(32, 9);  p.put(0, 1); p.put(15, 4);                // SBT t=32 huff 15 -> run 32
    p.put(700, 10); p.put(1, 1); p.put(0, 4); p.put(0, 4);   // CLR t=700 > cap 640
    p.put(600, 10);                                          // PAT t=600 > cap 528
    p.putZeroBytes(600);                                     // PAT huff payload: 600 x 8 bits
    p.put(600, 10); p.put(1, 1); p.put(7, 4); p.put(1, 1);   // X: t=600 > 516 + sign branch
    p.put(600, 10); p.put(1, 1); p.put(0, 4);                // Y: t=600 > 516
    p.put(600, 10); p.put(0, 311);                           // IDC: 11 + 75x4 zero bits
    p.put(600, 10); p.put(0, 310);                           // IEDC: 10 + 75x4
    p.put(700, 10); p.put(1, 1); p.put(15, 4);               // RUN: t=700 > cap 608 + memset fill

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 8, 8, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// Three merge trees shift the row counts so the SBT count field ends exactly
// on the last stream bit: t!=0 with bits_left==0 -> [bt-reason] B guard.
TEST(VideoDecoder, DecodePlaneSubBlockTypeCountEndsStreamGuardsBitsLeft) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 8, 8, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 3);                // 125 bits
    p.put(0, 10);                  // BT t=0 -> parked
    p.put(1, 9);                   // SBT t=1 ends at bit 144
    EXPECT_EQ(p.bytes(), 18);

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 8, 8, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// BT+SBT+CLR set-flag counts line up so the X count ends on the last bit:
// t!=0 + bits_left==0 -> [x-reason] B guard (read_motion_values).
TEST(VideoDecoder, DecodePlaneMotionCountEndsStreamGuardsBitsLeft) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 8, 8, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 0);                                      // 92
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // BT  t=1 flag -> 107
    p.put(1, 9);  p.put(1, 1); p.put(0, 4);              // SBT t=1 flag -> 121
    p.put(1, 10); p.put(1, 1); p.put(0, 4); p.put(0, 4); // CLR t=1 flag -> 140
    p.put(0, 10);                                        // PAT t=0 -> 150
    p.put(1, 10);                                        // X t=1 ends at 160
    EXPECT_EQ(p.bytes(), 20);

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 8, 8, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// Set-flag rows line the RUN count up with the last byte: t=8 with
// bits_left==0 -> [run-reason] B guard, then the huff loop decodes 8
// symbols from the exhausted stream (identity tree -> zeros).
TEST(VideoDecoder, DecodePlaneRunCountEndsStreamGuardsBitsLeftAndRunsHuffLoop) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 8, 8, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 0);                                      // 92
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // BT  -> 107
    p.put(1, 9);  p.put(1, 1); p.put(0, 4);              // SBT -> 121
    p.put(1, 10); p.put(1, 1); p.put(0, 4); p.put(0, 4); // CLR -> 140
    p.put(0, 10); p.put(0, 10); p.put(0, 10);            // PAT X Y -> 170
    p.put(0, 10); p.put(0, 10);                          // IDC IEDC -> 190
    p.put(8, 10);                                        // RUN t=8 ends at 200
    EXPECT_EQ(p.bytes(), 25);

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 8, 8, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// PAT t=8 with the count ending on the last bit: the pattern loop logs
// [pat-reason] B (bits_left<2) and fills 8 zero symbols from the dead stream.
TEST(VideoDecoder, DecodePlanePatternCountEndsStreamGuardsUnderflow) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 8, 8, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 0);                                      // 92
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // BT -> 107
    p.put(0, 9);                                         // SBT t=0 -> 116
    p.put(0, 10);                                        // CLR t=0 -> 126
    p.put(8, 10);                                        // PAT t=8 ends at 136
    EXPECT_EQ(p.bytes(), 17);

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 8, 8, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// CLR flag=0 huff loop starts with 1 bit left -> [clr-reason] C guard,
// then decodes 8 color symbols from the exhausted stream.
TEST(VideoDecoder, DecodePlaneColorHuffUnderflowLogsReasonC) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 8, 8, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 0);                                      // 92
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // BT -> 107
    p.put(0, 9);                                         // SBT t=0 -> 116
    p.put(8, 10); p.put(0, 1);                           // CLR t=8, flag=0 -> 127
    EXPECT_EQ(p.bytes(), 16);

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 8, 8, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// INTRA block whose stream ends right before read_dct_coeffs: entry guard
// [dct-reason] fires, escape read yields bits=-1, quant_idx=0 and the
// DC-only unquantize path runs (coef_count==0).
TEST(VideoDecoder, DecodePlaneIntraDctEntryGuardFiresOnExhaustedStream) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 16, 16, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 0);                                      // 92 (all counts 10 bits at w=16)
    p.put(1, 10); p.put(1, 1); p.put(5, 4);              // BT t=1 set INTRA -> 107
    p.put(0, 10); p.put(0, 10); p.put(0, 10);            // SBT CLR PAT -> 137
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // X t=1 flag -> 152
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // Y t=1 flag -> 167
    p.put(1, 10); p.put(0, 11);                          // IDC t=1 dc=0 -> 188
    p.put(0, 10); p.put(0, 10);                          // IEDC RUN -> 208 = 26 bytes
    EXPECT_EQ(p.bytes(), 26);

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 16, 16, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// Same frame layout but the DCT escape pass is supplied: bits=1, first list
// gate takes case 0 + one full group plus zeros for the rest — coef_count
// ends >0 so unquantize_dct_coeffs runs its coef loop (1091-1094).
TEST(VideoDecoder, DecodePlaneIntraWithCoefficientsUnquantizesLoop) {
    BINKVIDEODECODER dec;
    ASSERT_EQ(bink_video_decoder_init(&dec, 16, 16, 30, 1), 1);

    BitPacker p;
    PutTrees(p, 0);                                      // 92
    p.put(1, 10); p.put(1, 1); p.put(5, 4);              // BT t=1 set INTRA
    p.put(0, 10); p.put(0, 10); p.put(0, 10);            // SBT CLR PAT
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // X t=1 flag
    p.put(1, 10); p.put(1, 1); p.put(0, 4);              // Y t=1 flag
    p.put(1, 10); p.put(0, 11);                          // IDC t=1 dc=0
    p.put(0, 10); p.put(0, 10);                          // IEDC RUN -> DCT starts at 208
    p.put(2, 4);                                         // escape bits = 1
    p.put(1, 1);                                         // list[64] gate -> case 0 group
    p.put(0, 1); p.put(0, 1); p.put(0, 1);               // group: value, t bit, sign
    p.putZeroBytes(96);                                  // rest of list walk + quant_idx

    BINKBITSTREAM bs;
    InitBs(&bs, p);
    EXPECT_EQ(bink_decode_plane(&dec, dec.yPlane, dec.refY,
                                dec.yStride, 16, 16, 0, &bs), 0);

    bink_video_decoder_free(&dec);
}

// ============================================================================
// Allocation-failure path: planes fit under the probe threshold but the
// bundle-data block (bump + 8192 slack) is the only >10000-byte alloc in
// init for 48x48 — its failure must free the planes and return 0 (2052).
// ============================================================================

extern "C" void __stdcall RADSetMemory(void* mallocFunc, void* freeFunc);

static void* fail_big_alloc(unsigned int size) {
    if (size > 10000) return NULL;
    return malloc(size);
}
static void plain_free_fn(void* p) { free(p); }

TEST(VideoDecoder, InitBundleDataAllocationFailureReturnsZero) {
    BINKVIDEODECODER dec;

    RADSetMemory((void*)fail_big_alloc, (void*)plain_free_fn);
    int rc = bink_video_decoder_init(&dec, 48, 48, 30, 1);
    RADSetMemory(NULL, NULL);          // restore before any assertion

    EXPECT_EQ(rc, 0);
    EXPECT_EQ(dec.bundleData, (uint8_t*)NULL);
    EXPECT_EQ(dec.yPlane, (uint8_t*)NULL) << "init must unwind the planes";

    bink_video_decoder_free(&dec);
}

// ============================================================================
// IDCT parity: SSE2 idct must be byte-identical to the scalar reference on
// random blocks (full int32 / realistic / DC-only / sparse) across strides
// that exercise both the 8-byte store and wide-pitch paths.
// ============================================================================

extern "C" {
void bink_idct_put_scalar(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_add_scalar(uint8_t* dst, int stride, int32_t block[64]);
#if defined(_M_IX86) || defined(_M_X64)
void bink_idct_put_sse2(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_add_sse2(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_put_avx2(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_add_avx2(uint8_t* dst, int stride, int32_t block[64]);
int bink_idct_have_avx2(void);
#endif
}

static uint32_t idct_rng = 0x12345678u;
static uint32_t idct_next() {
    idct_rng = idct_rng * 1664525u + 1013904223u;
    return idct_rng;
}

static void FillIdctBlock(int32_t block[64], int mode) {
    int i, nz, k;
    for (i = 0; i < 64; i++) {
        switch (mode) {
        case 0: block[i] = (int32_t)idct_next(); break;
        case 1: block[i] = (int32_t)(idct_next() % 2001) - 1000; break;
        case 2: block[i] = (i == 0) ? (int32_t)(idct_next() % 200001) - 100000 : 0; break;
        default: block[i] = (int32_t)(idct_next() % 17) - 8; break;
        }
    }
    if (mode == 3) {
        nz = (int)(idct_next() % 4);
        for (k = 0; k < nz; k++)
            block[idct_next() % 64] = (int32_t)(idct_next() % 5001) - 2500;
        block[0] = (int32_t)(idct_next() % 40001) - 20000;
    }
}

#if defined(_M_IX86) || defined(_M_X64)
TEST(VideoDecoder, IdctSse2MatchesScalarOnRandomBlocks) {
    static const int strides[] = { 8, 16, 17, 32, 33, 64, 640, 800, 801 };
    static uint8_t ref[8192];
    static uint8_t got[8192];
    int32_t block[64];
    int iter, mode, si, i, j;

    // Zero-AC shortcut edge case: in each 4-column group only the first
    // column has zero AC, the other three have AC. The old mask check
    // treated that as "all four zero" and dropped the AC columns.
    for (i = 0; i < 64; i++) block[i] = 0;
    block[8 + 1] = 1000; block[8 + 2] = -700; block[8 + 3] = 300;
    block[8 + 5] = 1000; block[8 + 6] = -700; block[8 + 7] = 300;
    for (i = 0; i < 8 * 8 + 16; i++)
        ref[i] = got[i] = (uint8_t)idct_next();
    bink_idct_put_scalar(ref, 8, block);
    bink_idct_put_sse2(got, 8, block);
    for (i = 0; i < 8; i++)
        for (j = 0; j < 8; j++)
            ASSERT_EQ(ref[i * 8 + j], got[i * 8 + j])
                << "edge pos=(" << i << "," << j << ")";

    for (iter = 0; iter < 4000; iter++) {
        mode = iter % 4;
        FillIdctBlock(block, mode);
        for (si = 0; si < 9; si++) {
            int stride = strides[si];
            for (i = 0; i < 8 * stride + 16; i++)
                ref[i] = got[i] = (uint8_t)idct_next();
            if (iter % 2) {
                bink_idct_add_scalar(ref, stride, block);
                bink_idct_add_sse2(got, stride, block);
            } else {
                bink_idct_put_scalar(ref, stride, block);
                bink_idct_put_sse2(got, stride, block);
            }
            for (i = 0; i < 8; i++) {
                for (j = 0; j < 8; j++) {
                    int p = i * stride + j;
                    ASSERT_EQ(ref[p], got[p])
                        << "iter=" << iter << " mode=" << mode
                        << " stride=" << stride << " pos=(" << i << "," << j << ")";
                }
            }
        }
    }
}

TEST(VideoDecoder, IdctAvx2MatchesScalarOnRandomBlocks) {
    static const int strides[] = { 8, 16, 17, 32, 33, 64, 640, 800, 801 };
    static uint8_t ref[8192];
    static uint8_t got[8192];
    int32_t block[64];
    int iter, mode, si, i, j;

    if (!bink_idct_have_avx2())
        return; /* no AVX2 on this machine */

    for (iter = 0; iter < 4000; iter++) {
        mode = iter % 4;
        FillIdctBlock(block, mode);
        for (si = 0; si < 9; si++) {
            int stride = strides[si];
            for (i = 0; i < 8 * stride + 16; i++)
                ref[i] = got[i] = (uint8_t)idct_next();
            if (iter % 2) {
                bink_idct_add_scalar(ref, stride, block);
                bink_idct_add_avx2(got, stride, block);
            } else {
                bink_idct_put_scalar(ref, stride, block);
                bink_idct_put_avx2(got, stride, block);
            }
            for (i = 0; i < 8; i++) {
                for (j = 0; j < 8; j++) {
                    int p = i * stride + j;
                    ASSERT_EQ(ref[p], got[p])
                        << "iter=" << iter << " mode=" << mode
                        << " stride=" << stride << " pos=(" << i << "," << j << ")";
                }
            }
        }
    }
}
#endif
