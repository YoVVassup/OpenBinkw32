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
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// File I/O helpers
// ============================================================================

static int read_bytes(void* handle, void* buf, u32 size) {
    DWORD read = 0;
    return ReadFile(handle, buf, size, &read, NULL) && read == size;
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

    (void)flags;

    fprintf(stderr, "DEBUG open: %s\n", filename);

    // Open file
    if (flags & BINKFILEHANDLE) {
        hFile = (HANDLE)(intptr_t)(void*)filename;
    } else {
        hFile = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }

    if (hFile == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "DEBUG: CreateFileA failed (error %lu)\n", GetLastError());
        BinkSetError("Error opening file.");
        return 0;
    }
    fprintf(stderr, "DEBUG: File size check...\n");
    DWORD fileSize = GetFileSize(hFile, NULL);
    fprintf(stderr, "DEBUG: fileSize=%lu\n", fileSize);

    bink->FileHandle = hFile;

    // Read 44-byte header (signature + BINKHDR)
    if (!read_bytes(hFile, &hdr, sizeof(BINKHDR))) {
        fprintf(stderr, "DEBUG: Failed to read BINKHDR (%zu bytes)\n", sizeof(BINKHDR));
        BinkSetError("Error reading Bink header.");
        CloseHandle(hFile);
        return 0;
    }

    // Validate Bink signature: 'BIKf'/'BIKg'/'BIKh'/'BIKi' stored as LE uint32
    u32 marker = 0;
    seek_set(hFile, 0);
    read_bytes(hFile, &marker, 4);

    fprintf(stderr, "DEBUG marker: 0x%08X (expected: 0x664B4942-0x694B4942)\n", marker);

    if (marker != 0x664B4942 && marker != 0x674B4942 &&
        marker != 0x684B4942 && marker != 0x694B4942) {
        BinkSetError("Not a Bink file.");
        CloseHandle(hFile);
        return 0;
    }

    // Re-read header (skip marker)
    seek_set(hFile, 4);
    read_bytes(hFile, &hdr, sizeof(BINKHDR));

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
    bink->LastFrameNum = 0;

    // Calculate header size: 4 (marker) + 40 (BINKHDR) + numTracks * 12
    headerSize = 4 + sizeof(BINKHDR) + bink->NumTracks * 12;

    // Read audio track info
    if (bink->NumTracks > 0) {
        u8 trackInfo[12];
        bink->TrackSizes = (u32*)calloc(bink->NumTracks, sizeof(u32));
        bink->TrackTypes = (u32*)calloc(bink->NumTracks, sizeof(u32));
        bink->TrackIDs = (u32*)calloc(bink->NumTracks, sizeof(u32));

        for (u32 i = 0; i < bink->NumTracks; i++) {
            if (!read_bytes(hFile, trackInfo, 12)) {
                BinkSetError("Error reading audio track info.");
                CloseHandle(hFile);
                return 0;
            }
            bink->TrackSizes[i] = *(u16*)(trackInfo + 2); // channels
            bink->TrackTypes[i] = *(u16*)(trackInfo + 6); // sample rate
            bink->TrackIDs[i] = *(u32*)(trackInfo + 8);   // track ID
        }
    }

    // Read frame index table
    u32 indexSize = (bink->NumFrames + 1) * 4;
    u32 dataStart = 4 + (u32)sizeof(BINKHDR) + bink->NumTracks * 12 + indexSize;
    fprintf(stderr, "DEBUG: NumFrames=%u, indexSize=%u, dataStart=%u, pos=%lu\n",
            bink->NumFrames, indexSize, dataStart,
            SetFilePointer(hFile, 0, NULL, FILE_CURRENT));

    bink->FrameOffsets = (u32*)malloc(indexSize);
    if (!bink->FrameOffsets) {
        fprintf(stderr, "DEBUG: malloc failed for frame index\n");
        BinkSetError("Out of memory for frame index.");
        CloseHandle(hFile);
        return 0;
    }

    DWORD bytesToRead = indexSize;
    DWORD bytesRead = 0;
    BOOL readOk = ReadFile(hFile, bink->FrameOffsets, bytesToRead, &bytesRead, NULL);
    fprintf(stderr, "DEBUG: ReadFile result=%d, bytesRead=%lu, expected=%lu, error=%lu\n",
            readOk, bytesRead, bytesToRead, GetLastError());
    if (!readOk || bytesRead != bytesToRead) {
        fprintf(stderr, "DEBUG: Frame index read FAILED\n");
        free(bink->FrameOffsets);
        CloseHandle(hFile);
        return 0;
    }
    fprintf(stderr, "DEBUG: Frame index read OK\n");

    // Calculate frame data start
    u32 frameDataStart = headerSize + indexSize;

    // Read first frame into temp buffer for decoding
    if (bink->FrameOffsets[0] != 0) {
        bink->FileOffset = frameDataStart + (bink->FrameOffsets[0] & 0xFFFFFFFE);
    } else {
        bink->FileOffset = frameDataStart;
    }

    return 1;
}

// ============================================================================
// Close Bink file
// ============================================================================

void bink_container_close(BINKSTRUCT* bink) {
    if (!bink) return;

    if (bink->FileHandle && bink->FileHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(bink->FileHandle);
    }

    if (bink->FrameOffsets) free(bink->FrameOffsets);
    if (bink->TrackSizes) free(bink->TrackSizes);
    if (bink->TrackTypes) free(bink->TrackTypes);
    if (bink->TrackIDs) free(bink->TrackIDs);
    if (bink->TempBuffer) free(bink->TempBuffer);
    if (bink->ReadBuffer) free(bink->ReadBuffer);
    if (bink->FrameData) free(bink->FrameData);
    if (bink->YPlane) free(bink->YPlane);
    if (bink->UPlane) free(bink->UPlane);
    if (bink->VPlane) free(bink->VPlane);
    if (bink->APlane) free(bink->APlane);
}
static int debug_open = 1;
