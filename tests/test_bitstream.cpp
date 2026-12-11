// ============================================================================
// test_bitstream.cpp — Tests for bitstream reader
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include <thread>
#include <vector>
#include "../include/bink_bitstream.h"

// ============================================================================
// Bit-level reading tests
// ============================================================================

TEST(Bitstream, ReadSingleBit) {
    // Create a memory buffer with known bits
    uint8_t data[4] = {0xA5, 0x00, 0x00, 0x00}; // 10100101 00000000 ...
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bs.bitCount = 0;

    // Read bits one at a time: 10100101
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 0
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 1
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 2
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 3
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 4
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 5
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 6
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 7
}

TEST(Bitstream, ReadMultipleBits) {
    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    // Read 8 bits = 0xFF
    uint32_t val = bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(val, 0xFFu);

    // Read next 8 bits = 0x00
    val = bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(val, 0x00u);
}

TEST(Bitstream, Read16Bits) {
    uint8_t data[4] = {0x34, 0x12, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint32_t val = bink_bs_read_bits(&bs, 16);
    EXPECT_EQ(val, 0x1234u);
}

TEST(Bitstream, Read32Bits) {
    uint8_t data[4] = {0x78, 0x56, 0x34, 0x12};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint32_t val = bink_bs_read_bits(&bs, 32);
    EXPECT_EQ(val, 0x12345678u);
}

TEST(Bitstream, ExhaustedLiveBufferRaisesError) {
    uint8_t data[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    EXPECT_EQ(bink_bs_read_bits(&bs, 32), 0xFFFFFFFFu);
    EXPECT_EQ(bs.bufferRemaining, 0);
    EXPECT_EQ(bs.error, 0);

    EXPECT_EQ(bink_bs_read_bit(&bs), 0);
    EXPECT_EQ(bs.error, 1);
    EXPECT_EQ(bink_bs_bits_left(&bs), 0);
}

TEST(Bitstream, PartialRefillExhaustionRaisesError) {
    uint8_t data[3] = {0x01, 0x02, 0x03};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 3;

    EXPECT_EQ(bink_bs_read_bits(&bs, 24), 0x030201u);
    EXPECT_EQ(bs.bufferRemaining, 0);
    EXPECT_EQ(bs.error, 0);

    EXPECT_EQ(bink_bs_read_bit(&bs), 0);
    EXPECT_EQ(bs.error, 1);
}

TEST(Bitstream, PeekBits) {
    uint8_t data[4] = {0xAA, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    // Peek at 4 bits
    uint32_t peeked = bink_bs_peek_bits(&bs, 4);
    EXPECT_EQ(peeked, 0x0Au); // 1010 = 0xA

    // State should not change
    EXPECT_EQ(bs.bitCount, 0);

    // Now actually read
    uint32_t read = bink_bs_read_bits(&bs, 4);
    EXPECT_EQ(read, 0x0Au);

    // Now peek again should get next 4 bits
    peeked = bink_bs_peek_bits(&bs, 4);
    EXPECT_EQ(peeked, 0x0Au); // 1010 = 0xA
}

TEST(Bitstream, ReadSigned) {
    uint8_t data[4] = {0x07, 0x00, 0x00, 0x00}; // 0111 = +7
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int32_t val = bink_bs_read_signed(&bs, 4);
    EXPECT_EQ(val, 7);

    // Read next 4 bits: 0000
    val = bink_bs_read_signed(&bs, 4);
    EXPECT_EQ(val, 0);

    // Sign bit set: 1111 sign-extends to -1 (the |~mask line)
    uint8_t neg[4] = {0x0F, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs2 = {0};
    bs2.buffer = neg;
    bs2.bufferRemaining = 4;
    EXPECT_EQ(bink_bs_read_signed(&bs2, 4), -1);
}

TEST(Bitstream, ReadU16) {
    uint8_t data[4] = {0x34, 0x12, 0xCD, 0xAB};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint16_t val = bink_bs_read_u16(&bs);
    EXPECT_EQ(val, 0x1234u);

    val = bink_bs_read_u16(&bs);
    EXPECT_EQ(val, 0xABCDu);
}

TEST(Bitstream, ReadU32) {
    uint8_t data[4] = {0x78, 0x56, 0x34, 0x12};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint32_t val = bink_bs_read_u32(&bs);
    EXPECT_EQ(val, 0x12345678u);
}

TEST(Bitstream, BufferRefill) {
    // 8 bytes: first 4 bytes = 0x00000001, second 4 bytes = 0x000000FF
    uint8_t data[8] = {0x01, 0x00, 0x00, 0x00,
                        0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 8;

    // Read all 32 bits from first block (forces refill)
    uint32_t val = bink_bs_read_bits(&bs, 32);
    EXPECT_EQ(val, 0x01u);

    // Read 8 bits from second block
    val = bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(val, 0xFFu);
}

TEST(Bitstream, Skip) {
    uint8_t data[4] = {0xAA, 0xBB, 0xCC, 0xDD};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_bs_skip(&bs, 16);

    uint16_t val = bink_bs_read_u16(&bs);
    EXPECT_EQ(val, 0xDDCCu);
}

TEST(Bitstream, Align) {
    uint8_t data[4] = {0x00, 0x00, 0x00, 0xFF};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_bs_read_bits(&bs, 3);
    printf("After 3 bits: bitCount=%d\n", bs.bitCount);

    bink_bs_align(&bs);
    printf("After align: bitCount=%d, %%8=%d\n", bs.bitCount, bs.bitCount % 8);
    EXPECT_EQ(bs.bitCount % 8, 0);
}

// ============================================================================
// bink_bs_bits_left / bink_bs_bits_read — exported (ordinals 85 / 84) and used
// as the refill guards all over bink_video_decoder.c.
// ============================================================================

TEST(Bitstream, BitsLeftStartsAtTheWholeBuffer) {
    uint8_t data[4] = {0xA5, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    EXPECT_EQ(bink_bs_bits_left(&bs), 32);
}

TEST(Bitstream, BitsLeftFollowsTheAccumulator) {
    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    EXPECT_EQ(bink_bs_read_bits(&bs, 8), 0xFFu);
    // The refill moved the 4 buffered bytes into the accumulator, then 8 were
    // consumed: 32 in the accumulator, 0 bytes left in the buffer.
    EXPECT_EQ(bink_bs_bits_left(&bs), 24);

    bink_bs_read_bits(&bs, 16);
    EXPECT_EQ(bink_bs_bits_left(&bs), 8);

    bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(bink_bs_bits_left(&bs), 0);
    EXPECT_EQ(bs.error, 0) << "an empty buffer is not an error";
}

TEST(Bitstream, BitsLeftIsZeroOnError) {
    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bs.error = 1;

    EXPECT_EQ(bink_bs_bits_left(&bs), 0);
}

TEST(Bitstream, BitsLeftClampsNegativeAccumulator) {
    BINKBITSTREAM bs = {0};
    bs.bitCount = -5;
    bs.bufferRemaining = 0;

    EXPECT_EQ(bink_bs_bits_left(&bs), 0);
}

TEST(Bitstream, BitsReadCountsEveryConsumedBit) {
    uint8_t data[8] = {0xFF, 0x00, 0x00, 0x00,
                       0x0F, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 8;

    EXPECT_EQ(bink_bs_bits_read(&bs), 0);
    bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(bink_bs_bits_read(&bs), 8);
    bink_bs_read_bits(&bs, 16);
    EXPECT_EQ(bink_bs_bits_read(&bs), 24);
    bink_bs_read_bit(&bs);
    EXPECT_EQ(bink_bs_bits_read(&bs), 25);

    // Peeking restores totalBitsRead along with the rest of the state.
    bink_bs_peek_bits(&bs, 4);
    EXPECT_EQ(bink_bs_bits_read(&bs), 25);
}

// ============================================================================
// Remaining public entry points of bink_bitstream.c
// ============================================================================

TEST(Bitstream, ReadByte) {
    uint8_t data[4] = {0xAB, 0xCD, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    EXPECT_EQ(bink_bs_read_byte(&bs), 0xABu);
    EXPECT_EQ(bink_bs_read_byte(&bs), 0xCDu);
    EXPECT_EQ(bink_bs_bits_read(&bs), 16);
}

static DWORD __stdcall StubIoRead(void*, int8_t*, void*, DWORD) { return 0; }

TEST(Bitstream, SeekWithIoResetsAccumulatorAndBuffer) {
    uint8_t data[4] = {0x11, 0x22, 0x33, 0x44};
    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    io.read = StubIoRead;

    BINKBITSTREAM bs = {0};
    bs.io = &io;
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bs.bits = 0xDEADBEEFu;
    bs.bitCount = 17;
    bs.filePos = 0;

    bink_bs_seek(&bs, 128);

    EXPECT_EQ(bs.bits, 0u);
    EXPECT_EQ(bs.bitCount, 0);
    EXPECT_EQ(bs.bufferRemaining, 0) << "an io-backed seek starts over";
    EXPECT_EQ(bs.filePos, 128u);
    EXPECT_EQ(bink_bs_bits_left(&bs), 0);
}

TEST(Bitstream, SeekWithoutIoKeepsBufferedBytes) {
    uint8_t data[4] = {0x11, 0x22, 0x33, 0x44};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bs.bits = 0x1234u;
    bs.bitCount = 8;

    bink_bs_seek(&bs, 64);

    EXPECT_EQ(bs.bits, 0u);
    EXPECT_EQ(bs.bitCount, 0);
    EXPECT_EQ(bs.bufferRemaining, 4) << "no io -> only the accumulator resets";
    EXPECT_EQ(bink_bs_bits_left(&bs), 32);
}

// ============================================================================
// I/O layer — orig sub_100011B0 / 1270 / 1320 / 1660 / 16C0 / 1740 / 17A0
// ============================================================================

static void MakeTempFilePath(char* out, const char* name) {
    GetTempPathA(MAX_PATH, out);
    strcat_s(out, MAX_PATH, name);
}

static uint8_t g_pattern[16384];

static void FillPattern(DWORD size) {
    for (DWORD i = 0; i < size; i++)
        g_pattern[i] = (uint8_t)(i * 3 + 17);
}

static bool WriteFileBytes(const char* path, const uint8_t* data, DWORD size) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data, size, &written, NULL);
    CloseHandle(h);
    return ok && written == size;
}

static bool ReadWholeFile(const char* path, uint8_t* data, DWORD size) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    BOOL ok = ReadFile(h, data, size, &got, NULL);
    CloseHandle(h);
    return ok && got == size;
}

static bool AllSlotsInstalled(const BINKIO_STATE& io) {
    return io.read && io.read_block && io.align && io.setup &&
           io.prefetch && io.close;
}

TEST(Bitstream, IoInitFailsForAMissingFile) {
    BINKIO_STATE io;
    memset(&io, 0xFF, sizeof(io));
    EXPECT_EQ(bink_io_init(&io, "C:\\nonexistent\\no_such_file.bik", 0), 0);
    EXPECT_EQ(io.read, (DWORD (__stdcall *)(void*, int8_t*, void*, DWORD))NULL)
        << "nothing may be installed when the open fails";
}

TEST(Bitstream, IoInitFromAnExistingHandle) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_init.bik");
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_NE(h, INVALID_HANDLE_VALUE);

    // 0x800000 = "the filename argument is really a HANDLE": no second handle
    // is created and io.close() must leave the caller's handle alone.
    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    EXPECT_EQ(bink_io_init(&io, (const char*)(intptr_t)h, 0x800000), 1);
    EXPECT_EQ(io.hFile, h);
    EXPECT_EQ(io.noClose, 1u) << "borrowed handles are marked at +116";
    EXPECT_EQ(io.baseOffset, 0u) << "fresh handle sits at offset 0";
    EXPECT_TRUE(AllSlotsInstalled(io)) << "all six vtable slots are wired";

    EXPECT_EQ(io.close(&io), (int)(intptr_t)((char*)&io + 96));
    DWORD flags = 0;
    EXPECT_TRUE(GetHandleInformation(h, &flags)) << "borrowed handle stays open";

    CloseHandle(h);
    DeleteFileA(path);
}

TEST(Bitstream, IoInitOpensAFileByName) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_init2.bik");
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_NE(h, INVALID_HANDLE_VALUE);
    CloseHandle(h);

    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    EXPECT_EQ(bink_io_init(&io, path, 0), 1);
    EXPECT_TRUE(AllSlotsInstalled(io));
    EXPECT_EQ(io.noClose, 0u);

    HANDLE owned = io.hFile;
    ASSERT_NE(owned, INVALID_HANDLE_VALUE);
    EXPECT_EQ(io.close(&io), (int)(intptr_t)((char*)&io + 96));
    DWORD flags = 0;
    EXPECT_FALSE(GetHandleInformation(owned, &flags))
        << "name-mode close() owns the handle";

    EXPECT_TRUE(DeleteFileA(path)) << "the handle is gone, the file deletes";
}

TEST(Bitstream, IoHandleModeBiasesSeeksByTheHandlesPosition) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_base.bik");
    FillPattern(64);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 64));

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_NE(h, INVALID_HANDLE_VALUE);
    ASSERT_EQ(SetFilePointer(h, 4, NULL, FILE_BEGIN), 4u)
        << "borrow the handle positioned inside the file";

    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, (const char*)(intptr_t)h, 0x800000), 1);
    EXPECT_EQ(io.baseOffset, 4u);

    uint8_t buf[8] = {0};
    EXPECT_EQ(io.read(&io, (int8_t*)0, buf, 8), 8u)
        << "logical seek 0 lands on physical offset 4";
    EXPECT_EQ(memcmp(buf, g_pattern + 4, 8), 0);
    EXPECT_EQ(io.filePos, 8u);
    EXPECT_EQ(io.lastReadPos, 8u);

    // seekPos == -1 keeps reading where the handle is.
    EXPECT_EQ(io.read(&io, (int8_t*)-1, buf, 4), 4u);
    EXPECT_EQ(memcmp(buf, g_pattern + 12, 4), 0);
    EXPECT_EQ(io.filePos, 12u);

    io.close(&io);
    CloseHandle(h);
    DeleteFileA(path);
}

TEST(Bitstream, IoSetupInstallsTheRingAndAlignRoundsToPages) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_setup.bik");
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_NE(file, INVALID_HANDLE_VALUE);
    CloseHandle(file);

    uint8_t ring[8192];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);

    int ret = io.setup(&io, ring, 0x1800, 0x10000, 0);
    EXPECT_EQ(ret, (int)(intptr_t)((char*)&io + 96));
    EXPECT_EQ(io.bufferSize, 0x1000u) << "buffer size is page-truncated";
    EXPECT_EQ(io.bufStart, (DWORD)(intptr_t)ring);
    EXPECT_EQ(io.bufReadPtr, (DWORD)(intptr_t)ring);
    EXPECT_EQ(io.bufPtr, (DWORD)(intptr_t)ring);
    EXPECT_EQ(io.bufEnd, (DWORD)(intptr_t)ring + 0x1000);
    EXPECT_EQ(io.bufRemaining, 0x1000u);
    EXPECT_EQ(io.unread, 0u);
    EXPECT_EQ(io.readAhead, 0x10000u);
    EXPECT_EQ(io.speed, 0u);

    EXPECT_EQ(io.align(&io, 100), 4096u);
    EXPECT_EQ(io.align(&io, 4096), 4096u);
    EXPECT_EQ(io.align(&io, 4097), 8192u);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoReadRefillsAvailableAfterEachRead) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_read.bik");
    FillPattern(8192);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 8192));

    uint8_t ring[4096];
    uint8_t buf[192];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);

    // readAhead(0x1010) - 64 < bufferSize(0x1000): the unclamped branch.
    ASSERT_EQ(io.setup(&io, ring, 0x1000, 0x1010, 0), (int)(intptr_t)((char*)&io + 96));
    EXPECT_EQ(io.read(&io, (int8_t*)0, buf, 64), 64u);
    EXPECT_EQ(memcmp(buf, g_pattern, 64), 0);
    EXPECT_EQ(io.filePos, 64u);
    EXPECT_EQ(io.available, 0x1010u - 64);

    // Deep seek: readAhead - filePos underflows past bufferSize -> clamp.
    EXPECT_EQ(io.read(&io, (int8_t*)8000, buf, 192), 192u);
    EXPECT_EQ(memcmp(buf, g_pattern + 8000, 192), 0);
    EXPECT_EQ(io.filePos, 8192u);
    EXPECT_EQ(io.available, 0x1000u) << "available clamps to bufferSize";

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoPrefetchFillsTheRingThenServesFromIt) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_pre.bik");
    FillPattern(8192);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 8192));

    uint8_t ring[8192];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 0), (int)(intptr_t)((char*)&io + 96));

    // First 4KB lands at the ring head.
    EXPECT_EQ(io.prefetch(&io), 4096u);
    EXPECT_EQ(io.filePos, 4096u);
    EXPECT_EQ(io.bufPtr, (DWORD)(intptr_t)ring + 4096);
    EXPECT_EQ(io.unread, 4096u);
    EXPECT_EQ(io.bufRemaining, 4096u);
    EXPECT_EQ(io.prefetchedBytes, 4096u);
    EXPECT_EQ(io.peakUnread, 4096u);
    EXPECT_EQ(io.eofFlag, 0u);

    // Second 4KB fills the ring and wraps the write cursor.
    EXPECT_EQ(io.prefetch(&io), 4096u);
    EXPECT_EQ(io.filePos, 8192u);
    EXPECT_EQ(io.bufPtr, (DWORD)(intptr_t)ring);
    EXPECT_EQ(io.unread, 8192u);
    EXPECT_EQ(io.bufRemaining, 0u);
    EXPECT_EQ(io.eofFlag, 0u);

    // Ring is full: the fast path just publishes what is already staged.
    EXPECT_EQ(io.prefetch(&io), 0u);
    EXPECT_EQ(io.available, 8192u);
    EXPECT_EQ(io.filePos, 8192u);

    io.close(&io);
    DeleteFileA(path);
}

// Service-side latch: when prefetchFlag was set before the read, the elapsed
// time must land in prefetchTimeB (bink_bitstream.c:317-318) instead of the
// default prefetchTimeA bucket.
TEST(Bitstream, IoPrefetchAccountsElapsedToTimeBWhenFlagLatched) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_pfb.bik");
    FillPattern(8192);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 8192));

    uint8_t ring[8192];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 0), (int)(intptr_t)((char*)&io + 96));

    io.prefetchFlag = 1;
    EXPECT_EQ(io.prefetch(&io), 4096u);
    EXPECT_EQ(io.prefetchTimeA, 0u) << "elapsed must not be attributed to bucket A";
    EXPECT_LE(io.prefetchTimeB, io.readTimeTotal);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoPrefetchStopsAtEofAndBlocksReadBlock) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_eof.bik");
    FillPattern(2048);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 2048));

    uint8_t ring[8192];
    uint8_t buf[32];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 0), (int)(intptr_t)((char*)&io + 96));

    EXPECT_EQ(io.prefetch(&io), 2048u) << "short read marks EOF at +28";
    EXPECT_EQ(io.eofFlag, 1u);
    EXPECT_EQ(io.filePos, 2048u);

    EXPECT_EQ(io.prefetch(&io), 0u) << "prefetch bails once EOF is latched";
    EXPECT_EQ(io.filePos, 2048u);

    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)-1, buf, 32), 0u)
        << "read_block refuses to start after EOF";

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoPrefetchYieldsWhenAnotherUserIsParked) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_cont.bik");
    FillPattern(8192);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 8192));

    uint8_t ring[8192];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 0), (int)(intptr_t)((char*)&io + 96));

    io.lockCount = 1;   // as if a background prefetch were parked on us
    EXPECT_EQ(io.prefetch(&io), (DWORD)-1);
    EXPECT_EQ(io.filePos, 0u) << "contention means no file movement";
    EXPECT_EQ(io.lockCount, 1u) << "only our own count is released; the parked "
                                   "user's stays";

    io.lockCount = 0;   // the "parked user" was just us; let close() pass
    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoPrefetchThrottlesAtTheConfiguredSpeed) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_slow.bik");
    FillPattern(8192);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 8192));

    uint8_t ring[8192];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    // speed = 2,000,000 bytes/ms: 4096 bytes cost ~2ms of pacing.
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 2000000), (int)(intptr_t)((char*)&io + 96));
    EXPECT_EQ(io.prefetch(&io), 4096u);
    EXPECT_EQ(io.speed, 2000000u);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoReadBlockWalksTheRingWindowAndFillsFromFile) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_rblk.bik");
    FillPattern(12288);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 12288));

    uint8_t ring[8192];
    uint8_t want[6000];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 0), (int)(intptr_t)((char*)&io + 96));
    ASSERT_EQ(io.prefetch(&io), 4096u);

    // Seek inside the buffered window: cursors slide, no syscalls.
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)2000, want, 100), 100u);
    EXPECT_EQ(memcmp(want, g_pattern + 2000, 100), 0);
    EXPECT_EQ(io.lastReadPos, 2100u);
    EXPECT_EQ(io.unread, 1996u);
    EXPECT_EQ(io.bufReadPtr, (DWORD)(intptr_t)ring + 2100);
    EXPECT_EQ(io.bufRemaining, 4096u + 2000 + 100);
    EXPECT_EQ(io.filePos, 4096u) << "no file movement on an in-window seek";

    // Seek behind the window: hard seek, ring dropped, file serves the rest.
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)0, want, 6000), 6000u);
    EXPECT_EQ(memcmp(want, g_pattern, 6000), 0);
    EXPECT_EQ(io.filePos, 6000u);
    EXPECT_EQ(io.lastReadPos, 6000u);
    EXPECT_EQ(io.unread, 0u);

    // Ring refill then the classic ring-then-file split.
    ASSERT_EQ(io.prefetch(&io), 4096u);
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)-1, want, 5000), 5000u);
    EXPECT_EQ(memcmp(want, g_pattern + 6000, 5000), 0);
    EXPECT_EQ(io.filePos, 11000u);
    EXPECT_EQ(io.lastReadPos, 11000u);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoReadBlockWrapsAroundTheRingEnd) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_ring.bik");
    FillPattern(12288);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 12288));

    uint8_t ring[8192];
    uint8_t want[4000];
    BINKIO_STATE io;
    // Small readAhead: the finalize clamp must keep the raw head-room.
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x3000, 0), (int)(intptr_t)((char*)&io + 96));

    ASSERT_EQ(io.prefetch(&io), 4096u);
    ASSERT_EQ(io.prefetch(&io), 4096u);   // ring full, write cursor wrapped to 0

    // Slide the read cursor near the physical end of the ring.
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)8000, want, 0), 0u)
        << "zero-length call only moves the cursors";
    EXPECT_EQ(io.bufReadPtr, (DWORD)(intptr_t)ring + 8000);
    EXPECT_EQ(io.lastReadPos, 8000u);
    EXPECT_EQ(io.unread, 192u);

    // Stage the tail of the file; the ring now spans the physical boundary.
    ASSERT_EQ(io.prefetch(&io), 4096u);
    EXPECT_EQ(io.filePos, 12288u);
    EXPECT_EQ(io.unread, 4288u);

    // One read crosses ring+8192: 192 bytes to the end, then 3808 from 0.
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)-1, want, 4000), 4000u);
    EXPECT_EQ(memcmp(want, g_pattern + 8000, 4000), 0)
        << "wrap copy serves stream[8000..12000) across the seam";
    EXPECT_EQ(io.bufReadPtr, (DWORD)(intptr_t)ring + 3808);
    EXPECT_EQ(io.lastReadPos, 12000u);
    EXPECT_EQ(io.unread, 288u);
    EXPECT_EQ(io.filePos, 12288u);
    // readAhead(0x3000) - 12000 = 288 raw head-room < bufferSize: the
    // unread+4096 > available override publishes what is actually staged.
    EXPECT_EQ(io.available, 288u);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoReadBlockSlidesCursorsAcrossTheRingBoundary) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_slide.bik");
    FillPattern(12288);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 12288));

    uint8_t ring[8192];
    uint8_t want[64];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 0), (int)(intptr_t)((char*)&io + 96));
    ASSERT_EQ(io.prefetch(&io), 4096u);
    ASSERT_EQ(io.prefetch(&io), 4096u);

    // Position inside the staged window (no file movement).
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)7000, want, 0), 0u);
    EXPECT_EQ(io.bufReadPtr, (DWORD)(intptr_t)ring + 7000);
    EXPECT_EQ(io.unread, 1192u);

    // Stage more data: the window now runs past the ring's physical end.
    ASSERT_EQ(io.prefetch(&io), 4096u);
    EXPECT_EQ(io.filePos, 12288u);
    EXPECT_EQ(io.unread, 5288u);

    // Slide past bufEnd: bufReadPtr wraps back into the ring's head.
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)9000, want, 0), 0u);
    EXPECT_EQ(io.bufReadPtr, (DWORD)(intptr_t)ring + 808)
        << "cursor wraps onto the staged tail from stream[8192..)";
    EXPECT_EQ(io.lastReadPos, 9000u);
    EXPECT_EQ(io.unread, 3288u);

    // Data under the wrapped cursor is stream[9000..), not stale bytes.
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)-1, want, 64), 64u);
    EXPECT_EQ(memcmp(want, g_pattern + 9000, 64), 0);
    EXPECT_EQ(io.bufReadPtr, (DWORD)(intptr_t)ring + 872);
    EXPECT_EQ(io.lastReadPos, 9064u);
    EXPECT_EQ(io.unread, 3224u);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoReadWaitsAndServicesWhileLockCountIsParked) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_wait.bik");
    FillPattern(64);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 64));

    static uint8_t fakeBink[8192];   // zeroed: BinkService no-ops on it
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);

    io.serviceArg = (DWORD)(intptr_t)fakeBink;
    io.lockCount = 1;
    std::thread clearer([&io]() {
        Sleep(30);
        InterlockedExchange((volatile LONG*)&io.lockCount, 0);
    });

    uint8_t buf[16] = {0};
    EXPECT_EQ(io.read(&io, (int8_t*)0, buf, 16), 16u)
        << "read resumes once the parked user lets go";
    EXPECT_EQ(memcmp(buf, g_pattern, 16), 0);

    clearer.join();
    io.close(&io);
    DeleteFileA(path);
}

// ============================================================================
// Memory-mapped I/O path (files >= 1MB)
// ============================================================================

static const DWORD kMappedSize = 2 * 1024 * 1024;

static void MakeMappedFile(const char* path) {
    std::vector<uint8_t> data(kMappedSize);
    for (DWORD i = 0; i < kMappedSize; i++) data[i] = (uint8_t)(i * 7 + 3);
    ASSERT_TRUE(WriteFileBytes(path, data.data(), kMappedSize));
}

TEST(Bitstream, IoSmallFileIsNotMapped) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_small.bik");
    FillPattern(4096);
    ASSERT_TRUE(WriteFileBytes(path, g_pattern, 4096));

    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    EXPECT_EQ(io.reserved[4], 0u) << "small files stay on the buffered path";
    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoMappedActivatesForLargeFile) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_mapped_act.bik");
    MakeMappedFile(path);

    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    EXPECT_EQ(io.reserved[4], 1u) << "large file should be memory-mapped";
    EXPECT_NE(io.reserved[0], 0u);
    EXPECT_NE(io.reserved[5], 0u);

    io.close(&io);
    EXPECT_EQ(io.reserved[4], 0u) << "close must clear the mapped flag";
    EXPECT_EQ(io.reserved[0], 0u) << "close must clear the view pointer";
    EXPECT_EQ(io.reserved[5], 0u) << "close must close the mapping handle";

    DeleteFileA(path);
}

TEST(Bitstream, IoMappedReadsCorrectBytes) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_mapped_read.bik");
    MakeMappedFile(path);

    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.reserved[4], 1u);

    uint8_t buf[1024];
    EXPECT_EQ(io.read(&io, (int8_t*)0, buf, 1024), 1024u);
    for (int i = 0; i < 1024; i++)
        EXPECT_EQ(buf[i], (uint8_t)(i * 7 + 3));
    EXPECT_EQ(io.filePos, 1024u);
    EXPECT_EQ(io.lastReadPos, 1024u);

    // continue reading without seek (seekPos == -1)
    EXPECT_EQ(io.read(&io, (int8_t*)-1, buf, 512), 512u);
    for (int i = 0; i < 512; i++)
        EXPECT_EQ(buf[i], (uint8_t)((1024 + i) * 7 + 3));
    EXPECT_EQ(io.filePos, 1536u);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoMappedSeek) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_mapped_seek.bik");
    MakeMappedFile(path);

    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.reserved[4], 1u);

    uint8_t buf[8];
    EXPECT_EQ(io.read(&io, (int8_t*)1000, buf, 8), 8u);
    for (int i = 0; i < 8; i++)
        EXPECT_EQ(buf[i], (uint8_t)((1000 + i) * 7 + 3));
    EXPECT_EQ(io.filePos, 1008u);
    EXPECT_EQ(io.lastReadPos, 1008u);

    // seek to end region
    EXPECT_EQ(io.read(&io, (int8_t*)(kMappedSize - 4), buf, 8), 4u)
        << "read past EOF returns only remaining bytes";
    EXPECT_EQ(io.filePos, kMappedSize);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoMappedReadBlockAndEof) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_mapped_rb.bik");
    MakeMappedFile(path);

    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.reserved[4], 1u);

    uint8_t buf[32];
    // read near EOF
    DWORD tail = kMappedSize - 10;
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)tail, buf, 32), 10u)
        << "read_block returns only remaining bytes at EOF";
    EXPECT_EQ(io.eofFlag, 1u) << "short read marks EOF";
    EXPECT_EQ(io.filePos, kMappedSize);

    // further read_block returns 0
    EXPECT_EQ(io.read_block(&io, 0, (int8_t*)-1, buf, 32), 0u);

    io.close(&io);
    DeleteFileA(path);
}

TEST(Bitstream, IoMappedBorrowedHandle) {
    char path[MAX_PATH];
    MakeTempFilePath(path, "bink_io_mapped_bh.bik");
    MakeMappedFile(path);

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_NE(h, INVALID_HANDLE_VALUE);

    BINKIO_STATE io;
    memset(&io, 0, sizeof(io));
    ASSERT_EQ(bink_io_init(&io, (const char*)(intptr_t)h, 0x800000), 1);
    // borrowed handle may or may not map depending on size; here it should map
    EXPECT_EQ(io.reserved[4], 1u);

    uint8_t buf[4];
    EXPECT_EQ(io.read(&io, (int8_t*)0, buf, 4), 4u);
    for (int i = 0; i < 4; i++)
        EXPECT_EQ(buf[i], (uint8_t)(i * 7 + 3));

    io.close(&io);
    // borrowed: handle stays open
    DWORD flags = 0;
    EXPECT_TRUE(GetHandleInformation(h, &flags));
    CloseHandle(h);
    DeleteFileA(path);
}
