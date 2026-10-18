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
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* bink_malloc(unsigned int size);
extern void bink_free(void* ptr);

// ============================================================================
// File I/O helpers
// ============================================================================

static int read_bytes(HBINK bink, void* handle, void* buf, u32 size) {
    DWORD read = 0;
    u32 rt0 = (u32)RADTimerRead();
    BOOL ok = ReadFile(handle, buf, size, &read, NULL) && read == size;
    // account total bytes/time read -> TotalReadSpeed (s[19]): +308 / +316
    if (bink) {
        ((u32*)bink)[77] += read;
        ((u32*)bink)[79] += (u32)RADTimerRead() - rt0;
    }
    return ok;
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

int bink_container_open(BINKSTRUCT* bink, const char* filename, u32 flags) {
    HANDLE hFile;
    BINKHDR hdr;
    u32 headerSize;
    int useHandle = (flags & BINKFILEHANDLE) != 0;

    bink_log_init();

    if (useHandle) {
        hFile = (HANDLE)(intptr_t)(void*)filename;
        
    } else {
        hFile = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }

    if (hFile == INVALID_HANDLE_VALUE) {
        
        BinkSetError("Error opening file.");
        return 0;
    }

    DWORD fileSize = GetFileSize(hFile, NULL);
    

    bink->FileHandle = hFile;
    bink->UseHandle = useHandle;

    // For BINKFILEHANDLE: record where .bik data starts in the .mix file
    if (useHandle) {
        LARGE_INTEGER li;
        li.QuadPart = 0;
        LARGE_INTEGER pos;
        if (SetFilePointerEx(hFile, li, &pos, FILE_CURRENT)) {
            bink->HandleBaseOffset = (u32)pos.QuadPart;
        } else {
            bink->HandleBaseOffset = 0;
        }
        
    } else {
        bink->HandleBaseOffset = 0;
    }

    // Read BIK marker from current position (game already positioned the handle)
    u32 marker = 0;
    read_bytes(bink, hFile, &marker, 4);
    

    if (marker != 0x664B4942 && marker != 0x674B4942 &&
        marker != 0x684B4942 && marker != 0x694B4942) {
        
        BinkSetError("Not a Bink file.");
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    // Read 40-byte BINKHDR (after the 4-byte marker)
    if (!read_bytes(bink, hFile, &hdr, sizeof(BINKHDR))) {
        
        BinkSetError("Error reading Bink header.");
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    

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
        u32 ch = (((hdr.Height + 1u) >> 1) + 7u) & ~7u;
        u[45] = 0xFFFFFFFFu;                    // +0xB4  no track open
        u[51] = (hdr.Width + 15u) & ~15u;       // +0xCC  padded width
        u[52] = (hdr.Height + 15u) & ~15u;      // +0xD0  padded height
        u[53] = u[51] >> 1;                     // +0xD4  padded width/2
        u[54] = u[52] >> 1;                     // +0xD8  padded height/2
        u[56] = cw >> 3;                        // +0xE0  cw/8
        u[57] = (cw * ch) >> 6;                 // +0xE4  (cw*ch)/64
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
        u8* trackInfo = (u8*)bink_malloc(nt * 12);
        u32* colMax = (u32*)trackInfo;
        u32* colRate = colMax + nt;
        u32* colID = colRate + nt;
        bink->TrackSizes = (u32*)bink_malloc(nt * sizeof(u32));
        bink->TrackTypes = (u32*)bink_malloc(nt * sizeof(u32));
        bink->TrackIDs = (u32*)bink_malloc(nt * sizeof(u32));
        bink->TrackMaxSizes = (u32*)bink_malloc(nt * sizeof(u32));

        if (!trackInfo || !bink->TrackSizes || !bink->TrackTypes ||
            !bink->TrackIDs || !bink->TrackMaxSizes) {
            BinkSetError("Out of memory for audio track info.");
            if (trackInfo) bink_free(trackInfo);
            if (!useHandle) CloseHandle(hFile);
            return 0;
        }
        if (!read_bytes(bink, hFile, trackInfo, nt * 12)) {
            BinkSetError("Error reading audio track info.");
            bink_free(trackInfo);
            if (!useHandle) CloseHandle(hFile);
            return 0;
        }
        for (u32 i = 0; i < nt; i++) {
            u16 sampleRate = (u16)(colRate[i] & 0xFFFFu);
            u16 flags = (u16)(colRate[i] >> 16);
            bink->TrackSizes[i] = (u32)sampleRate << 16 | flags;
            bink->TrackIDs[i] = colID[i];
            bink->TrackMaxSizes[i] = colMax[i];
        }
        bink_free(trackInfo);
    }

    // Read frame index table
    u32 indexSize = (bink->NumFrames + 1) * 4;
    u32 dataStart = headerSize + indexSize;
    

    bink->FrameOffsets = (u32*)bink_malloc(indexSize);
    if (!bink->FrameOffsets) {
        
        BinkSetError("Out of memory for frame index.");
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    DWORD bytesToRead = indexSize;
    DWORD bytesRead = 0;
    u32 rt0 = (u32)RADTimerRead();
    BOOL readOk = ReadFile(hFile, bink->FrameOffsets, bytesToRead, &bytesRead, NULL);
    ((u32*)bink)[77] += bytesRead;                 // +308 bytes
    ((u32*)bink)[79] += (u32)RADTimerRead() - rt0;  // +316 time
    
    if (!readOk || bytesRead != bytesToRead) {
        
        bink_free(bink->FrameOffsets);
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    if (bink->FrameOffsets[0] != 0) {
        bink->FileOffset = dataStart + (bink->FrameOffsets[0] & 0xFFFFFFFE);
    } else {
        bink->FileOffset = dataStart;
    }

    
    return 1;
}

// ============================================================================
// Close Bink file
// ============================================================================

void bink_container_close(BINKSTRUCT* bink) {
    if (!bink) return;

    // (void*)1 is the FFmpeg-mode sentinel set by BinkOpen (binkw32.c:846) —
    // container_open never ran on that path, so there is no real handle here.
    if (bink->FileHandle && bink->FileHandle != INVALID_HANDLE_VALUE &&
        bink->FileHandle != (void*)1 && !bink->UseHandle) {
        CloseHandle(bink->FileHandle);
    }

    if (bink->FrameOffsets) bink_free(bink->FrameOffsets);
    if (bink->TrackSizes) bink_free(bink->TrackSizes);
    if (bink->TrackTypes) bink_free(bink->TrackTypes);
    if (bink->TrackIDs) bink_free(bink->TrackIDs);
    if (bink->TrackMaxSizes) bink_free(bink->TrackMaxSizes);
    if (bink->TempBuffer) bink_free(bink->TempBuffer);
    if (bink->ReadBuffer) bink_free(bink->ReadBuffer);
    if (bink->FrameData) bink_free(bink->FrameData);
    // YPlane/UPlane/VPlane/APlane are freed by BinkClose, not here
}
static int debug_open = 1;
