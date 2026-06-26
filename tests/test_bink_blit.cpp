// ============================================================================
// test_bink_blit.cpp — Tests for YUV to RGB blitting
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include "../include/binkw32.h"

// Declared in bink_blit.c
extern void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags);

TEST(BinkBlit, Rgb565AllBlack) {
    BINKSTRUCT bink = {0};
    bink.Width = 4;
    bink.Height = 4;
    bink.YPlane = (u8*)calloc(1, 16);
    bink.UPlane = (u8*)calloc(1, 4);
    bink.VPlane = (u8*)calloc(1, 4);
    memset(bink.YPlane, 0, 16); // Y=0 (black after clamp)
    memset(bink.UPlane, 128, 4); // U=128 (neutral)
    memset(bink.VPlane, 128, 4); // V=128 (neutral)

    int pitch = (4 * 2 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 4);

    bink_blit_to_buffer(&bink, buffer, pitch, 4, 0, 0, BINKSURFACE565);

    // All pixels should be near-black (Y=0, U=128, V=128 → RGB ≈ 0,0,0)
    u16* pixels = (u16*)buffer;
    for (int i = 0; i < 16; i++) {
        u16 p = pixels[i];
        int r = (p >> 11) & 0x1F;
        int g = (p >> 5) & 0x3F;
        int b = p & 0x1F;
        EXPECT_LE(r, 2); // Should be very dark
        EXPECT_LE(g, 2);
        EXPECT_LE(b, 2);
    }

    free(buffer);
    free(bink.YPlane);
    free(bink.UPlane);
    free(bink.VPlane);
}

TEST(BinkBlit, Rgb565White) {
    BINKSTRUCT bink = {0};
    bink.Width = 2;
    bink.Height = 2;
    bink.YPlane = (u8*)calloc(1, 4);
    bink.UPlane = (u8*)calloc(1, 1);
    bink.VPlane = (u8*)calloc(1, 1);
    memset(bink.YPlane, 235, 4); // Y=235 (near white in TV range)
    memset(bink.UPlane, 128, 1); // neutral
    memset(bink.VPlane, 128, 1); // neutral

    int pitch = (2 * 2 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 2);

    bink_blit_to_buffer(&bink, buffer, pitch, 2, 0, 0, BINKSURFACE565);

    u16* pixels = (u16*)buffer;
    for (int i = 0; i < 4; i++) {
        u16 p = pixels[i];
        int r = (p >> 11) & 0x1F;
        int g = (p >> 5) & 0x3F;
        int b = p & 0x1F;
        EXPECT_GT(r, 25); // Should be bright
        EXPECT_GT(g, 50);
        EXPECT_GT(b, 25);
    }

    free(buffer);
    free(bink.YPlane);
    free(bink.UPlane);
    free(bink.VPlane);
}

TEST(BinkBlit, NullBink) {
    u8 buffer[100];
    bink_blit_to_buffer(NULL, buffer, 100, 10, 0, 0, BINKSURFACE565);
    // Should not crash
}

TEST(BinkBlit, NullBuffer) {
    BINKSTRUCT bink = {0};
    bink.YPlane = (u8*)calloc(1, 4);
    bink.UPlane = (u8*)calloc(1, 1);
    bink.VPlane = (u8*)calloc(1, 1);
    bink_blit_to_buffer(&bink, NULL, 0, 0, 0, 0, BINKSURFACE565);
    // Should not crash
    free(bink.YPlane);
    free(bink.UPlane);
    free(bink.VPlane);
}
