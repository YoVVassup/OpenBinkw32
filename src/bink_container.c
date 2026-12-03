// ============================================================================
// bink_container.c — Bink container format parser
//
// Parses the Bink file format according to:
// - wiki.multimedia.cx/index.php/Bink_Container
// - Bink 1.0p SDK headers
//
// Format layout:
//   44-byte header (BINKHDR)
//   Per-audio-track info (12 bytes each)
//   Frame index table ((numFrames+1) × 4 bytes)
//   Frame data (audio + video packets)
// ============================================================================

#include "binkw32.h"
#include "bink_log.h"
#include "bink_video_decoder.h"
#include "bink_memory.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// File I/O helpers
// ============================================================================

static int read_bytes(HBINK bink, void* buf, u32 size) {
    // Sequential container reads ride the I/O state (seekPos=-1 keeps the
    // position the previous read left behind — orig sub_10001270 style).
    // sub_10001270 does NOT tally +36/+44: those counters only ever see
    // read_block/prefetch traffic, so the old manual u[77]/u[79] accounting
    // is gone (it would corrupt the io fields now living at +308/+316).
    return bink->io.read(&bink->io, (int8_t*)-1, buf, size) == size;
}

// Orig error paths close the I/O state (hexrays LABEL_77: io->close), which
// skips CloseHandle for borrowed handles (+116). Only valid once
// bink_io_init succeeded (vtable non-NULL).
static void container_io_close(BINKSTRUCT* bink) {
    if (bink->io.read && bink->io.close)
        bink->io.close(&bink->io);
}

static int seek_set(void* handle, u32 offset) {
    return SetFilePointer(handle, offset, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER;
}

// ============================================================================
// CRC32 for .mix filename resolution (RA2 convention)
// ============================================================================

static BINK_NOINLINE u32 crc32_compute(const void* data, int len) {
    u32 crc = 0xFFFFFFFF;
    const u8* p = (const u8*)data;
    for (int i = 0; i < len; i++) {
        crc ^= p[i];
        for (int j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xEDB88320 & (-(s32)(crc & 1)));
    }
    return ~crc;
}

u32 BinkCRC32(const char* name) {
    char upper[256];
    int len = (int)strlen(name);
    if (len >= 256) len = 255;
    for (int i = 0; i < len; i++) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        upper[i] = c;
    }
    upper[len] = '\0';

    if (len & 3) {
        int mask = len & ~3;
        char pad = upper[mask];
        int padCount = 3 - (len & 3);
        for (int i = 0; i < padCount; i++)
            upper[len + i] = pad;
        upper[len + padCount] = '\0';
        len += padCount;
    }

    return crc32_compute(upper, len);
}

// ============================================================================
// Open Bink file
// ============================================================================

// Orig's dirty-map byte count (:14423): one byte per 16x16 cell, computed
// as (cw/8 * paddedH) >> 4 with u32 multiply semantics (the product wraps
// before the shift). Shared with the clear sites in binkw32.c so both stay
// on the allocation's size even for mutated header heights.
u32 bink_dirty_map_bytes(const BINKSTRUCT* bink) {
    const u32* u = (const u32*)bink;
    return (u[56] * u[52]) >> 4;
}

// Number of whole 16-pixel cell rows that fit in the allocated dirty map.
// u[52] can be far larger than bink_dirty_map_bytes()/u[56] when the u32
// multiply wraps (div_0017 height 0x9F0000F0: 108MB allocated but u[56]*rows
// reaches 3.3GB). GetRects, the decoder's marking loop and the masked blit
// must all stop at this bounds value, never at u[52]>>4.
static u32 bink_dirty_map_rows(const BINKSTRUCT* bink) {
    const u32* u = (const u32*)bink;
    u32 stride = u[56];
    return stride ? bink_dirty_map_bytes(bink) / stride : 0;
}

// Same row count as an int, capped so the pixel-space height GetRects
// derives from it (rows*16) still fits an int. The stride-based guard is
// unnecessary: rows*stride <= bink_dirty_map_bytes() <= 0x0FFFFFFF < INT_MAX,
// so (rows-1)*stride always fits as well.
int bink_dirty_map_rows_i(const BINKSTRUCT* bink) {
    u32 rows = bink_dirty_map_rows(bink);
    u32 cap = 0x07FFFFFFu;                  // rows*16 <= INT_MAX
    return rows > cap ? (int)cap : (int)rows;
}

static void container_free_track_columns(BINKSTRUCT* bink) {
    if (bink->TrackSizes) bink_free(bink->TrackSizes);
    if (bink->TrackIDs) bink_free(bink->TrackIDs);
    if (bink->TrackMaxSizes) bink_free(bink->TrackMaxSizes);
    bink->TrackSizes = NULL;
    bink->TrackIDs = NULL;
    bink->TrackMaxSizes = NULL;
}

int bink_container_open(BINKSTRUCT* bink, const char* filename, u32 flags) {
    HANDLE hFile = NULL;
    BINKHDR hdr;
    u32 headerSize;
    int useHandle = (flags & BINKFILEHANDLE) != 0;
    // Orig BinkOpen (hexrays :14325-14328): BINKFROMMEMORY treats the
    // filename argument as the caller's file image — no I/O state is ever
    // initialized, no handle exists, and every header byte is memcpy'd out
    // of the buffer. FileHandle stays NULL (orig +116 stays 0).
    int fromMem = (flags & BINKFROMMEMORY) != 0;
    const u8* mem = (const u8*)(const void*)filename;
    // Set when the track block was short but tolerated because NumTracks is
    // not a credible count (4*nt wrapped): the I/O is then parked at EOF by
    // that bogus block, so the frame-index read is short for the same reason.
    int bogusTrackBlock = 0;

    bink_log_init();

    if (fromMem) {
        bink->FileHandle = NULL;
        bink->UseHandle = 0;
        bink->HandleBaseOffset = 0;
    } else {
        // Orig BinkOpen tail (hexrays :14766-14773): the I/O state init runs
        // BEFORE the first byte is read — sub_100011B0 opens the file (or
        // borrows the BINKFILEHANDLE and records its current position as the
        // base offset at +120), then the header comes back through io->read.
        if (!bink_io_init(&bink->io, filename, flags)) {
            BinkSetError("Error opening file.");
            return 0;
        }

        hFile = bink->io.hFile;

        DWORD fileSize = GetFileSize(hFile, NULL);
        (void)fileSize;

        bink->FileHandle = hFile;
        bink->UseHandle = useHandle;
        // Borrowed handles: base = the position the game left us at (io init
        // recorded it); name opens start at 0.
        bink->HandleBaseOffset = bink->io.baseOffset;
    }

    // Read BIK marker from current position (game already positioned the handle)
    u32 marker = 0;
    if (fromMem) memcpy(&marker, mem, 4);
    else read_bytes(bink, &marker, 4);

    if (marker != 0x664B4942 && marker != 0x674B4942 &&
        marker != 0x684B4942 && marker != 0x694B4942) {

        BinkSetError("Not a Bink file.");
        container_io_close(bink);
        return 0;
    }

    // Read 40-byte BINKHDR (after the 4-byte marker)
    if (fromMem) {
        memcpy(&hdr, mem + 4, sizeof(BINKHDR));
    } else {
        // Orig reads marker+header as one 44-byte ReadHeader (hexrays
        // :14740) and IGNORES the return - a short file leaves the unread
        // tail as stack garbage. In this harness that tail is deterministic:
        // Frames stays non-zero while NumTracks/dims come out huge, so the
        // shared LABEL_76 alloc fails and open reports "Out of memory."
        // (verified 5/5 for every truncation length 4..43). Reproduce that
        // outcome directly instead of emulating uninit stack.
        if (!read_bytes(bink, &hdr, sizeof(BINKHDR))) {
            BinkSetError("Out of memory.");
            container_io_close(bink);
            return 0;
        }
    }

    // Orig (:14338-14341) — common to both open modes, checked before any
    // header field is consumed.
    if (hdr.NumFrames == 0) {
        BinkSetError("The file doesn't contain any compressed frames yet.");
        container_io_close(bink);
        return 0;
    }

    // Craft-libs bounds: cap hostile audio-track counts and picture sizes so
    // a mutated header cannot force a multi-GB allocation / overrun. These
    // limits (<=256 tracks, <=32767x32767) are far above any real Bink file,
    // so no valid file is rejected (verified against cmp8 on both fixtures).
    if (hdr.NumTracks > 256u) {
        BinkSetError("Out of memory.");
        container_io_close(bink);
        return 0;
    }
    if (hdr.Width > 32767u || hdr.Height > 32767u) {
        BinkSetError("Out of memory.");
        container_io_close(bink);
        return 0;
    }

    // Orig BinkOpen (Hex-Rays :14387-14729) derives old-format bits from the
    // MARKER, not the header Flags word: BIKf/BIKg -> flags |= 0x18000
    // (BINKOLDFRAMEFORMAT|BINKRBINVERT), BIKh -> flags |= 0x8000, BIKi ->
    // none; the file's own 0x18000 bits are masked off first (orig computes
    // v5 from open flags & header 0x20000 only). 0x10000 (RBINVERT) also
    // selects the non-swapped U/V bitstream order (FFmpeg swap_planes =
    // version >= 'h').
    hdr.Flags &= ~0x18000u;
    if (marker == 0x664B4942 || marker == 0x674B4942)
        hdr.Flags |= 0x18000;
    else if (marker == 0x684B4942)
        hdr.Flags |= 0x8000;

    

    // Store video info
    bink->Width = hdr.Width;
    bink->Height = hdr.Height;
    bink->NumFrames = hdr.NumFrames;
    bink->FrameRate = hdr.FrameRate;
    bink->FrameRateDiv = hdr.FrameRateDiv;
    // Orig keeps the header's largest-frame-size at handle+0xE8, NOT +0x2C
    // (+0x2C stays 0 on orig_x.dll for every file we dumped).
    bink->LargestFrameSize = 0;
    bink->NumTracks = hdr.NumTracks;
    bink->FileSize = hdr.Size + 8;
    bink->FrameNum = 0;
    bink->LastFrameNum = (u32)-1;
    // File header Flags: 0x100000 = alpha (BINKALPHA), 0x20000 = grayscale
    // (BINKGRAYSCALE — orig ExpandBink Hex-Rays :9119 skips U/V when set;
    // confirmed by official RAD SDK bink.h:475 "BINKGRAYSCALE 0x00020000L"),
    // 0x8000 = old frame format (BINKOLDFRAMEFORMAT, BIKf/g/h — no Y
    // size-prefix jump), scaling bits 28-31.
    // Orig stores hdr.Flags on the handle (+32); we repurpose the unused
    // BinkType field (0x24) so the orig-RE'd offsets stay untouched.
    bink->BinkType = hdr.Flags;
    // Orig BinkOpen also stores the *open* flags argument at handle+0x20
    // (BINKSTRUCT.OpenFlags). This is separate from the file-header Flags
    // and is what the track-select logic at 10008810..10008A62 reads.
    bink->OpenFlags = flags;
    ((u32*)bink)[147] = hdr.FrameRate;
    ((u32*)bink)[148] = hdr.FrameRateDiv;
    // hdr[4] duplicate frame count -> handle+0xEC (orig 10008138). Feeds the
    // 4*N2+4 push in bink_compute_mem(); lives in BINKSTRUCT._padA.
    ((u32*)bink)[59] = hdr.NumFrames2;

    // Geometry / track copies orig keeps in its handle at fixed offsets.
    // All values verified against orig_x.dll dumps of HIGH/bungie/ra2/NR.
    {
        u32* u = (u32*)bink;
        u32 cw = (((hdr.Width + 1u) >> 1) + 7u) & ~7u;
        u[45] = 0xFFFFFFFFu;                    // +0xB4  GetRects rect-count cache (orig +180; -1 = recompute)
        u[51] = (hdr.Width + 15u) & ~15u;       // +0xCC  padded width
        u[52] = (hdr.Height + 15u) & ~15u;      // +0xD0  padded height
        u[53] = u[51] >> 1;                     // +0xD4  padded width/2
        u[54] = u[52] >> 1;                     // +0xD8  padded height/2
        u[56] = cw >> 3;                        // +0xE0  cw/8
        // +0xE4 — same byte count the map allocation below uses. orig
        // stores (cw*ch)>>6 here; the two agree for every non-wrapping
        // geometry, and on wrapped ones the allocation is the safe bound
        // (h17: orig's u[57] is 46MB while 108MB is allocated).
        u[57] = bink_dirty_map_bytes(bink);
        u[58] = hdr.LargestFrame;               // +0xE8  largest frame size
        // u[60] (+0xF0) = hdr.NumTracks is covered by b->NumTracks, which now
        // lives at its orig offset instead of the vacated +0x34 slot.
        u[121] = hdr.Width;                     // +0x1E4
        u[122] = hdr.Height;                    // +0x1E8
    }

    // Calculate header size
    headerSize = 4 + sizeof(BINKHDR) + bink->NumTracks * 12;

    // Read audio track info.
    //
    // The track block is stored COLUMN-WISE (3 arrays of NumTracks u32),
    // not as interleaved 12-byte records:
    //   [0 .. NT-1]   max decoded size per track
    //   [NT .. 2NT-1] sample_rate (u16) | flags (u16)   bit12=DCT bit13=stereo
    //   [2NT .. 3NT)  track id per track
    // Verified on 93 real multi-track BIKs: only the column-major layout
    // produces sane sample rates (48000/22050/6200...); the interleave never
    // does. For NumTracks==1 both layouts coincide, which is why the old
    // interleaved reader worked on single-track files.
    if (bink->NumTracks > 0) {
        u32 nt = bink->NumTracks;
        // Orig (:14444-14465) carves exactly three 4*nt pool columns
        // (+496 max, +500 rate, +504 id) and points the reads at them —
        // three void io->read calls per column (:14469-14488), no scratch
        // copy exists. Allocate the three final arrays directly. The size
        // math is u32 exactly like orig's `4 * _DWORD` multiply: nt
        // 0x84000001 truncates to 0x10000004 (256MB), which is what orig
        // allocates too (an 8.8GB request would fail where orig succeeds).
        u32 colBytes = nt * 4;
        bink->TrackMaxSizes = (u32*)bink_malloc(colBytes);
        bink->TrackSizes = (u32*)bink_malloc(colBytes);
        bink->TrackIDs = (u32*)bink_malloc(colBytes);

        if (!bink->TrackSizes || !bink->TrackIDs || !bink->TrackMaxSizes) {
            // origref has exactly one OOM string ("Out of memory.",10037CA8)
            // reached from the shared LABEL_76 — every open alloc failure
            // reports it, no per-site messages exist in the original.
            BinkSetError("Out of memory.");
            container_free_track_columns(bink);
            container_io_close(bink);
            return 0;
        }
        if (fromMem) {
            // orig (:14460-14465): the memory open points +496/+500/+504 at
            // the three track columns inside the caller's buffer (column
            // layout identical to the on-disk block).
            memcpy(bink->TrackMaxSizes, mem + 44, colBytes);
            memcpy(bink->TrackSizes, mem + 44 + colBytes, colBytes);
            memcpy(bink->TrackIDs, mem + 44 + 2 * colBytes, colBytes);
        } else {
            // Three sequential reads for the track columns (orig hexrays
            // :14469-14488, column order max, rate, id).
            // Chunked reads (64 KiB) for each column, preserving the total
            // byte counts (gotMax/gotRate/gotId) and short-read semantics.
            u32 gotMax = 0, gotRate = 0, gotId = 0;
            {
                u8* _d = (u8*)bink->TrackMaxSizes;
                u32 _rem = colBytes;
                while (gotMax < colBytes && _rem > 0) {
                    u32 _c = _rem > 65536u ? 65536u : _rem;
                    u32 _g = bink->io.read(&bink->io, (int8_t*)-1, _d + gotMax, _c);
                    gotMax += _g;
                    if (_g != _c) break;
                    _rem -= _c;
                }
            }
            {
                u8* _d = (u8*)bink->TrackSizes;
                u32 _rem = colBytes;
                while (gotRate < colBytes && _rem > 0) {
                    u32 _c = _rem > 65536u ? 65536u : _rem;
                    u32 _g = bink->io.read(&bink->io, (int8_t*)-1, _d + gotRate, _c);
                    gotRate += _g;
                    if (_g != _c) break;
                    _rem -= _c;
                }
            }
            {
                u8* _d = (u8*)bink->TrackIDs;
                u32 _rem = colBytes;
                while (gotId < colBytes && _rem > 0) {
                    u32 _c = _rem > 65536u ? 65536u : _rem;
                    u32 _g = bink->io.read(&bink->io, (int8_t*)-1, _d + gotId, _c);
                    gotId += _g;
                    if (_g != _c) break;
                    _rem -= _c;
                }
            }
            int shortRead = gotMax != colBytes || gotRate != colBytes ||
                            gotId != colBytes;
            // A short read only proves truncation while NumTracks is a
            // credible count. When 4*nt wraps u32 (div_0015: 0x84000001 ->
            // 0x10000004) the field cannot be a track count at all, and orig
            // never inspects the read result: it parses three zero columns —
            // the fresh pool block — and opens. Do the same (zero-filling the
            // tail our malloc leaves uninitialised), so a bogus NumTracks
            // keeps the orig open/close behaviour instead of diverging at
            // open. Only a count whose 4*nt fits makes the missing block a
            // real truncation.
            if (shortRead && nt > 0x3FFFFFFFu) {
                if (gotMax != colBytes)
                    memset((u8*)bink->TrackMaxSizes + gotMax, 0, colBytes - gotMax);
                if (gotRate != colBytes)
                    memset((u8*)bink->TrackSizes + gotRate, 0, colBytes - gotRate);
                if (gotId != colBytes)
                    memset((u8*)bink->TrackIDs + gotId, 0, colBytes - gotId);
                bogusTrackBlock = 1;
            } else if (shortRead) {
                // The header promised NumTracks records the file does not
                // carry: fail instead of inventing tracks out of zeros.
                BinkSetError("Error reading audio track info.");
                container_free_track_columns(bink);
                container_io_close(bink);
                return 0;
            }
        }
        // Disk rate column: low16 = sample rate, high16 = flags; our
        // packed TrackSizes keeps the halves swapped (rate high). Bound the
        // walk by the slots actually allocated: when the u32 size above
        // truncated (nt=0x84000001), looping to nt would run off the block.
        {
            u32 slots = colBytes / 4;
            for (u32 i = 0; i < slots; i++) {
                u32 v = bink->TrackSizes[i];
                bink->TrackSizes[i] = (v & 0xFFFFu) << 16 | (v >> 16);
            }
        }
    }

    // Read frame index table.
    //
    // Guard against integer overflow / absurd counts (hostile input): a
    // NumFrames2 that wraps or asks for more than 256 MiB of index is not a
    // real frame count. Fail the open instead of attempting a huge alloc/read.
    u32 indexSize;
    if (hdr.NumFrames2 > 0x03FFFFFFu) {
        BinkSetError("Out of memory.");
        container_free_track_columns(bink);
        container_io_close(bink);
        return 0;
    }
    indexSize = (hdr.NumFrames2 + 1u) * 4u;
    u32 dataStart = headerSize + indexSize;
    

    // Orig's frame index sits in a sub_10007D50 pool block of
    // align16(indexSize) plus a 32-byte-grid pad of 0..992 bytes, carved out
    // of fresh (zero) pool memory. sub_10008EF0's highest-1-second walk reads
    // fo[i+fps] across the whole NumFrames range, which runs past the entries
    // the file actually carries whenever NumFrames2 < NumFrames (div_0063: 4
    // vs 30) — there it must see zeros, not heap garbage, or `best` becomes a
    // multi-GB bogus IO size that forces the preload path and latches EOF on
    // the short file. div_0003 (NumFrames = 9699358) still reaches ~38MB past
    // the block and faults exactly like orig.
    u32 indexCap = bink_index_cap(hdr.NumFrames2);
    bink->FrameOffsets = (u32*)bink_malloc(indexCap);
    if (!bink->FrameOffsets) {
        BinkSetError("Out of memory.");
        container_free_track_columns(bink);
        container_io_close(bink);
        return 0;
    }
    memset(bink->FrameOffsets, 0, indexCap);

    // Orig reads the frame index through io->read too (hexrays :14560-14597,
    // seekPos=-1) — no +308/+316 tally there, so drop the manual accounting.
    // The memory open copies it instead: orig points +268 straight at
    // buffer+44+12*NumTracks (:14465); we keep our owned copy because the
    // rest of the codebase reads the named FrameOffsets field.
    if (fromMem) {
        memcpy(bink->FrameOffsets, mem + 44 + bink->NumTracks * 12, indexSize);
    } else {
        // Chunked read (64 KiB) so a hostile/truncated index is consumed in
        // bounded pieces instead of one giant io->read; semantics (total bytes
        // read vs indexSize, bogusTrackBlock exception) are unchanged.
        u32 _read = 0;
        u8* _dst = (u8*)bink->FrameOffsets;
        int _short = 0;
        while (_read < indexSize) {
            u32 _chunk = indexSize - _read;
            if (_chunk > 65536u) _chunk = 65536u;
            u32 _got = bink->io.read(&bink->io, (int8_t*)-1, _dst + _read, _chunk);
            if (_got != _chunk) { _short = 1; _read += _got; break; }
            _read += _got;
        }
        if (_short && _read != indexSize && !bogusTrackBlock) {
        // The frame index table is cut short: the offsets past EOF would be
        // fabricated zeros, so fail the open like every other truncated read.
        // Exception: when the bogus track block above already parked the I/O
        // at EOF, the shortfall is that block's consequence and not a
        // truncated index — orig reads the zeros and opens, so keep doing so
        // (the table is pre-zeroed above, exactly like orig's pool block).
        bink_free(bink->FrameOffsets);
        bink->FrameOffsets = NULL;
        container_free_track_columns(bink);
        container_io_close(bink);
        return 0;
        }
    }
    // Per-entry validation (hostile input): offsets must stay within the
    // file and must not go backwards. Sanitize bad entries (clamp / carry
    // forward) instead of rejecting, so valid files keep their behavior and
    // truncated reads (handled above) still fail the open. bogusTrackBlock
    // files keep their zero-filled table untouched.
    if (!bogusTrackBlock && bink->FrameOffsets) {
        u32 prev = 0;
        int havePrev = 0;
        for (u32 _i = 0; _i <= hdr.NumFrames2; _i++) {
            u32 v = bink->FrameOffsets[_i];
            u32 flag = v & 1u;
            u32 off = v & ~1u;
            // Clamp only wildly out-of-range entries (hostile input): a
            // relative offset beyond the whole file size is impossible for
            // a legitimate frame. Valid files' tail frames may point up to
            // FileSize, so use FileSize (not FileSize-dataStart) as bound.
            if (off > bink->FileSize) off = bink->FileSize & ~1u;
            // Monotonic: carry forward on a clear backwards step (skip
            // duplicates at 0, which are legitimate).
            if (havePrev && off != 0 && (prev & ~1u) != 0 && off < (prev & ~1u)) {
                off = prev & ~1u;
            }
            v = off | flag;
            bink->FrameOffsets[_i] = v;
            prev = v;
            havePrev = 1;
        }
    }

    // orig keeps the frame-index pointer at +268 (u[67]) — sub_10008AF0
    // (:14793/:14800) indexes through it. We read the named field, but the
    // handle image has to carry the pointer like orig (probes flag +268).
    ((u32*)bink)[67] = (u32)(uintptr_t)bink->FrameOffsets;

    if (bink->FrameOffsets[0] != 0) {
        bink->FileOffset = dataStart + (bink->FrameOffsets[0] & 0xFFFFFFFE);
    } else {
        bink->FileOffset = dataStart;
    }

    {
        u32 sm = bink_scale_open_mode(flags);
        if (sm == 1u || sm == 2u) bink->Height *= 2u;
        else if (sm == 3u) bink->Width *= 2u;
        else if (sm == 4u || sm == 5u) { bink->Width *= 2u; bink->Height *= 2u; }
    }

    // Orig BinkOpen (:14423) allocates the BinkGetRects dirty map: 1 byte
    // per 16x16 cell (((u[52] * u[56]) >> 4) + 16 in orig), zeroed so a
    // pre-decode GetRects reads 0. u[55] (+0xDC) lives in BINKSTRUCT._padA.
    // Keep orig's multiply order: u[56] * paddedH is a u32 multiply that
    // wraps BEFORE the >>4. Shifting paddedH first asks for 3.3GB on the
    // div_0017 height (0x9F0000F0) where orig requests ~114MB.
    {
        u32* u = (u32*)bink;
        u32 mapSz = bink_dirty_map_bytes(bink);
        u[55] = (u32)(uintptr_t)bink_malloc(mapSz + 16);
        if (!u[55]) {
            bink_free(bink->FrameOffsets);
            bink->FrameOffsets = NULL;
            BinkSetError("Out of memory.");
            container_free_track_columns(bink);
            container_io_close(bink);
            return 0;
        }
        memset((void*)(uintptr_t)u[55], 0, mapSz);
    }
    return 1;
}

// ============================================================================
// Close Bink file
// ============================================================================

void bink_container_close(BINKSTRUCT* bink) {
    if (!bink) return;

    // Orig BinkClose (:16014-16024): with no preload buffer held it calls
    // io->close ((bink+292)) and radfree's the +476 ring; a held preload
    // skips close (it already ran at open, hexrays :14707) and radfree's
    // +264 instead. Borrowed handles (+116) stay open either way. FFmpeg mode
    // never ran container_open, so io.read is NULL and close is a no-op.
    {
        u32* u = (u32*)bink;
        // +260 staging buffer (orig 7D50 at open :14677). Orig BinkClose
        // never radfree's it (leak); we release ours — but only when it is
        // our own alloc: for preload/memory handles +260 points INTO +264 /
        // the caller buffer and must not be touched. Our +260 is a
        // bink_stage_alloc() VirtualAlloc region (commit only pageRound(LF),
        // reserved slack past it), so it must go through VirtualFree — a
        // free() on it reports CRT heap corruption (0xC0000374).
        if (u[65]) {
            if (!u[66])
                VirtualFree((void*)(uintptr_t)u[65], 0, MEM_RELEASE);
            u[65] = 0;
        }
        if (u[66]) {
            // orig BinkClose (:16014-16024): a held +264 is radfree'd only
            // when handle+32 does NOT carry BINKFROMMEMORY — for the memory
            // open +264 points INTO the caller's buffer (orig :14536), so
            // freeing it would corrupt the caller's heap.
            if (!(bink->OpenFlags & BINKFROMMEMORY))
                bink_free((void*)(uintptr_t)u[66]);   // orig radfree(+264)
            u[66] = 0;
        } else {
            container_io_close(bink);
        }
        if (u[119]) {
            bink_free((void*)(uintptr_t)u[119]);  // orig radfree(+476)
            u[119] = 0;
        }
    }

    // BinkOpen parks FrameOffsets inside the decoder's bundle pool (mirroring
    // orig's single BINKSTRUCT | bundle-records | frame-index block), so the
    // decoder_free of that pool owns it — only release a table we allocated.
    if (bink->FrameOffsets) {
        int inPool = 0;
        if (!bink->useFFmpeg && bink->VideoDecoder) {
            const BINKVIDEODECODER* d = (const BINKVIDEODECODER*)bink->VideoDecoder;
            if (d->bundleData &&
                (const u8*)bink->FrameOffsets >= d->bundleData &&
                (const u8*)bink->FrameOffsets < d->bundleData + d->bundlePoolTotal)
                inPool = 1;
        }
        if (inPool) bink->FrameOffsets = NULL;
        else bink_free(bink->FrameOffsets);
    }
    if (bink->TrackSizes) bink_free(bink->TrackSizes);
    if (bink->TrackTypes) bink_free(bink->TrackTypes);
    if (bink->TrackIDs) bink_free(bink->TrackIDs);
    if (bink->TrackMaxSizes) bink_free(bink->TrackMaxSizes);
    if (bink->TempBuffer) bink_free(bink->TempBuffer);
    if (bink->ReadBuffer) bink_free(bink->ReadBuffer);
    if (bink->FrameData) bink_free(bink->FrameData);
    // Dirty-rect map (our malloc at open — unlike +264 it never aliases a
    // caller buffer, so it is always freed, BINKFROMMEMORY or not).
    {
        u32* u = (u32*)bink;
        if (u[55]) {
            bink_free((void*)(uintptr_t)u[55]);
            u[55] = 0;
        }
    }
    // YPlane/UPlane/VPlane/APlane are freed by BinkClose, not here
}
static int debug_open = 1;
