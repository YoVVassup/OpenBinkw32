// ============================================================================
// bink_info.c — info API
// ============================================================================

#include "binkw32.h"
#include <string.h>

extern void bink_timeblitframe(HBINK bink, u32 timer);
extern void bink_slowest_frame(HBINK bink, u32 now);

void __stdcall BinkGetSummary(HBINK bink, BINKSUMMARY* summary) { if (!bink || !summary) return;
    bink_timeblitframe(bink, (u32)RADTimerRead());  // orig A110 flush (:16169)
    bink_slowest_frame(bink, (u32)RADTimerRead());  // orig A530 (:16170)
    memset(summary, 0, 0x7C);
    s32* b = (s32*)bink;
    u32* u = (u32*)bink;
    s32* s = (s32*)summary;
    s[0] = b[0];                                  // Width
    s[1] = b[1];                                  // Height
    s[2] = (s32)((u32)RADTimerRead() - u[129]);   // TotalTime
    s[3] = (s32)u[147];                           // FileFrameRate
    s[4] = (s32)u[148];                           // FileFrameRateDiv
    s[5] = b[5];                                  // FrameRate
    s[6] = b[6];                                  // FrameRateDiv
    s[7] = b[146];                                // TotalOpenTime
    s[8] = b[2];                                  // TotalFrames
    s[9] = b[128];                                // TotalPlayedFrames
    s[11] = b[218];                               // SkippedBlits
    s[12] = b[219];                               // SoundSkips
    s[13] = b[145];                               // TotalBlitTime
    s[14] = b[80];                                // TotalReadTime
    s[15] = b[143];                               // TotalVideoDecompTime
    s[16] = b[144];                               // TotalAudioDecompTime
    s[17] = b[81];                                // TotalIdleReadTime
    s[18] = b[82];                                // TotalBackReadTime
    // rdp / TotalReadSpeed — orig 1000A709-1000A71F:
    //   rdp = (+0x134) * 1000 / ((+0x13C) + 1)   (64-bit intermediate)
    // Byte-identical to orig; the residual run-to-run difference vs the
    // original DLL comes only from the (+0x134)/(+0x13C) read-progress
    // counters, which are wall-clock dependent by nature.
    s[19] = b[77] > 0
        ? (s32)(1000ULL * (u32)b[77] / ((u32)b[79] + 1))
        : 0;                                      // TotalReadSpeed
    s[20] = b[136];                               // SlowestFrameTime
    s[21] = b[138];                               // Slowest2FrameTime
    s[22] = b[137];                               // SlowestFrameNum
    s[23] = b[139];                               // Slowest2FrameNum
    if (u[10] >= 8 && u[2] > 0 && u[148] > 0 && bink->FrameOffsets) {
        // orig (+40) is hdr.Size; our u[10] FileSize = hdr.Size + 8 (container
        // :155), so subtract 8 to reproduce orig's AverageDataRate exactly.
        u32 v4 = (u[10] - 8) - (bink->FrameOffsets[0] & 0xFFFFFFFE);
        s[24] = (s32)((unsigned long long)u[147] * v4
            / (unsigned int)(u[2] * u[148]));     // AverageDataRate
        s[25] = (s32)(v4 / u[2]);                 // AverageFrameSize
    }
    s[26] = b[142];                               // HighestMemAmount
    s[27] = b[83];                                // TotalIOMemory
    s[28] = b[84];                                // HighestIOUsed
    s[29] = b[61];                                // Highest1SecRate
    s[30] = b[62] + 1;                            // Highest1SecFrame
}

s32 __stdcall BinkGetRealtime(HBINK bink, BINKSUMMARY* summary, s32 gran) {
    u32 *u, *s, v4, v5, i;
    u32 *r152, *r154, *r153, *r155, *r156, *r157, *r158;
    s32 ret = 0;
    if (!bink || !summary) return 0;
    bink_timeblitframe(bink, (u32)RADTimerRead());  // orig A110 flush (:16223)
    bink_slowest_frame(bink, (u32)RADTimerRead());  // orig A530 (:16224)
    u = (u32*)bink;
    s = (u32*)summary;
    v4 = (u32)gran;
    if (v4 == 0 || v4 >= u[150]) v4 = u[150] - 1;   // orig :16226-16227
    v5 = u[3] + 1;            // orig reads the 1-based frame number at +12
    if (v4 > v5) {            // orig :16229-16233 — never look back past frame 1
        v4 = v5 - 1;
        if (v5 == 1) v4 = 1;
    }
    s[0] = u[4];
    s[1] = u[5];
    s[2] = u[5];
    s[3] = v4;
    s[11] = u[85];
    s[12] = u[86];
    // s[13] = realtime read rate = FileFR * bytes of the last v4 frames /
    // (v4 * FRdiv) — orig :16240-16244 indexes FrameOffsets by the 1-based
    // frame number (ours u[3]+1); the bounds restrict the reachable domain.
    s[13] = 0;
    if (bink->FrameOffsets && v4 > 0 && u[148] > 0) {
        i = u[3] + 1;
        if (i >= v4 && i <= u[2]) {
            u32 d = bink->FrameOffsets[i] - bink->FrameOffsets[i - v4];
            s[13] = (u32)((unsigned long long)u[147] * d
                / ((unsigned long long)v4 * u[148]));
        }
    }
    // Window deltas from the7 rings (orig :16246-16258): current cumulative
    // counter minus the counter v4 frames ago. s[4] (DoFrame-stamp delta) is
    // forced to 1 when both samples are equal (orig :16247-16250). The
    // function returns the OLDEST BackRead sample (orig :16256-16259).
    r152 = (u32*)(uintptr_t)u[152];   // +520  DoFrame stamp
    r154 = (u32*)(uintptr_t)u[154];   // +572  TotalVideoDecompTime
    r153 = (u32*)(uintptr_t)u[153];   // +576  TotalAudioDecompTime
    r155 = (u32*)(uintptr_t)u[155];   // +580  TotalBlitTime
    r156 = (u32*)(uintptr_t)u[156];   // +320  TotalReadTime
    r157 = (u32*)(uintptr_t)u[157];   // +324  TotalIdleReadTime
    r158 = (u32*)(uintptr_t)u[158];   // +328  TotalBackReadTime
    s[4] = 0;
    if (r152) {
        u32 newest = r152[0], oldest = r152[v4];
        s[4] = newest - oldest;
        if (newest == oldest) s[4] = 1;
    }
    s[5] = 0; if (r154) s[5] = r154[0] - r154[v4];
    s[6] = 0; if (r153) s[6] = r153[0] - r153[v4];
    s[10] = 0; if (r155) s[10] = r155[0] - r155[v4];
    s[7] = 0; if (r156) s[7] = r156[0] - r156[v4];
    s[8] = 0; if (r157) s[8] = r157[0] - r157[v4];
    if (r158) {
        ret = (s32)r158[v4];
        s[9] = r158[0] - r158[v4];
    } else {
        s[9] = 0;
    }
    return ret;
}

void __stdcall BinkGetPalette(HBINK bink) { (void)bink; }

s32 __stdcall BinkGetFrameBuffersInfo(HBINK bink, void* info) {
    if (!bink || !info) return 0;
    memset(info, 0, 64);
    return 1;
}

s32 __stdcall BinkRegisterFrameBuffers(HBINK bink, void* buffers) {
    if (!bink) return 0;
    (void)buffers;
    return 1;
}

