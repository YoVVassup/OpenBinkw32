// ============================================================================
// test_config.cpp — Tests for bink_config.c (bink_config_load)
// ============================================================================

#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <windows.h>
#include "../include/bink_config.h"

namespace {

// Write a temp ini file and return its path (caller removes).
class TempIni {
public:
    TempIni(const char* name, const char* content) {
        char dir[MAX_PATH];
        GetTempPathA(MAX_PATH, dir);
        snprintf(path, sizeof(path), "%s%s", dir, name);
        FILE* f = fopen(path, "w");
        if (f) { fputs(content, f); fclose(f); }
    }
    ~TempIni() { if (path[0]) DeleteFileA(path); }
    const char* get() const { return path; }
private:
    char path[MAX_PATH] = {0};
};

BinkConfig freshConfig() {
    BinkConfig c;
    memset(&c, 0, sizeof(c));
    c.deblock_passes = 2;
    c.deblock_thresh = 12;
    strncpy(c.format, "auto", sizeof(c.format) - 1);
    return c;
}

}  // namespace

TEST(Config, LoadMissingFileNoCrash) {
    BinkConfig c = freshConfig();
    bink_config_load(&c, "X:\\nonexistent\\path\\bink.ini");
    // No crash; config unchanged
    EXPECT_EQ(c.deblock_passes, 2);
    EXPECT_EQ(c.deblock_thresh, 12);
}

TEST(Config, LoadNullPathNoCrash) {
    BinkConfig c = freshConfig();
    bink_config_load(&c, NULL);
    EXPECT_EQ(c.deblock_passes, 2);
}

TEST(Config, LoadNullConfigNoCrash) {
    // Passing NULL cfg — implementation must tolerate (or at least not
    // crash before fopen; if it does crash, this test catches it).
    // The current implementation dereferences cfg only after fopen
    // succeeds, so use a valid file but NULL config.
    TempIni ini("cfg_nullcfg.ini", "deblocking=1\n");
    bink_config_load(NULL, ini.get());
    SUCCEED();
}

TEST(Config, LoadBasicKeys) {
    TempIni ini("cfg_basic.ini",
        "deblocking=1\n"
        "deblock_passes=3\n"
        "deblock_thresh=7\n"
        "use_ffmpeg=1\n"
        "ffmpeg_codec=bink\n"
        "format=yuv420p\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblocking, 1);
    EXPECT_EQ(c.deblock_passes, 3);
    EXPECT_EQ(c.deblock_thresh, 7);
    EXPECT_EQ(c.use_ffmpeg, 1);
    EXPECT_STREQ(c.ffmpeg_codec, "bink");
    EXPECT_STREQ(c.format, "yuv420p");
}

TEST(Config, LoadCommentsAndSectionsIgnored) {
    TempIni ini("cfg_comments.ini",
        "# comment line\n"
        "[section]\n"
        "; another comment-ish\n"
        "\n"
        "deblocking=5\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblocking, 5);
    // Unset keys keep defaults
    EXPECT_EQ(c.deblock_passes, 2);
}

TEST(Config, LoadIgnoresLinesWithoutEquals) {
    TempIni ini("cfg_noeq.ini",
        "justsomegarbage\n"
        "deblocking=9\n"
        "=novalue\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblocking, 9);
}

TEST(Config, LoadTrimsWhitespace) {
    TempIni ini("cfg_trim.ini",
        "   deblocking   =   4   \n"
        "\tdeblock_passes\t=\t6\t\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblocking, 4);
    EXPECT_EQ(c.deblock_passes, 3);
}

TEST(Config, LoadEmptyFileKeepsDefaults) {
    TempIni ini("cfg_empty.ini", "");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblock_passes, 2);
    EXPECT_EQ(c.deblock_thresh, 12);
    EXPECT_STREQ(c.format, "auto");
}

TEST(Config, LoadUnknownKeyIgnored) {
    TempIni ini("cfg_unknown.ini",
        "unknown_key=42\n"
        "deblocking=2\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblocking, 2);
    EXPECT_EQ(c.deblock_passes, 2);  // unchanged
}

TEST(Config, LoadStringTruncation) {
    // ffmpeg_codec is a fixed buffer; long value must be truncated safely.
    BinkConfig c = freshConfig();
    std::string longVal(1000, 'x');
    std::string content = "ffmpeg_codec=" + longVal + "\n";
    TempIni ini("cfg_longstr.ini", content.c_str());
    bink_config_load(&c, ini.get());
    // Should be truncated to buffer size - 1
    EXPECT_LT(strlen(c.ffmpeg_codec), sizeof(c.ffmpeg_codec));
    EXPECT_EQ(c.ffmpeg_codec[0], 'x');
}

TEST(Config, LoadCrlfLineEndings) {
    TempIni ini("cfg_crlf.ini", "deblocking=3\r\ndeblock_thresh=8\r\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblocking, 3);
    EXPECT_EQ(c.deblock_thresh, 8);
}

TEST(Config, LoadDuplicateKeyLastWins) {
    TempIni ini("cfg_dup.ini",
        "deblocking=1\n"
        "deblocking=7\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.deblocking, 7);
}

TEST(Config, LoadMultipleFilesAccumulate) {
    TempIni ini1("cfg_acc1.ini", "deblocking=1\ndeblock_passes=5\n");
    TempIni ini2("cfg_acc2.ini", "deblock_thresh=20\n");
    BinkConfig c = freshConfig();
    bink_config_load(&c, ini1.get());
    bink_config_load(&c, ini2.get());
    EXPECT_EQ(c.deblocking, 1);
    EXPECT_EQ(c.deblock_passes, 3);
    EXPECT_EQ(c.deblock_thresh, 20);
}

TEST(Config, DefaultsAreSane) {
    // g_binkConfig is a global with static initializer; verify defaults
    EXPECT_EQ(g_binkConfig.deblocking, 0);
    EXPECT_EQ(g_binkConfig.deblock_passes, 2);
    EXPECT_EQ(g_binkConfig.deblock_thresh, 12);
    EXPECT_EQ(g_binkConfig.use_ffmpeg, 0);
    EXPECT_STREQ(g_binkConfig.format, "auto");
    EXPECT_STREQ(g_binkConfig.blit_mode, "10q");
    EXPECT_EQ(g_binkConfig.log, 0);
    EXPECT_STREQ(g_binkConfig.simd, "auto");
}

TEST(Config, LoadBlitMode) {
    TempIni ini("cfg_blitmode.ini", "blit_mode=27g\n");
    BinkConfig c = freshConfig();
    strncpy(c.blit_mode, "10q", sizeof(c.blit_mode) - 1);
    bink_config_load(&c, ini.get());
    EXPECT_STREQ(c.blit_mode, "27g");
}

TEST(Config, LoadLog) {
    TempIni ini("cfg_log.ini", "log=1\n");
    BinkConfig c = freshConfig();
    c.log = 0;
    bink_config_load(&c, ini.get());
    EXPECT_EQ(c.log, 1);

    TempIni ini0("cfg_log0.ini", "log=0\n");
    c.log = 1;
    bink_config_load(&c, ini0.get());
    EXPECT_EQ(c.log, 0);
}

TEST(Config, LoadSimd) {
    TempIni ini("cfg_simd.ini", "simd=sse41\n");
    BinkConfig c = freshConfig();
    strncpy(c.simd, "auto", sizeof(c.simd) - 1);
    bink_config_load(&c, ini.get());
    EXPECT_STREQ(c.simd, "sse41");

    // Unset keys keep the parsed value from the previous load (last-wins
    // per-file semantics already covered above).
    TempIni unknown("cfg_simd_unknown.ini", "simd=bogus\n");
    bink_config_load(&c, unknown.get());
    EXPECT_STREQ(c.simd, "bogus");  // stored verbatim; helper treats as auto
}

TEST(Config, SimdAllowsTiers) {
    // bink_simd_allows reads the global config — save/restore the string.
    char saved[sizeof(g_binkConfig.simd)];
    strncpy(saved, g_binkConfig.simd, sizeof(saved));
    saved[sizeof(saved) - 1] = 0;

    auto setSimd = [](const char* s) { strncpy(g_binkConfig.simd, s, sizeof(g_binkConfig.simd) - 1); };

    setSimd("auto");
    EXPECT_TRUE(bink_simd_allows(1));
    EXPECT_TRUE(bink_simd_allows(2));
    EXPECT_TRUE(bink_simd_allows(3));

    setSimd("off");
    EXPECT_FALSE(bink_simd_allows(1));
    EXPECT_FALSE(bink_simd_allows(2));
    EXPECT_FALSE(bink_simd_allows(3));

    setSimd("sse2");
    EXPECT_TRUE(bink_simd_allows(1));
    EXPECT_FALSE(bink_simd_allows(2));
    EXPECT_FALSE(bink_simd_allows(3));

    setSimd("sse41");
    EXPECT_TRUE(bink_simd_allows(1));
    EXPECT_TRUE(bink_simd_allows(2));
    EXPECT_FALSE(bink_simd_allows(3));

    setSimd("avx2");
    EXPECT_TRUE(bink_simd_allows(1));
    EXPECT_TRUE(bink_simd_allows(2));
    EXPECT_TRUE(bink_simd_allows(3));

    setSimd("");        // empty = auto
    EXPECT_TRUE(bink_simd_allows(3));
    setSimd("bogus");   // unknown = auto
    EXPECT_TRUE(bink_simd_allows(3));

    strncpy(g_binkConfig.simd, saved, sizeof(g_binkConfig.simd) - 1);
    g_binkConfig.simd[sizeof(g_binkConfig.simd) - 1] = 0;
}
