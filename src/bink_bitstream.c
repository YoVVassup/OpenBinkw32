// ============================================================================
// bink_bitstream.c — Bitstream reader implementation
//
// Based on reverse engineering of binkw32_1.0q.dll (Hex-Rays decompilation).
// The I/O layer provides buffered file access with bit-level reading.
//
// Architecture from decompilation:
// - sub_40D040: I/O vtable initialization (creates 6 function pointers)
// - sub_40D100: Simple read (SeekFile + ReadFile)
// - sub_40D1B0: Read with seek, alignment, and buffering
// - sub_40D530: Page-aligned read (4KB boundary)
// - sub_40D590: Setup read buffer with configurable parameters
// - sub_40D680: Background prefetch read
// - sub_40D620: Close and cleanup
//
// I/O State Layout (from decompilation):
//   +0..+76:   vtable (6 pointers) + reserved
//   +76:       file handle (HANDLE)
//   +80:       current file position
//   +84:       last read position
//   +88:       buffer read pointer
//   +92:       buffer bytes remaining
//   +96:       lock (interlocked)
//   +100:      lock count
//   +104:      buffer start offset
//   +108:      buffer end offset (bufStart + bufSize)
//   +112:      buffer pointer (current read position)
//   +116:      bytes available from current position
//   +120:      file size
//   +124:      read-ahead limit
//   +128:      bytes per millisecond (speed)
// ============================================================================

#include "bink_bitstream.h"
#include <stdio.h>
#include <string.h>

// ============================================================================
// I/O vtable functions
// ============================================================================

// Simple read function (sub_40D100)
// Reads from file at specified position
static DWORD WINAPI bink_io_read(DWORD state, int8_t* seekPos, void* buffer, DWORD size) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;

    // Wait for any pending operations (simple spin)
    while (io->lockCount > 0) {
        Sleep(0);
    }

    // Seek if needed
    if (seekPos != (int8_t*)-1 && io->filePos != (DWORD)(intptr_t)seekPos) {
        SetFilePointer(io->hFile, (LONG)(intptr_t)seekPos, NULL, FILE_BEGIN);
        io->filePos = (DWORD)(intptr_t)seekPos;
    }

    // Read from file
    DWORD bytesRead = 0;
    ReadFile(io->hFile, buffer, size, &bytesRead, NULL);
    io->filePos += bytesRead;
    io->lastReadPos = io->filePos;

    return bytesRead;
}

// Close I/O (sub_40D620)
static int WINAPI bink_io_close(void* state, int release) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    if (!release && io->hFile != INVALID_HANDLE_VALUE) {
        CloseHandle(io->hFile);
    }
    return 0;
}

// Background prefetch (sub_40D680)
static DWORD WINAPI bink_io_prefetch(void* state) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    if (io->errorFlag) return 0;

    InterlockedIncrement(&io->lockCount);
    InterlockedIncrement8(&io->lock);

    if (io->lockCount == 1 && io->lock == 1) {
        if (io->available < 0x1000 || (io->readAhead - io->filePos) < 0x1000) {
            io->available = io->unread;
        } else {
            DWORD startTime = GetTickCount();
            io->errorFlag = 1;

            DWORD bytesRead = 0;
            ReadFile(io->hFile, (void*)io->bufPtr, 0x1000, &bytesRead, NULL);

            io->errorFlag = 0;
            if (bytesRead < 0x1000) {
                io->errorFlag = 1;
            }

            io->filePos += bytesRead;
            io->bufPtr += bytesRead;
            if (io->bufPtr >= io->bufEnd) {
                io->bufPtr = io->bufStart;
            }
            io->available -= bytesRead;
            io->unread += bytesRead;
            if (io->unread > io->bufferSize) {
                io->unread = io->bufferSize;
            }
        }
    }

    InterlockedDecrement8(&io->lock);
    InterlockedDecrement(&io->lockCount);
    return 0;
}

// ============================================================================
// I/O initialization (sub_40D040)
// ============================================================================

int bink_io_init(BINKIO_VTABLE* vtable, const char* filename, uint32_t flags) {
    memset(vtable, 0, sizeof(BINKIO_VTABLE));

    HANDLE hFile;

    if (flags & 0x800000) {
        // Use existing handle
        hFile = (HANDLE)(intptr_t)filename;
    } else {
        // Open file with shared read access
        hFile = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ,
                            NULL, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | 0x00800080, // sequential + no buffering
                            NULL);

        if (hFile == INVALID_HANDLE_VALUE) {
            // Retry with full sharing
            hFile = CreateFileA(filename, GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | 0x00800080,
                                NULL);
        }

        if (hFile == INVALID_HANDLE_VALUE) {
            return 0;
        }
    }

    // Store file handle in vtable slot [19] (offset 76 in state)
    // The vtable is actually a 132-byte state structure, not just 6 pointers
    // But for now we use a simpler approach

    // Set up function pointers
    vtable->read = bink_io_read;
    // Other functions left as NULL for now (can be implemented later)

    return 1;
}

// ============================================================================
// Bitstream reader
// ============================================================================

int bink_bs_read_bit(BINKBITSTREAM* bs) {
    if (bs->error) return 0;

    if (bs->bitCount <= 0) {
        // Refill accumulator from buffer
        if (bs->bufferRemaining < 0 || !bs->buffer) {
            bs->error = 1;
            return 0;
        }
        if (bs->bufferRemaining >= 4) {
            uint32_t val;
            memcpy(&val, bs->buffer, 4);
            bs->bits = val;
            bs->bitCount = 32;
            bs->buffer += 4;
            bs->bufferRemaining -= 4;
        } else if (bs->bufferRemaining > 0) {
            // Read byte by byte
            bs->bits = 0;
            for (int i = 0; i < 4 && bs->bufferRemaining > 0; i++) {
                bs->bits |= (uint32_t)(*bs->buffer) << (i * 8);
                bs->buffer++;
                bs->bufferRemaining--;
                bs->bitCount += 8;
            }
        } else {
            bs->error = 1;
            return 0;
        }
    }

    {
        int bit = bs->bits & 1;
        bs->bits >>= 1;
        bs->bitCount--;
        bs->totalBitsRead++;
        return bit;
    }
}

uint32_t bink_bs_read_bits(BINKBITSTREAM* bs, int count) {
    uint32_t result = 0;
    if (count <= 0) return 0;
    // Fast path: read directly from accumulator when enough bits available
    if (bs->bitCount >= count && !bs->error) {
        result = bs->bits & ((1u << count) - 1);
        bs->bits >>= count;
        bs->bitCount -= count;
        bs->totalBitsRead += count;
        return result;
    }
    // Slow path: read bit by bit (handles refill)
    for (int i = 0; i < count; i++) {
        result |= (uint32_t)bink_bs_read_bit(bs) << i;
    }
    return result;
}

uint32_t bink_bs_peek_bits(BINKBITSTREAM* bs, int count) {
    uint32_t savedBits = bs->bits;
    int savedCount = bs->bitCount;
    uint8_t* savedBuf = bs->buffer;
    int savedRemaining = bs->bufferRemaining;
    int savedTotalRead = bs->totalBitsRead;
    int savedError = bs->error;

    uint32_t result = bink_bs_read_bits(bs, count);

    bs->bits = savedBits;
    bs->bitCount = savedCount;
    bs->buffer = savedBuf;
    bs->bufferRemaining = savedRemaining;
    bs->totalBitsRead = savedTotalRead;
    bs->error = savedError;

    return result;
}

void bink_bs_skip(BINKBITSTREAM* bs, int count) {
    bink_bs_read_bits(bs, count);
}

int32_t bink_bs_read_signed(BINKBITSTREAM* bs, int count) {
    uint32_t val = bink_bs_read_bits(bs, count);
    // Sign extend
    if (val & (1 << (count - 1))) {
        val |= ~((1u << count) - 1);
    }
    return (int32_t)val;
}

uint8_t bink_bs_read_byte(BINKBITSTREAM* bs) {
    return (uint8_t)bink_bs_read_bits(bs, 8);
}

uint16_t bink_bs_read_u16(BINKBITSTREAM* bs) {
    uint16_t lo = bink_bs_read_byte(bs);
    uint16_t hi = bink_bs_read_byte(bs);
    return lo | (hi << 8);
}

uint32_t bink_bs_read_u32(BINKBITSTREAM* bs) {
    uint32_t lo = bink_bs_read_u16(bs);
    uint32_t hi = bink_bs_read_u16(bs);
    return lo | (hi << 16);
}

void bink_bs_seek(BINKBITSTREAM* bs, uint32_t position) {
    // Reset bit accumulator
    bs->bits = 0;
    bs->bitCount = 0;

    // Seek in underlying I/O
    if (bs->io && bs->io->read) {
        // Reset buffer
        bs->bufferRemaining = 0;
        bs->filePos = position;
    }
}

void bink_bs_align(BINKBITSTREAM* bs) {
    int bitsToDiscard = bs->bitCount % 8;
    if (bitsToDiscard > 0) {
        bink_bs_skip(bs, bitsToDiscard);
    }
}

int bink_bs_bits_left(BINKBITSTREAM* bs) {
    if (bs->error) return 0;
    {
        int bits = bs->bitCount;
        if (bits < 0) bits = 0;
        return bits + bs->bufferRemaining * 8;
    }
}

int bink_bs_bits_read(BINKBITSTREAM* bs) {
    return bs->totalBitsRead;
}
