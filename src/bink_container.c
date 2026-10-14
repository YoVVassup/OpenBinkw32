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

static u32 crc32_compute(const void* data, int len) {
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
    bink->LargestFrameSize = hdr.LargestFrame;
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
    ((u32*)bink)[147] = hdr.FrameRate;
    ((u32*)bink)[148] = hdr.FrameRateDiv;
    // hdr[4] duplicate frame count -> handle+0xEC (orig 10008138). Feeds the
    // 4*N2+4 push in bink_compute_mem(); lives in BINKSTRUCT._padding.
    ((u32*)bink)[59] = hdr.NumFrames2;

    // Calculate header size
    headerSize = 4 + sizeof(BINKHDR) + bink->NumTracks * 12;

    // Read audio track info
    if (bink->NumTracks > 0) {
        u8 trackInfo[12];
        bink->TrackSizes = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));
        bink->TrackTypes = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));
        bink->TrackIDs = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));
        bink->TrackMaxSizes = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));

        for (u32 i = 0; i < bink->NumTracks; i++) {
            if (!read_bytes(bink, hFile, trackInfo, 12)) {
                BinkSetError("Error reading audio track info.");
                if (!useHandle) CloseHandle(hFile);
                return 0;
            }
            // Layout per 12-byte block:
            // [0-3]: max_decoded_size (u32)
            // [4-5]: sample_rate (u16)
            // [6-7]: flags (u16) — bit 12=DCT, bit 13=stereo
            // [8-11]: track_id (u32)
            u16 sampleRate = *(u16*)(trackInfo + 4);
            u16 flags = *(u16*)(trackInfo + 6);
            bink->TrackSizes[i] = (u32)sampleRate << 16 | flags;
            bink->TrackIDs[i] = *(u32*)(trackInfo + 8);
            bink->TrackMaxSizes[i] = *(u32*)trackInfo;
        }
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

    if (bink->FileHandle && bink->FileHandle != INVALID_HANDLE_VALUE && !bink->UseHandle) {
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
