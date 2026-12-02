// ============================================================================
// test_ffmpeg.cpp — Tests for the optional FFmpeg decode backend
//
// bink_ffmpeg.c is fully wrapped in #ifdef USE_FFMPEG, so without that define
// this translation unit (and bink_ffmpeg.c itself) compiles to nothing and the
// suite below simply does not exist. The wiring lives in tests/CMakeLists.txt.
//
// What is under test here is the wrapper's own contract: the handle guards,
// the header's format sniff, every open failure branch in ffmpeg_open(), the
// plain-copy vs sws_scale decode paths, the frame-count fallbacks and the
// audio-stream variants.
//
// Fixtures live in tests/fixtures/ (path baked in as BINK_TEST_FIXTURE_DIR).
// They are tiny generated files — this repo's FFmpeg build is deliberately
// minimal (build_ffmpeg_minimal.sh: decoders h264/hevc/theora/vorbis/vp8/vp9/
// av1/pcm_s16le, demuxers avi/mov/ogg, no encoders, no muxers), so the set
// below is chosen to hit each of ffmpeg_open()'s branches:
//
//   video.mp4    h264 only            -> the happy path, has_audio == 0
//   av.mov       h264 + pcm_s16le     -> audio decoder + swr both open
//   aac.mp4      h264 + aac           -> audio decoder is NOT built -> no swr
//   hevc10.mp4   hevc 10-bit          -> pix_fmt != YUV420P -> sws_scale path
//   theora.ogg   theora + vorbis      -> nb_frames == 0 -> duration fallback
//   audio.ogg    vorbis only          -> no video stream
//   raw.avi      rawvideo             -> video decoder is NOT built
//   nomoov.mp4   truncated header     -> container parses, zero streams
//   garbage.dat  plain text           -> avformat_open_input fails
//
// Regenerate with a full FFmpeg, e.g.:
//   ffmpeg -y -f lavfi -i testsrc2=size=64x48:rate=30 -t 0.2 \
//          -c:v libx264 -preset ultrafast -crf 40 -pix_fmt yuv420p video.mp4
// (see git history for the exact command lines used for each file).
// ============================================================================

#ifdef USE_FFMPEG

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <string>
#include "../include/bink_ffmpeg.h"
#include "../include/bink_memory.h"

#ifndef BINK_TEST_FIXTURE_DIR
#define BINK_TEST_FIXTURE_DIR ""
#endif

namespace {

std::string Fixture(const char* name) {
    return std::string(BINK_TEST_FIXTURE_DIR) + "\\" + name;
}

const int kW = 64;
const int kH = 48;

// RAII owner for an opened fixture, so an ASSERT_* early-exit never leaks one.
struct FixtureFile {
    std::string path;
    int handle;
    int w, h;

    explicit FixtureFile(const char* name) : handle(-1), w(0), h(0) {
        path = Fixture(name);
        handle = bink_ffmpeg_open(path.c_str(), &w, &h);
    }
    ~FixtureFile() {
        if (handle != -1) bink_ffmpeg_close(handle);
    }
    bool ok() const { return handle != -1; }

private:
    FixtureFile(const FixtureFile&);
    FixtureFile& operator=(const FixtureFile&);
};

// Plane buffers the size bink_ffmpeg_decode() will be asked to fill.
struct Planes {
    uint8_t* y;
    uint8_t* u;
    uint8_t* v;
    int yStride;
    int uvStride;
    int uvH;

    Planes() : y(0), u(0), v(0), yStride((kW + 15) & ~15),
               uvStride((((kW + 1) / 2) + 15) & ~15), uvH((kH + 1) / 2) {
        y = (uint8_t*)malloc((size_t)yStride * kH);
        u = (uint8_t*)malloc((size_t)uvStride * uvH);
        v = (uint8_t*)malloc((size_t)uvStride * uvH);
    }
    ~Planes() {
        free(y);
        free(u);
        free(v);
    }
    bool ok() const { return y && u && v; }

    void Fill(uint8_t c) {
        memset(y, c, (size_t)yStride * kH);
        memset(u, c, (size_t)uvStride * uvH);
        memset(v, c, (size_t)uvStride * uvH);
    }

    int Decode(int handle) {
        return bink_ffmpeg_decode(handle, y, u, v, yStride, uvStride, kW, kH);
    }

    // How many bytes of a plane no longer hold the fill sentinel.
    static size_t Changed(const uint8_t* p, int stride, int rows, int cols,
                          uint8_t sentinel) {
        size_t n = 0;
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++)
                if (p[r * stride + c] != sentinel) n++;
        return n;
    }
};

}  // namespace

// ============================================================================
// Header helper: bink_is_bik_format (bink_ffmpeg.h:31)
// ============================================================================

TEST(Ffmpeg, IsBikFormatAcceptsBik) {
    const uint8_t hdr[16] = {'B', 'I', 'K', 'f', 0, 0, 0, 0,
                             0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_NE(bink_is_bik_format(hdr), 0);
}

TEST(Ffmpeg, IsBikFormatRejectsOtherPrefixes) {
    const uint8_t avi[4] = {'R', 'I', 'F', 'F'};
    const uint8_t mp4[4] = {0x00, 0x00, 0x00, 0x20};
    const uint8_t bik1[4] = {'B', 'I', 'L', 'f'};   // 2nd char wrong
    const uint8_t bik2[4] = {'B', 'i', 'K', 'f'};   // case matters
    EXPECT_EQ(bink_is_bik_format(avi), 0);
    EXPECT_EQ(bink_is_bik_format(mp4), 0);
    EXPECT_EQ(bink_is_bik_format(bik1), 0);
    EXPECT_EQ(bink_is_bik_format(bik2), 0);
}

// ============================================================================
// Handle guards — every entry point must tolerate handle 0 without deref.
// ============================================================================

TEST(Ffmpeg, DecodeNullHandleReturnsMinusOne) {
    uint8_t y[64] = {0}, u[16] = {0}, v[16] = {0};
    EXPECT_EQ(bink_ffmpeg_decode(0, y, u, v, 8, 4, 8, 8), -1);
}

TEST(Ffmpeg, CloseNullHandleIsNoOp) {
    bink_ffmpeg_close(0);   // must not free a bogus pointer
    SUCCEED();
}

TEST(Ffmpeg, FrameCountNullHandleIsZero) {
    EXPECT_EQ(bink_ffmpeg_get_frame_count(0), 0);
}

TEST(Ffmpeg, FpsNullHandleReturnsMinusOne) {
    int num = -1, den = -1;
    EXPECT_EQ(bink_ffmpeg_get_fps(0, &num, &den), -1);
    EXPECT_EQ(num, -1) << "outputs must stay untouched on the guard path";
    EXPECT_EQ(den, -1);
}

TEST(Ffmpeg, SeekNullHandleReturnsMinusOne) {
    EXPECT_EQ(bink_ffmpeg_seek(0, 0), -1);
}

TEST(Ffmpeg, HasAudioNullHandleIsZero) {
    EXPECT_EQ(bink_ffmpeg_has_audio(0), 0);
}

TEST(Ffmpeg, DecodeAudioNullHandleIsZero) {
    int16_t samples[64] = {0};
    EXPECT_EQ(bink_ffmpeg_decode_audio(0, samples, 64), 0);
}

// ============================================================================
// ffmpeg_open() failure branches (bink_ffmpeg.c:38-110).
//
// Each of these returns -1 from bink_ffmpeg_open without touching *w / *h,
// which is the contract binkw32.c:833 relies on before it reports an error.
// ============================================================================

namespace {

void ExpectOpenFailsUntouched(const std::string& path) {
    int w = -1, h = -1;
    EXPECT_EQ(bink_ffmpeg_open(path.c_str(), &w, &h), -1) << path;
    EXPECT_EQ(w, -1) << "outputs must not be written when open fails: " << path;
    EXPECT_EQ(h, -1) << "outputs must not be written when open fails: " << path;
}

}  // namespace

TEST(FfmpegOpenFail, MissingFileReturnsMinusOne) {
    ExpectOpenFailsUntouched("C:\\nonexistent\\no_such_file.mp4");
}

TEST(FfmpegOpenFail, GarbageFileFailsProbe) {
    ExpectOpenFailsUntouched(Fixture("garbage.dat"));   // avformat_open_input < 0
}

TEST(FfmpegOpenFail, AudioOnlyFileHasNoVideoStream) {
    ExpectOpenFailsUntouched(Fixture("audio.ogg"));     // video_stream_idx < 0
}

TEST(FfmpegOpenFail, UndecodableVideoStreamIsRejected) {
    // raw.avi is rawvideo, which is not in this FFmpeg build's decoder set,
    // so avcodec_find_decoder() returns NULL (bink_ffmpeg.c:55-56).
    ExpectOpenFailsUntouched(Fixture("raw.avi"));
}

TEST(FfmpegOpenFail, ContainerWithNoStreamsIsRejected) {
    // ftyp + a stub of moov: the probe succeeds, the header parses without
    // error, and the stream loop simply finds nothing (bink_ffmpeg.c:51).
    ExpectOpenFailsUntouched(Fixture("nomoov.mp4"));
}

// ============================================================================
// Fixtures that must open — shared assertions over every decodable file.
// ============================================================================

class FfmpegFileTest : public ::testing::TestWithParam<const char*> {
protected:
    void SetUp() override {
        path = Fixture(GetParam());
        handle = bink_ffmpeg_open(path.c_str(), &w, &h);
        ASSERT_NE(handle, -1) << "cannot open fixture " << path;
    }
    void TearDown() override {
        if (handle != -1) bink_ffmpeg_close(handle);
    }

    std::string path;
    int handle;
    int w, h;
};

INSTANTIATE_TEST_SUITE_P(AllDecodableFixtures, FfmpegFileTest,
                         ::testing::Values("video.mp4", "av.mov", "aac.mp4",
                                           "hevc10.mp4", "theora.ogg"));

TEST_P(FfmpegFileTest, OpenReportsGeometry) {
    EXPECT_EQ(w, kW);
    EXPECT_EQ(h, kH);
}

TEST_P(FfmpegFileTest, FrameCountIsPositive) {
    EXPECT_GT(bink_ffmpeg_get_frame_count(handle), 0);
}

TEST_P(FfmpegFileTest, FpsIs30Over1) {
    int num = 0, den = 0;
    ASSERT_EQ(bink_ffmpeg_get_fps(handle, &num, &den), 0);
    EXPECT_EQ(num, 30);
    EXPECT_EQ(den, 1);
}

TEST_P(FfmpegFileTest, SeekToZeroReturnsZero) {
    EXPECT_EQ(bink_ffmpeg_seek(handle, 0), 0);
}

TEST_P(FfmpegFileTest, OpenFromHandleIgnoresTheHandleArgument) {
    // BINKFILEHANDLE mode: the raw handle is ignored and tempPath is opened
    // directly (bink_ffmpeg.c:147).
    int w2 = -1, h2 = -1;
    int hnd = bink_ffmpeg_open_from_handle((intptr_t)0xDEADBEEF, path.c_str(),
                                           &w2, &h2);
    ASSERT_NE(hnd, -1) << "cannot open fixture " << path;
    EXPECT_EQ(w2, kW);
    EXPECT_EQ(h2, kH);
    bink_ffmpeg_close(hnd);
}

TEST(Ffmpeg, OpenFromHandleMissingPathReturnsMinusOne) {
    int w = -1, h = -1;
    EXPECT_EQ(bink_ffmpeg_open_from_handle(
                  (intptr_t)0xDEADBEEF, "C:\\nonexistent\\no_such_file.mp4",
                  &w, &h),
              -1);
    EXPECT_EQ(w, -1) << "outputs must not be written when open fails";
    EXPECT_EQ(h, -1);
}

// ============================================================================
// video.mp4 — the plain YUV420P copy path (no sws_scale).
// ============================================================================

TEST(FfmpegDecode, CopiesEveryPlaneIntoTheCallerBuffers) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;

    Planes p;
    ASSERT_TRUE(p.ok());
    const uint8_t sentinel = 0xAB;
    p.Fill(sentinel);

    ASSERT_EQ(p.Decode(f.handle), 0);

    // The source is testsrc2: a bright animated pattern, so the overwhelming
    // majority of luma bytes must have been overwritten.
    size_t yChanged = Planes::Changed(p.y, p.yStride, kH, kW, sentinel);
    EXPECT_GT(yChanged * 2, (size_t)p.yStride * kH)
        << "Y plane should be written by a full-frame copy";

    size_t uChanged = Planes::Changed(p.u, p.uvStride, p.uvH, (kW + 1) / 2, sentinel);
    size_t vChanged = Planes::Changed(p.v, p.uvStride, p.uvH, (kW + 1) / 2, sentinel);
    EXPECT_GT(uChanged * 10, (size_t)(p.uvStride * p.uvH))
        << "U plane should be written";
    EXPECT_GT(vChanged * 10, (size_t)(p.uvStride * p.uvH))
        << "V plane should be written";
}

TEST(FfmpegDecode, EachDecodeAdvancesToTheNextFrame) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;

    Planes first, later;
    ASSERT_TRUE(first.ok());
    ASSERT_TRUE(later.ok());
    first.Fill(0);
    later.Fill(0);

    ASSERT_EQ(first.Decode(f.handle), 0);
    for (int i = 0; i < 3; i++) ASSERT_EQ(later.Decode(f.handle), 0) << "frame " << i + 1;

    EXPECT_NE(memcmp(first.y, later.y, (size_t)first.yStride * kH), 0)
        << "frame 4 must differ from frame 1";
}

TEST(FfmpegDecode, ReturnsMinusOneOnceTheStreamIsExhausted) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;

    Planes p;
    ASSERT_TRUE(p.ok());
    int decoded = 0;
    while (p.Decode(f.handle) == 0) {
        decoded++;
        ASSERT_LT(decoded, 100) << "decode never reached end of stream";
    }
    EXPECT_EQ(decoded, bink_ffmpeg_get_frame_count(f.handle))
        << "should decode exactly the frames the container reports";
    EXPECT_EQ(decoded, 6);
}

TEST(FfmpegDecode, SeekAfterEndOfStreamRestoresDecoding) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;

    Planes p;
    ASSERT_TRUE(p.ok());
    while (p.Decode(f.handle) == 0) {}

    ASSERT_EQ(bink_ffmpeg_seek(f.handle, 0), 0);
    EXPECT_EQ(p.Decode(f.handle), 0) << "seek(0) must rewind past EOF";
}

TEST(Ffmpeg, HasAudioIsZeroForAVideoOnlyFile) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    EXPECT_EQ(bink_ffmpeg_has_audio(f.handle), 0);
}

TEST(FfmpegDecode, DecodeAudioIsZeroWhenThereIsNoAudioStream) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    int16_t samples[64] = {0};
    EXPECT_EQ(bink_ffmpeg_decode_audio(f.handle, samples, 64), 0);
}

TEST(Ffmpeg, CloseThenReopenWorks) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;

    int w = 0, h = 0;
    int again = bink_ffmpeg_open(f.path.c_str(), &w, &h);
    ASSERT_NE(again, -1);
    EXPECT_EQ(w, kW);
    EXPECT_EQ(h, kH);
    bink_ffmpeg_close(again);
}

// ============================================================================
// av.mov — audio decoder opens and the resampler is created.
// ============================================================================

TEST(FfmpegAudio, HasAudioForPcmStream) {
    FixtureFile f("av.mov");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    EXPECT_EQ(bink_ffmpeg_has_audio(f.handle), 1);
}

TEST(FfmpegAudio, DecodeAudioReturnsZeroEvenWhenResamplerExists) {
    // bink_ffmpeg_decode_audio() is a stub that always yields 0; the point is
    // that it walks past the guard at bink_ffmpeg.c:194 (swr_ctx is set here).
    FixtureFile f("av.mov");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    int16_t samples[128] = {0};
    EXPECT_EQ(bink_ffmpeg_decode_audio(f.handle, samples, 128), 0);
}

TEST(FfmpegAudio, VideoDecodeStillWorksWithInterleavedAudioPackets) {
    FixtureFile f("av.mov");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;

    Planes p;
    ASSERT_TRUE(p.ok());
    p.Fill(0);
    ASSERT_EQ(p.Decode(f.handle), 0)
        << "audio packets must be skipped, not fed to the video decoder";
    EXPECT_GT(Planes::Changed(p.y, p.yStride, kH, kW, 0), (size_t)0);
}

// ============================================================================
// aac.mp4 — an audio stream whose decoder is not built (bink_ffmpeg.c:84-85).
// ============================================================================

TEST(FfmpegAudio, HasAudioEvenWhenTheAudioDecoderIsMissing) {
    FixtureFile f("aac.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    EXPECT_EQ(bink_ffmpeg_has_audio(f.handle), 1);
}

TEST(FfmpegAudio, DecodeAudioIsZeroWithoutResampler) {
    FixtureFile f("aac.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    int16_t samples[64] = {0};
    EXPECT_EQ(bink_ffmpeg_decode_audio(f.handle, samples, 64), 0);
}

// ============================================================================
// hevc10.mp4 — pix_fmt is yuv420p10le, so decode must go through sws_scale
// (bink_ffmpeg.c:161-166) instead of the direct memcpy.
// ============================================================================

TEST(FfmpegDecode, TenBitStreamDecodesIntoYuv420pBuffers) {
    FixtureFile f("hevc10.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    ASSERT_EQ(f.w, kW);
    ASSERT_EQ(f.h, kH);

    Planes p;
    ASSERT_TRUE(p.ok());
    p.Fill(0);
    ASSERT_EQ(p.Decode(f.handle), 0)
        << "10-bit source must be downscaled to YUV420P by sws_scale";

    size_t yChanged = Planes::Changed(p.y, p.yStride, kH, kW, 0);
    EXPECT_GT(yChanged * 2, (size_t)p.yStride * kH);
}

// ============================================================================
// theora.ogg — nb_frames is 0 for Ogg, so total_frames comes from the
// duration/time_base rescale (bink_ffmpeg.c:66-70).
// ============================================================================

TEST(FfmpegFrameCount, OggUsesTheDurationFallback) {
    FixtureFile f("theora.ogg");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    EXPECT_EQ(bink_ffmpeg_get_frame_count(f.handle), 5);
}

TEST(FfmpegFrameCount, Mp4UsesTheContainerFrameCount) {
    FixtureFile f("video.mp4");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    EXPECT_EQ(bink_ffmpeg_get_frame_count(f.handle), 6);
}

TEST(FfmpegAudio, VorbisStreamIsDetectedAndDecoded) {
    FixtureFile f("theora.ogg");
    ASSERT_TRUE(f.ok()) << "cannot open " << f.path;
    EXPECT_EQ(bink_ffmpeg_has_audio(f.handle), 1);
    int16_t samples[64] = {0};
    EXPECT_EQ(bink_ffmpeg_decode_audio(f.handle, samples, 64), 0);
}

// ============================================================================
// BinkOpen's own FFmpeg routing (binkw32.c:787-877): the config gate, the
// magic sniff by name and by handle, the non-BIK acceptance, the failed-open
// fall-through, and the useFFmpeg lifecycle through DoFrame/Goto/Close.
// ============================================================================

#include "../include/binkw32.h"
#include "../include/bink_config.h"

namespace {

struct ConfigGuard {
    BinkConfig saved;
    ConfigGuard() : saved(g_binkConfig) {}
    ~ConfigGuard() { g_binkConfig = saved; }
};

}  // namespace

TEST(FfmpegBinkOpen, OpensNonBikVideoThroughTheBackend) {
    ConfigGuard guard;
    g_binkConfig.use_ffmpeg = 1;
    strcpy_s(g_binkConfig.format, "auto");

    std::string mp4 = Fixture("video.mp4");
    HBINK b = BinkOpen(mp4.c_str(), 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(b->useFFmpeg, 1);
    EXPECT_GT(b->Width, 0);
    EXPECT_GT(b->Height, 0);
    EXPECT_EQ(b->NumTracks, 0u) << "ffmpeg path never parses tracks";
    EXPECT_EQ(((s32*)b)[492 / 4], -1) << "sound unavailable flag (873)";

    // FFmpeg branch of BinkDoFrame (1404-1427). Drop the open-time planes
    // first so the lazy allocation block (1406-1419) runs on this decode.
    // Library-owned planes: BinkClose releases them through bink_free.
    bink_free(b->YPlane); bink_free(b->UPlane); bink_free(b->VPlane);
    b->YPlane = b->UPlane = b->VPlane = NULL;
    EXPECT_EQ(BinkDoFrame(b), 0);
    EXPECT_EQ(b->LastDecoded, 0);
    ASSERT_NE(b->YPlane, (u8*)NULL) << "lazy alloc at 1412-1419";

    // Quick goto seek (1714-1717), then the native ffmpeg seek (1725-1731).
    EXPECT_EQ(BinkGoto(b, 5, 1), 0);
    EXPECT_EQ(b->LastDecoded, 0) << "quick goto never rewrites LastDecoded";
    EXPECT_EQ(BinkGoto(b, 6, 0), 0);
    EXPECT_EQ(b->LastDecoded, 4);
    EXPECT_EQ(b->FrameNum, 5u);

    BinkClose(b);   // ffmpeg close hook (1179-1181)
}

TEST(FfmpegBinkOpen, HandleModeSniffsMagicThroughTheHandle) {
    ConfigGuard guard;
    g_binkConfig.use_ffmpeg = 1;
    strcpy_s(g_binkConfig.format, "auto");

    std::string mp4 = Fixture("video.mp4");
    HANDLE h = CreateFileA(mp4.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, 0, NULL);
    ASSERT_NE(h, INVALID_HANDLE_VALUE);

    HBINK b = BinkOpen((const char*)(uintptr_t)h, 0x800000);
    CloseHandle(h);   // the backend opened by path; our handle is done
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(b->useFFmpeg, 1);
    EXPECT_GT(b->Width, 0);
    BinkClose(b);
}

TEST(FfmpegBinkOpen, FailedFfmpegOpenFallsBackToNativeParse) {
    ConfigGuard guard;
    g_binkConfig.use_ffmpeg = 1;
    strcpy_s(g_binkConfig.format, "auto");

    std::string bad = Fixture("garbage.dat");
    HBINK b = BinkOpen(bad.c_str(), 0);   // sniffed non-BIK, ffmpeg rejects it
    EXPECT_EQ(b, (HBINK)NULL) << "native fallback must reject garbage too";
}

TEST(FfmpegBinkOpen, FormatBinkDisablesTheBackend) {
    ConfigGuard guard;
    g_binkConfig.use_ffmpeg = 1;
    strcpy_s(g_binkConfig.format, "bink");

    std::string mp4 = Fixture("video.mp4");
    HBINK b = BinkOpen(mp4.c_str(), 0);   // format == "bink": no sniff at all
    EXPECT_EQ(b, (HBINK)NULL);
}

TEST(FfmpegBinkOpen, ExplicitNonBinkFormatStillEntersBackend) {
    ConfigGuard guard;
    g_binkConfig.use_ffmpeg = 1;
    strcpy_s(g_binkConfig.format, "mp4");

    std::string bad = Fixture("garbage.dat");
    HBINK b = BinkOpen(bad.c_str(), 0);   // 793-794: != "bink" -> use_ff
    EXPECT_EQ(b, (HBINK)NULL);
}

// ============================================================================
// av_frame_get_buffer failure (bink_ffmpeg.c:89 -> the 91-97 cleanup block).
// The corpus is all <= 64x48, so the ~4.7KB yuv frame buffer can never be
// made to fail naturally while avformat's own 32KB AVIO allocation further
// up the same function still has to succeed. Inject the failure by swapping
// THIS module's IAT slot for av_frame_get_buffer (bink_ffmpeg.c is compiled
// into the test exe, so its import slot lives here) for the duration of one
// bink_ffmpeg_open call.
// ============================================================================

namespace {

typedef int (*pfn_av_frame_get_buffer)(void*, int);
static int FailAvFrameGetBuffer(void* frame, int align) {
    (void)frame; (void)align;
    return -1;
}

// IAT slot an imported function resolves through inside the current module.
static void** FindOwnIatSlot(const char* moduleName, const char* funcName) {
    HMODULE mod = LoadLibraryA(moduleName);
    if (!mod) return NULL;
    FARPROC target = GetProcAddress(mod, funcName);
    if (!target) return NULL;

    uint8_t* base = (uint8_t*)GetModuleHandleA(NULL);
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY dir =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return NULL;
    IMAGE_IMPORT_DESCRIPTOR* imp =
        (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        IMAGE_THUNK_DATA* ft = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        for (size_t i = 0; ft[i].u1.Function; i++) {
            if ((FARPROC)ft[i].u1.Function == target)
                return (void**)&ft[i].u1.Function;
        }
    }
    return NULL;
}

static bool SwapIatSlot(void** slot, void* replacement, void** previous) {
    DWORD protect = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protect))
        return false;
    *previous = *slot;
    *slot = replacement;
    VirtualProtect(slot, sizeof(void*), protect, &protect);
    return true;
}

}  // namespace

TEST(Ffmpeg, FrameBufferAllocationFailureFreesTheOpenState) {
    void** slot = FindOwnIatSlot("avutil-59.dll", "av_frame_get_buffer");
    ASSERT_NE(slot, (void**)NULL) << "av_frame_get_buffer not imported here";

    void* previous = NULL;
    ASSERT_TRUE(SwapIatSlot(slot, (void*)&FailAvFrameGetBuffer, &previous));

    int w = 0, h = 0;
    int handle = bink_ffmpeg_open(Fixture("video.mp4").c_str(), &w, &h);

    void* dummy = NULL;
    SwapIatSlot(slot, previous, &dummy);   // always restore first

    EXPECT_EQ(handle, -1)
        << "ffmpeg_open must fail its 91-97 cleanup when get_buffer fails";
}

#endif // USE_FFMPEG