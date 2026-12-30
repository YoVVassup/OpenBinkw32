#pragma once
// ============================================================================
// bink_bitstream.h — Bitstream reader for Bink video/audio decoding
//
// Based on reverse engineering of binkw32_1.0q.dll (Hex-Rays decompilation).
// Provides bit-level and byte-level reading from file or memory buffer.
//
// The Bink format uses a bitstream reader that can operate in two modes:
// 1. File mode: reads from HANDLE with buffered I/O
// 2. Memory mode: reads from a memory-mapped buffer
//
// Key features:
// - Bit-accurate reading (arbitrary bit counts)
// - Seek to absolute/relative positions
// - Background I/O prefetching
// - Thread-safe with interlocked operations
// ============================================================================

#ifndef BINK_BITSTREAM_H
#define BINK_BITSTREAM_H

#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

// ============================================================================
// I/O state structure — 204 bytes (orig memset(a1, 0, 0xCC) in the init).
// Offsets mirror binkw32_1.0q sub_100011B0 (init), sub_10001270 (read),
// sub_10001320 (read_block), sub_10001660 (align), sub_100016C0 (setup),
// sub_10001740 (close), sub_100017A0 (prefetch), sub_100015D0 (throttle).
// ============================================================================

typedef struct {
    // [0-5] +0..+23 — vtable slots (orig a1[0..5])
    DWORD (__stdcall *read)(void* state, int8_t* seekPos, void* buffer, DWORD size);
    DWORD (__stdcall *read_block)(void* state, int reserved, int8_t* seekPos,
                                  void* buffer, DWORD size);
    unsigned int (__stdcall *align)(void* state, int size);
    int (__stdcall *setup)(void* state, void* bufAddr, unsigned int bufSize,
                           int readAhead, int speed);
    DWORD (__stdcall *prefetch)(void* state);
    int (__stdcall *close)(void* state);

    DWORD serviceArg;       // +24: HBINK serviced while the IO waits
    DWORD eofFlag;          // +28: short ReadFile seen
    DWORD inReadFlag;       // +32: 1 while inside ReadFile
    DWORD prefetchedBytes;  // +36
    DWORD prefetchFlag;     // +40: selects the prefetch timing bucket
    DWORD readTimeTotal;    // +44
    DWORD readBlockTime;    // +48: read_block elapsed accumulator
    DWORD prefetchTimeA;    // +52
    DWORD prefetchTimeB;    // +56
    DWORD bufferSize;       // +60: page-truncated ring size
    DWORD peakUnread;       // +64: high-water mark of unread
    DWORD available;        // +68
    DWORD unread;           // +72: bytes staged in the ring
    HANDLE hFile;           // +76
    DWORD filePos;          // +80: logical file position
    DWORD lastReadPos;      // +84: position after the last read/seek
    DWORD bufReadPtr;       // +88: ring read cursor
    DWORD bufRemaining;     // +92
    int8_t lock;            // +96: interlocked byte lock (pad to +100)
    DWORD lockCount;        // +100: waiters spin here servicing serviceArg
    DWORD bufStart;         // +104: ring base address
    DWORD bufEnd;           // +108
    DWORD bufPtr;           // +112: prefetch write address
    DWORD noClose;          // +116: 1 = borrowed handle (0x800000 mode)
    DWORD baseOffset;       // +120: added to every absolute seek
    DWORD readAhead;        // +124
    DWORD speed;            // +128: bytes/ms throttle (0 = off)
    DWORD throttleDebt;     // +132
    DWORD reserved[17];     // +136..+203 (orig zeroes through +203)
} BINKIO_STATE;

#ifdef __cplusplus
static_assert(sizeof(BINKIO_STATE) == 204, "orig I/O state is 0xCC bytes");
static_assert(offsetof(BINKIO_STATE, hFile) == 76, "handle must live at +76");
static_assert(offsetof(BINKIO_STATE, lock) == 96, "byte lock must live at +96");
static_assert(offsetof(BINKIO_STATE, lockCount) == 100, "lockCount must live at +100");
static_assert(offsetof(BINKIO_STATE, baseOffset) == 120, "seek base must live at +120");
static_assert(offsetof(BINKIO_STATE, throttleDebt) == 132, "throttle debt must live at +132");
#else
_Static_assert(sizeof(BINKIO_STATE) == 204, "orig I/O state is 0xCC bytes");
_Static_assert(offsetof(BINKIO_STATE, hFile) == 76, "handle must live at +76");
_Static_assert(offsetof(BINKIO_STATE, lock) == 96, "byte lock must live at +96");
_Static_assert(offsetof(BINKIO_STATE, lockCount) == 100, "lockCount must live at +100");
_Static_assert(offsetof(BINKIO_STATE, baseOffset) == 120, "seek base must live at +120");
_Static_assert(offsetof(BINKIO_STATE, throttleDebt) == 132, "throttle debt must live at +132");
#endif

// ============================================================================
// Bitstream reader context
// ============================================================================

typedef struct {
    // Bit accumulator
    uint32_t bits;          // Current bit accumulator (up to 32 bits)
    int bitCount;           // Number of valid bits in accumulator

    // I/O state
    BINKIO_STATE* io;       // I/O state pointer

    // Byte-level state
    uint8_t* buffer;        // Current buffer position
    int bufferRemaining;    // Bytes remaining in current buffer

    // File position
    uint32_t filePos;       // Current position in file

    // Total bits consumed (for alignment tracking)
    int totalBitsRead;

    // Total bits in buffer (for bounds checking)
    int totalBits;

    // Error flag: set when buffer is exhausted
    int error;
} BINKBITSTREAM;

// ============================================================================
// Initialization
// ============================================================================

// Initialize I/O state (orig sub_100011B0)
// io: state to zero (204 bytes) and wire up
// filename: path to file (or a HANDLE when flags & 0x800000)
// flags: 0x800000 = filename is really a HANDLE (borrowed, never closed)
// Returns: 1 on success, 0 on failure
int bink_io_init(BINKIO_STATE* io, const char* filename, uint32_t flags);

// ============================================================================
// Bit-level reading
// ============================================================================

// Read a single bit
int bink_bs_read_bit(BINKBITSTREAM* bs);

// Read N bits (1-32)
uint32_t bink_bs_read_bits(BINKBITSTREAM* bs, int count);

static inline uint32_t bink_bs_read_bits_fast(BINKBITSTREAM* bs, int count) {
    if (count <= 0) return 0;
    if (!bs->error && count < 32 && bs->bitCount >= count) {
        uint32_t r = bs->bits & ((1u << count) - 1);
        bs->bits >>= count;
        bs->bitCount -= count;
        bs->totalBitsRead += count;
        return r;
    }
    return bink_bs_read_bits(bs, count);
}

static inline int bink_bs_read_bit_fast(BINKBITSTREAM* bs) {
    if (bs->error) return 0;
    if (bs->bitCount <= 0) return bink_bs_read_bit(bs);
    int bit = bs->bits & 1;
    bs->bits >>= 1;
    bs->bitCount--;
    bs->totalBitsRead++;
    return bit;
}

// Peek at next N bits without consuming
uint32_t bink_bs_peek_bits(BINKBITSTREAM* bs, int count);

// Skip N bits
void bink_bs_skip(BINKBITSTREAM* bs, int count);

// Read signed N-bit value
int32_t bink_bs_read_signed(BINKBITSTREAM* bs, int count);

// ============================================================================
// Byte-level reading
// ============================================================================

// Read a byte
uint8_t bink_bs_read_byte(BINKBITSTREAM* bs);

// Read 2 bytes (little-endian)
uint16_t bink_bs_read_u16(BINKBITSTREAM* bs);

// Read 4 bytes (little-endian)
uint32_t bink_bs_read_u32(BINKBITSTREAM* bs);

// ============================================================================
// Seek operations
// ============================================================================

// Seek to absolute position in file
void bink_bs_seek(BINKBITSTREAM* bs, uint32_t position);

// Align to next byte boundary
void bink_bs_align(BINKBITSTREAM* bs);

// Get number of bits remaining in bitstream
int bink_bs_bits_left(BINKBITSTREAM* bs);

// Get total number of bits read so far
int bink_bs_bits_read(BINKBITSTREAM* bs);

#ifdef __cplusplus
}
#endif

#endif // BINK_BITSTREAM_H
