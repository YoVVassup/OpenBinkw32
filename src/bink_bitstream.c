// ============================================================================
// bink_bitstream.c — Bitstream reader implementation
//
// Based on reverse engineering of binkw32_1.0q.dll (Hex-Rays decompilation).
// The I/O layer provides buffered file access with bit-level reading.
//
// Architecture from decompilation (orig image base 0x10000000):
// - sub_100011B0: I/O state init — memset(state, 0, 0xCC), opens the file
//                 (or borrows a HANDLE), installs all six vtable slots
// - sub_10001270: Simple read (lock, seek + baseOffset, ReadFile, available)
// - sub_10001320: Read with seek + ring refill + direct-file fallback
// - sub_100015D0: Speed throttle (bytes/ms debt accumulator at +132)
// - sub_10001660: Page-round a size (lock dance around the query)
// - sub_100016C0: Ring setup (+88/104/108/112/60/92/72/124/128)
// - sub_10001740: Close (skips CloseHandle for borrowed handles at +116)
// - sub_100017A0: Background prefetch read (4KB into the ring)
//
// State layout: see BINKIO_STATE in bink_bitstream.h (204 bytes, orig 0xCC).
// ============================================================================

#include "bink_bitstream.h"
#include "bink_log.h"
#include <stdio.h>
#include <string.h>

#ifndef BINK_NOINLINE
#if defined(_MSC_VER)
#define BINK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define BINK_NOINLINE __attribute__((noinline))
#else
#define BINK_NOINLINE
#endif
#endif

extern int __stdcall RADTimerRead(void);
extern void __stdcall BinkService(void* bink);

// ============================================================================
// I/O vtable functions
// ============================================================================

// The Windows SDK declares no 8-bit InterlockedIncrement/Decrement (only the
// LONG/LONGLONG forms plus InterlockedExchange8), so the byte counter runs
// as an exchange-CAS loop instead of the missing intrinsic.
static BINK_NOINLINE int8_t bink_lock_inc(volatile int8_t* lock) {
    int8_t old, next;
    do {
        old = *lock;
        next = (int8_t)(old + 1);
    } while (InterlockedExchange8(lock, next) != old);
    return next;
}

static BINK_NOINLINE int8_t bink_lock_dec(volatile int8_t* lock) {
    int8_t old, next;
    do {
        old = *lock;
        next = (int8_t)(old - 1);
    } while (InterlockedExchange8(lock, next) != old);
    return next;
}

// Orig pattern in every IO entry point: spin while a background prefetch is
// parked on the state, keeping the app's BINK alive through serviceArg (+24).
static BINK_NOINLINE void bink_io_wait(BINKIO_STATE* io) {
    while (io->lockCount) {
        Sleep(1);
        if (io->serviceArg) BinkService((void*)(intptr_t)io->serviceArg);
    }
}

// orig sub_100015D0 — pace IO at speed bytes/ms (+128) using the +132 debt.
static int bink_io_throttle(BINKIO_STATE* io, unsigned int bytes, int t0) {
    int target = (int)(1000ULL * bytes / io->speed);
    int now = RADTimerRead();
    int debt = t0 + target - now + (int)io->throttleDebt;
    io->throttleDebt = (DWORD)debt;
    if (debt > 0) {
        int v8;
        do {
            int v6, v7;
            do {
                Sleep(1);
                v6 = RADTimerRead();
                v7 = (int)io->throttleDebt;
            } while (v6 - now < v7);
            v8 = now - v6 + v7;
            now = v6;
            debt = v8;
            io->throttleDebt = (DWORD)v8;
        } while (v8 > 0);
    }
    return debt;
}

// Simple read function (orig sub_10001270)
static DWORD WINAPI bink_io_read(void* state, int8_t* seekPos, void* buffer, DWORD size) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    DWORD bytesRead = 0;
    DWORD avail;

    bink_lock_inc(&io->lock);

    // Memory-mapped path: serve bytes directly from the mapped view.
    if (io->reserved[4]) {
        const unsigned char* view = (const unsigned char*)(uintptr_t)io->reserved[0];
        unsigned long long fileSize = ((unsigned long long)io->reserved[3] << 32) | (unsigned long long)io->reserved[2];
        if (seekPos != (int8_t*)-1 && io->filePos != (DWORD)(intptr_t)seekPos) {
            io->filePos = (DWORD)(intptr_t)seekPos;
        }
        unsigned long long pos = (unsigned long long)io->baseOffset + io->filePos;
        if (pos < fileSize) {
            DWORD availBytes = (DWORD)(fileSize - pos);
            DWORD n = (size < availBytes) ? size : availBytes;
            if (n > 0) {
                memcpy(buffer, view + pos, n);
                bytesRead = n;
            }
        }
        io->filePos += bytesRead;
        io->lastReadPos = io->filePos;
        avail = io->readAhead - io->filePos;
        if (avail >= io->bufferSize) avail = io->bufferSize;
        io->available = avail;
        bink_lock_dec(&io->lock);
        return bytesRead;
    }

    bink_io_wait(io);

    // Seek if needed (absolute seeks are biased by the handle's base offset)
    if (seekPos != (int8_t*)-1 && io->filePos != (DWORD)(intptr_t)seekPos) {
        if (io->filePos > 0x01000000u || (DWORD)(intptr_t)seekPos > 0x01000000u) {
            BINK_LOG("  [io_read] seek %u -> %u\n", io->filePos, (DWORD)(intptr_t)seekPos);
            BINK_FFLUSH();
        }
        SetFilePointer(io->hFile, (LONG)((DWORD)(intptr_t)seekPos + io->baseOffset),
                       NULL, FILE_BEGIN);
        io->filePos = (DWORD)(intptr_t)seekPos;
    }

    ReadFile(io->hFile, buffer, size, &bytesRead, NULL);
    io->filePos += bytesRead;
    io->lastReadPos = io->filePos;

    avail = io->readAhead - io->filePos;
    if (avail >= io->bufferSize)
        avail = io->bufferSize;
    io->available = avail;

    bink_lock_dec(&io->lock);
    return bytesRead;
}

// Read with seek, ring refill, and direct-file fallback (orig sub_10001320)
static DWORD WINAPI bink_io_read_block(void* state, int reserved,
                                       int8_t* seekPos, void* buffer, DWORD size) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    DWORD total = 0;
    DWORD want = size;
    uint8_t* dst = (uint8_t*)buffer;
    int locked = 0;
    int t0, doneT;
    (void)reserved;

    if (io->eofFlag) return 0;

    // Memory-mapped path: serve the whole request from the mapped view.
    if (io->reserved[4]) {
        const unsigned char* view = (const unsigned char*)(uintptr_t)io->reserved[0];
        unsigned long long fileSize = ((unsigned long long)io->reserved[3] << 32) | (unsigned long long)io->reserved[2];
        if (seekPos != (int8_t*)-1 && io->lastReadPos != (DWORD)(intptr_t)seekPos) {
            io->filePos = (DWORD)(intptr_t)seekPos;
            io->lastReadPos = io->filePos;
        }
        unsigned long long pos = (unsigned long long)io->baseOffset + io->filePos;
        DWORD n = size;
        if (pos + n > fileSize) {
            if (pos >= fileSize) { io->eofFlag = 1; return 0; }
            n = (DWORD)(fileSize - pos);
            io->eofFlag = 1;
        }
        if (n > 0) memcpy(buffer, view + pos, n);
        io->filePos += n;
        io->lastReadPos = io->filePos;
        return n;
    }

    t0 = RADTimerRead();

    if (seekPos != (int8_t*)-1 && io->lastReadPos != (DWORD)(intptr_t)seekPos) {
        DWORD target = (DWORD)(intptr_t)seekPos;
        locked = 1;
        bink_lock_inc(&io->lock);
        bink_io_wait(io);
        // Hard seek unless the target is still covered by the buffered ring.
        // (A zero-size ring, e.g. the preload setup path, can never slide.)
        if (io->bufferSize == 0 || target <= io->lastReadPos ||
            target > io->filePos ||
            (target - io->lastReadPos) > io->unread) {
            // Outside the buffered window: hard seek and drop the ring.
            SetFilePointer(io->hFile, (LONG)(target + io->baseOffset), NULL, FILE_BEGIN);
            io->filePos = target;
            io->lastReadPos = target;
            io->bufRemaining = io->bufferSize;
            io->unread = 0;
            io->bufReadPtr = io->bufStart;
            io->bufPtr = io->bufStart;
        } else {
            // Inside the window: slide the ring cursors instead of seeking.
            DWORD delta = target - io->lastReadPos;
            io->lastReadPos = target;
            io->bufRemaining += delta;
            io->unread -= delta;
            io->bufReadPtr += delta;
            if (io->bufReadPtr > io->bufEnd)
                io->bufReadPtr -= io->bufferSize;
        }
    }

    for (;;) {
        if (io->unread) {
            DWORD n = io->unread;
            uint8_t* src;
            DWORD toEnd;
            if (n > want) n = want;
            src = (uint8_t*)(intptr_t)io->bufReadPtr;
            want -= n;
            io->lastReadPos += n;
            total += n;
            toEnd = io->bufEnd - (DWORD)(intptr_t)src;
            if (toEnd > n) {
                memmove(dst, src, n);
                dst += n;
                io->bufReadPtr += n;
                io->unread -= n;
                io->bufRemaining += n;
            } else {
                memmove(dst, src, toEnd);
                dst += toEnd;
                io->bufReadPtr = io->bufStart;
                n -= toEnd;
                io->unread -= toEnd;
                io->bufRemaining += toEnd;
                if (n) {
                    src = (uint8_t*)(intptr_t)io->bufReadPtr;
                    memmove(dst, src, n);
                    dst += n;
                    io->bufReadPtr += n;
                    io->unread -= n;
                    io->bufRemaining += n;
                }
            }
        }
        if (!want) break;
        if (locked) break;
        locked = 1;
        bink_lock_inc(&io->lock);
        bink_io_wait(io);
    }

    if (want) {
        DWORD n = 0;
        int t1 = RADTimerRead();
        int now;
        ReadFile(io->hFile, dst, want, &n, NULL);
        if (n < want) io->eofFlag = 1;
        io->filePos += n;
        io->lastReadPos += n;
        io->prefetchedBytes += n;
        total += n;
        if (io->speed) bink_io_throttle(io, n, t1);
        now = RADTimerRead();
        io->readTimeTotal += (DWORD)(now - t1);
        doneT = now;
    } else {
        doneT = RADTimerRead();
    }
    io->readBlockTime += (DWORD)(doneT - t0);

    {
        DWORD avail = io->readAhead - io->lastReadPos;
        if (avail >= io->bufferSize)
            avail = io->bufferSize;
        io->available = avail;
        if (io->unread + 4096 > io->available)
            io->available = io->unread;
    }

    if (locked)
        bink_lock_dec(&io->lock);
    return total;
}

// Page-round a size (orig sub_10001660)
static unsigned int WINAPI bink_io_align(void* state, int size) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    bink_lock_inc(&io->lock);
    bink_io_wait(io);
    bink_lock_dec(&io->lock);
    return ((unsigned int)size + 4095) >> 12 << 12;
}

// Ring setup (orig sub_100016C0)
static int WINAPI bink_io_setup(void* state, void* bufAddr, unsigned int bufSize,
                                int readAhead, int speed) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    unsigned int pageSize = bufSize >> 12 << 12;
    DWORD addr = (DWORD)(intptr_t)bufAddr;

    bink_lock_inc(&io->lock);
    bink_io_wait(io);
    io->bufStart = addr;
    io->bufReadPtr = addr;
    io->bufPtr = addr;
    io->bufEnd = addr + pageSize;
    io->bufferSize = pageSize;
    io->bufRemaining = pageSize;
    io->unread = 0;
    io->readAhead = (DWORD)readAhead;
    io->speed = (DWORD)speed;
    bink_lock_dec(&io->lock);
    return (int)(intptr_t)((char*)io + 96);
}

// Close I/O (orig sub_10001740): one argument; borrowed handles (+116) stay open.
static int WINAPI bink_io_close(void* state) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    bink_lock_inc(&io->lock);
    bink_io_wait(io);
    if (io->reserved[4]) {
        void* view = (void*)(uintptr_t)io->reserved[0];
        HANDLE hMap = (HANDLE)(uintptr_t)io->reserved[5];
        if (view) UnmapViewOfFile(view);
        if (hMap) CloseHandle(hMap);
        io->reserved[0] = io->reserved[2] = io->reserved[3] = 0;
        io->reserved[4] = 0;
        io->reserved[5] = 0;
    }
    if (!io->noClose)
        CloseHandle(io->hFile);
    bink_lock_dec(&io->lock);
    return (int)(intptr_t)((char*)io + 96);
}

// Background prefetch (orig sub_100017A0)
static DWORD WINAPI bink_io_prefetch(void* state) {
    BINKIO_STATE* io = (BINKIO_STATE*)state;
    DWORD result = 0;
    if (io->reserved[4]) return 0; // memory-mapped: no prefetch needed
    DWORD prefetchFlag = io->prefetchFlag;   // +40 read before locking
    int contended = 0;
    int bogus;
    bogus = (io->filePos > 0x01000000u);

    if (io->eofFlag) return 0;

    InterlockedIncrement((volatile LONG*)&io->lockCount);
    bink_lock_inc(&io->lock);

    if (io->lockCount == 1 && io->lock == 1) {
        if (io->bufRemaining < 0x1000 || (io->readAhead - io->filePos) < 0x1000) {
            if (bogus) {
                BINK_LOG("  [prefetch] skip (bufRem=%u readAhead-filePos=%u)\n",
                         io->bufRemaining, io->readAhead - io->filePos);
                BINK_FFLUSH();
            }
            io->available = io->unread;
        } else {
            DWORD n = 0;
            int t0 = RADTimerRead();
            io->inReadFlag = 1;
            ReadFile(io->hFile, (void*)(intptr_t)io->bufPtr, 0x1000, &n, NULL);
            io->inReadFlag = 0;
            if (n < 0x1000) io->eofFlag = 1;
            if (bogus) {
                BINK_LOG("  [prefetch] read n=%u eof=%u\n", n, io->eofFlag);
                BINK_FFLUSH();
            }
            io->prefetchedBytes += n;
            io->filePos += n;
            io->bufPtr += n;
            if (io->bufPtr >= io->bufEnd)
                io->bufPtr = io->bufStart;
            io->bufRemaining -= n;
            io->unread += n;
            if (io->unread > io->peakUnread)
                io->peakUnread = io->unread;
            if (io->speed) bink_io_throttle(io, n, t0);
            {
                DWORD elapsed = (DWORD)(RADTimerRead() - t0);
                io->readTimeTotal += elapsed;
                if (prefetchFlag || io->prefetchFlag)
                    io->prefetchTimeB += elapsed;
                else
                    io->prefetchTimeA += elapsed;
            }
            result = n;
        }
    } else {
        contended = 1;
        if (bogus) {
            BINK_LOG("  [prefetch] contended lock=%d cnt=%u\n", (int)io->lock, io->lockCount);
            BINK_FFLUSH();
        }
        result = (DWORD)-1;
    }

    bink_lock_dec(&io->lock);
    InterlockedDecrement((volatile LONG*)&io->lockCount);
    if (contended) Sleep(1);
    return result;
}

// ============================================================================
// I/O initialization (orig sub_100011B0)
// ============================================================================

int bink_io_init(BINKIO_STATE* io, const char* filename, uint32_t flags) {
    HANDLE hFile;

    memset(io, 0, sizeof(BINKIO_STATE));   // orig memset(a1, 0, 0xCC)

    if (flags & 0x800000) {
        // Borrowed handle: never closed (+116), seeks biased by its position
        hFile = (HANDLE)(intptr_t)filename;
        io->hFile = hFile;
        io->noClose = 1;
        io->baseOffset = (DWORD)SetFilePointer(hFile, 0, NULL, FILE_CURRENT);
    } else {
        hFile = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ,
                            NULL, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                            NULL);

        if (hFile == INVALID_HANDLE_VALUE) {
            // Retry with full sharing
            hFile = CreateFileA(filename, GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                                NULL);
        }

        if (hFile == INVALID_HANDLE_VALUE) {
            return 0;
        }
        io->hFile = hFile;
    }

    // Memory-map the file for direct reads (optimization for large files).
    // Falls back to ReadFile automatically if mapping fails. Only files >= 1MB
    // are mapped, so small fixtures keep the buffered/ring path (and its tests).
    {
        DWORD hi = 0;
        DWORD lo = GetFileSize(hFile, &hi);
        io->reserved[2] = lo;
        io->reserved[3] = hi;
        unsigned long long sz = (((unsigned long long)hi << 32) | (unsigned long long)lo);
        // Map only medium files: small ones keep the buffered path, and very
        // large ones (500-700 MB cutscenes) would exhaust the 32-bit address
        // space, so they stay on buffered I/O.
        if (sz >= (1u << 20) && sz <= (1u << 28)) {
            HANDLE hMap = CreateFileMappingA(hFile, NULL, PAGE_READONLY, hi, lo, NULL);
            if (hMap) {
                void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
                if (view) {
                    io->reserved[0] = (DWORD)(uintptr_t)view;
                    io->reserved[4] = 1;
                    io->reserved[5] = (DWORD)(uintptr_t)hMap;
                } else {
                    CloseHandle(hMap);
                }
            }
        }
    }

    // orig assigns all six slots before returning success
    io->read = bink_io_read;
    io->read_block = bink_io_read_block;
    io->align = bink_io_align;
    io->setup = bink_io_setup;
    io->prefetch = bink_io_prefetch;
    io->close = bink_io_close;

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
