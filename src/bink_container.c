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

static void* container_malloc(unsigned int size) {
    return malloc(size);
}

static void container_free(void* ptr) {
    free(ptr);
}

extern FILE* g_binkLog;
extern void bink_log_init(void);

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
    int useHandle = (flags & BINKFILEHANDLE) != 0;

    bink_log_init();

    if (useHandle) {
        hFile = (HANDLE)(intptr_t)(void*)filename;
        fprintf(g_binkLog, "  container: BINKFILEHANDLE=%p\n", hFile); fflush(g_binkLog);
    } else {
        hFile = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }

    if (hFile == INVALID_HANDLE_VALUE) {
        fprintf(g_binkLog, "  container: INVALID_HANDLE (err=%lu)\n", GetLastError()); fflush(g_binkLog);
        BinkSetError("Error opening file.");
        return 0;
    }

    DWORD fileSize = GetFileSize(hFile, NULL);
    fprintf(g_binkLog, "  container: fileSize=%lu\n", fileSize); fflush(g_binkLog);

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
        fprintf(g_binkLog, "  container: BINKFILEHANDLE base offset=%u\n", bink->HandleBaseOffset); fflush(g_binkLog);
    } else {
        bink->HandleBaseOffset = 0;
    }

    // Read BIK marker from current position (game already positioned the handle)
    u32 marker = 0;
    read_bytes(hFile, &marker, 4);
    fprintf(g_binkLog, "  container: marker=0x%08X\n", marker); fflush(g_binkLog);

    if (marker != 0x664B4942 && marker != 0x674B4942 &&
        marker != 0x684B4942 && marker != 0x694B4942) {
        fprintf(g_binkLog, "  container: BAD marker 0x%08X\n", marker); fflush(g_binkLog);
        BinkSetError("Not a Bink file.");
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    // Read 40-byte BINKHDR (after the 4-byte marker)
    if (!read_bytes(hFile, &hdr, sizeof(BINKHDR))) {
        fprintf(g_binkLog, "  container: read BINKHDR FAILED\n"); fflush(g_binkLog);
        BinkSetError("Error reading Bink header.");
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    fprintf(g_binkLog, "  container: W=%u H=%u Frames=%u Tracks=%u\n",
            hdr.Width, hdr.Height, hdr.NumFrames, hdr.NumTracks); fflush(g_binkLog);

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

    // Calculate header size
    headerSize = 4 + sizeof(BINKHDR) + bink->NumTracks * 12;

    // Read audio track info
    if (bink->NumTracks > 0) {
        u8 trackInfo[12];
        bink->TrackSizes = (u32*)container_malloc(bink->NumTracks * sizeof(u32));
        bink->TrackTypes = (u32*)container_malloc(bink->NumTracks * sizeof(u32));
        bink->TrackIDs = (u32*)container_malloc(bink->NumTracks * sizeof(u32));
        fprintf(g_binkLog, "  container: tracks=%u TrackSizes=%p TrackTypes=%p TrackIDs=%p\n",
                bink->NumTracks, (void*)bink->TrackSizes, (void*)bink->TrackTypes, (void*)bink->TrackIDs);
        fflush(g_binkLog);

        for (u32 i = 0; i < bink->NumTracks; i++) {
            if (!read_bytes(hFile, trackInfo, 12)) {
                BinkSetError("Error reading audio track info.");
                if (!useHandle) CloseHandle(hFile);
                return 0;
            }
            bink->TrackSizes[i] = *(u16*)(trackInfo + 2);
            bink->TrackTypes[i] = *(u16*)(trackInfo + 6);
            bink->TrackIDs[i] = *(u32*)(trackInfo + 8);
        }
    }

    // Read frame index table
    u32 indexSize = (bink->NumFrames + 1) * 4;
    u32 dataStart = headerSize + indexSize;
    fprintf(g_binkLog, "  container: headerSize=%u indexSize=%u dataStart=%u\n",
            headerSize, indexSize, dataStart); fflush(g_binkLog);

    bink->FrameOffsets = (u32*)container_malloc(indexSize);
    if (!bink->FrameOffsets) {
        fprintf(g_binkLog, "  container: malloc FAILED for frame index\n"); fflush(g_binkLog);
        BinkSetError("Out of memory for frame index.");
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    DWORD bytesToRead = indexSize;
    DWORD bytesRead = 0;
    BOOL readOk = ReadFile(hFile, bink->FrameOffsets, bytesToRead, &bytesRead, NULL);
    fprintf(g_binkLog, "  container: ReadFile ok=%d read=%lu expect=%lu\n",
            readOk, bytesRead, bytesToRead); fflush(g_binkLog);
    if (!readOk || bytesRead != bytesToRead) {
        fprintf(g_binkLog, "  container: Frame index read FAILED\n"); fflush(g_binkLog);
        container_free(bink->FrameOffsets);
        if (!useHandle) CloseHandle(hFile);
        return 0;
    }

    if (bink->FrameOffsets[0] != 0) {
        bink->FileOffset = dataStart + (bink->FrameOffsets[0] & 0xFFFFFFFE);
    } else {
        bink->FileOffset = dataStart;
    }

    fprintf(g_binkLog, "  container: SUCCESS FileOffset=%u\n", bink->FileOffset); fflush(g_binkLog);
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

    if (bink->FrameOffsets) container_free(bink->FrameOffsets);
    if (bink->TrackSizes) container_free(bink->TrackSizes);
    if (bink->TrackTypes) container_free(bink->TrackTypes);
    if (bink->TrackIDs) container_free(bink->TrackIDs);
    if (bink->TempBuffer) container_free(bink->TempBuffer);
    if (bink->ReadBuffer) container_free(bink->ReadBuffer);
    if (bink->FrameData) container_free(bink->FrameData);
    if (bink->YPlane) container_free(bink->YPlane);
    if (bink->UPlane) container_free(bink->UPlane);
    if (bink->VPlane) container_free(bink->VPlane);
    if (bink->APlane) container_free(bink->APlane);
}
static int debug_open = 1;
