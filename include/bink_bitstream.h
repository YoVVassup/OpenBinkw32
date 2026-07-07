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

// ============================================================================
// I/O vtable — function pointers for I/O operations
// ============================================================================

typedef struct {
    // Read bytes from current position (with seek if needed)
    DWORD (__stdcall *read)(DWORD state, int8_t* seekPos, void* buffer, DWORD size);
    // Read with seek and alignment
    int (__stdcall *read_block)(void* state, DWORD size, int8_t* seekPos,
                                 void** table, void* buffer, int readSize);
    // Align to page boundary
    unsigned int (__stdcall *align)(void* state, int size, int alignment);
    // Setup read buffer
    int (__stdcall *setup)(void* state, int size, int alignment,
                            unsigned int bufferSize, int readAhead, int speed);
    // Background read (prefetch)
    DWORD (__stdcall *prefetch)(void* state);
    // Close I/O
    int (__stdcall *close)(void* state, int release);
} BINKIO_VTABLE;

// ============================================================================
// I/O state structure (132 bytes, from decompilation)
// ============================================================================

typedef struct {
    // [0-5]: I/O vtable function pointers
    DWORD (__stdcall *read)(DWORD, int8_t*, void*, DWORD);
    DWORD (__stdcall *readBlock)(void*, DWORD, int8_t, void**, void*, int);
    DWORD (__stdcall *align)(void*, int, int);
    DWORD (__stdcall *setup)(void*, int, int, unsigned int, int, int);
    DWORD (__stdcall *prefetch)(void*);
    DWORD (__stdcall *close)(void*, int);

    // [6-18]: Reserved
    DWORD reserved[13];

    // [19]: File handle
    HANDLE hFile;

    // [20-27]: State fields
    DWORD errorFlag;       // +28: set to 1 on read error
    DWORD reserved2[7];    // +32..+56

    // [15]: Buffer size
    DWORD bufferSize;      // +60: read buffer size (e.g. 65536)

    // [17]: Available bytes
    DWORD available;       // +68: bytes available in buffer

    // [18]: Unread bytes
    DWORD unread;          // +72: bytes in buffer not yet consumed

    // [19]: File handle (duplicate for vtable access)
    HANDLE hFile2;         // +76: file handle

    // [20-21]: File position tracking
    DWORD filePos;         // +80: current logical position
    DWORD lastReadPos;     // +84: position after last read

    // [22]: Lock counter
    int8_t lock;           // +96: interlocked lock for thread safety
    DWORD lockCount;       // +100: lock count (spin while > 0)

    // [25-29]: Read buffer management
    DWORD bufStart;        // +100: buffer start position
    DWORD bufEnd;          // +104: buffer end position
    DWORD bufSize;         // +108: buffer size
    DWORD bufPtr;          // +112: current read pointer in buffer
    DWORD bufAvail;        // +116: bytes available from current position
    DWORD fileSize;        // +120: total file size
    DWORD readAhead;       // +124: read-ahead limit
    DWORD bytesPerMs;      // +128: bytes per millisecond (speed control)
} BINKIO_STATE;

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

// Initialize I/O vtable (sub_40D040)
// vtable: output vtable (6 function pointers)
// filename: path to file (or HANDLE if BINKFILEHANDLE flag)
// flags: open flags (0x800000 = use handle directly)
// Returns: 1 on success, 0 on failure
int bink_io_init(BINKIO_VTABLE* vtable, const char* filename, uint32_t flags);

// ============================================================================
// Bit-level reading
// ============================================================================

// Read a single bit
int bink_bs_read_bit(BINKBITSTREAM* bs);

// Read N bits (1-32)
uint32_t bink_bs_read_bits(BINKBITSTREAM* bs, int count);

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
