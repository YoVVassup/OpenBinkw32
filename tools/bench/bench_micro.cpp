// Google Benchmark microbenchmarks for openbinkw32 hot kernels.
//
// Covers the three kernels named in the optimization roadmap step 0:
//   - blit:  RGB565 row kernels (table / SSE2 / AVX2) at 640 and 1920 px
//   - IDCT:  8x8 put/add (scalar / SSE2 / AVX2)
//   - Huffman: bink_huff_value (BinkTree.lut fast path, via wrapper)
//
// Build (fetches google/benchmark once):
//   cmake -S . -B build -A Win32 -DBINK_BUILD_MICROBENCH=ON
//   cmake --build build --config Release --target bench_micro
// Run:
//   build/Release/bench_micro.exe [--benchmark_filter=...]

#include <benchmark/benchmark.h>
#include <cstdint>
#include <cstring>

extern "C" {
#include "bink_bitstream.h"
#include "bink_vlc.h"
#include "bink_video_decoder.h"
}

// Kernels from src/bink_blit.c and src/bink_video_decoder.c.
extern "C" {
void blit_init_tables(void);
void blit_row_565_tbl(const uint8_t* yLine, const uint8_t* u0,
                      const uint8_t* v0, uint16_t* dstLine, int x0,
                      int outW, int gray, int y0);
void blit_row_565_sse2(const uint8_t* yLine, const uint8_t* u0,
                       const uint8_t* v0, uint16_t* dstLine, int x0,
                       int outW, int gray, int y0);
void blit_row_565_avx2(const uint8_t* yLine, const uint8_t* u0,
                       const uint8_t* v0, uint16_t* dstLine, int x0,
                       int outW, int gray, int y0);

void bink_idct_put_scalar(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_add_scalar(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_put_sse2(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_add_sse2(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_put_avx2(uint8_t* dst, int stride, int32_t block[64]);
void bink_idct_add_avx2(uint8_t* dst, int stride, int32_t block[64]);
}

// ---------------------------------------------------------------------------
// Shared buffers
// ---------------------------------------------------------------------------

static constexpr int MAX_W = 1920;
static uint8_t g_y[MAX_W];
static uint8_t g_u[MAX_W / 2];
static uint8_t g_v[MAX_W / 2];
static uint16_t g_dst[MAX_W + 64];
static int32_t g_block[64];
static uint8_t g_idct_dst[8 * 16];

static uint8_t g_bitData[65536];

static void InitBenchData() {
    static bool done = false;
    if (done) return;
    blit_init_tables();
    for (int i = 0; i < MAX_W; ++i) g_y[i] = (uint8_t)((i * 7 + 13) & 0xFF);
    for (int i = 0; i < MAX_W / 2; ++i) {
        g_u[i] = (uint8_t)((i * 5 + 64) & 0xFF);
        g_v[i] = (uint8_t)((i * 3 + 192) & 0xFF);
    }
    for (int i = 0; i < 64; ++i)
        g_block[i] = (i == 0) ? 900 : ((i % 7) - 3) * 37;
    for (int i = 0; i < 8 * 16; ++i) g_idct_dst[i] = (uint8_t)(i * 11);
    for (int i = 0; i < (int)sizeof(g_bitData); ++i)
        g_bitData[i] = (uint8_t)((i * 37 + 11) & 0xFF);
    done = true;
}

// ---------------------------------------------------------------------------
// Blit: RGB565 row
// ---------------------------------------------------------------------------

template <void (*RowFn)(const uint8_t*, const uint8_t*, const uint8_t*,
                        uint16_t*, int, int, int, int)>
static void BM_Blit565Row(benchmark::State& state) {
    InitBenchData();
    const int w = (int)state.range(0);
    for (auto _ : state) {
        RowFn(g_y, g_u, g_v, g_dst, 0, w, 0, 0);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * w);
    state.SetBytesProcessed(state.iterations() * w * 2);
}

static void BM_Blit565_Tbl(benchmark::State& state) {
    BM_Blit565Row<blit_row_565_tbl>(state);
}
static void BM_Blit565_SSE2(benchmark::State& state) {
    BM_Blit565Row<blit_row_565_sse2>(state);
}
static void BM_Blit565_AVX2(benchmark::State& state) {
    BM_Blit565Row<blit_row_565_avx2>(state);
}

BENCHMARK(BM_Blit565_Tbl)->Arg(640)->Arg(1920)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Blit565_SSE2)->Arg(640)->Arg(1920)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Blit565_AVX2)->Arg(640)->Arg(1920)->Unit(benchmark::kMicrosecond);

// ---------------------------------------------------------------------------
// IDCT: 8x8 put / add
// ---------------------------------------------------------------------------

template <void (*Fn)(uint8_t*, int, int32_t[64])>
static void BM_Idct(benchmark::State& state) {
    InitBenchData();
    for (auto _ : state) {
        Fn(g_idct_dst, 16, g_block);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations());
    state.SetBytesProcessed(state.iterations() * 64);
}

static void BM_IdctPut_Scalar(benchmark::State& state) {
    BM_Idct<bink_idct_put_scalar>(state);
}
static void BM_IdctAdd_Scalar(benchmark::State& state) {
    BM_Idct<bink_idct_add_scalar>(state);
}
static void BM_IdctPut_SSE2(benchmark::State& state) {
    BM_Idct<bink_idct_put_sse2>(state);
}
static void BM_IdctAdd_SSE2(benchmark::State& state) {
    BM_Idct<bink_idct_add_sse2>(state);
}
static void BM_IdctPut_AVX2(benchmark::State& state) {
    BM_Idct<bink_idct_put_avx2>(state);
}
static void BM_IdctAdd_AVX2(benchmark::State& state) {
    BM_Idct<bink_idct_add_avx2>(state);
}

BENCHMARK(BM_IdctPut_Scalar)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_IdctAdd_Scalar)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_IdctPut_SSE2)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_IdctAdd_SSE2)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_IdctPut_AVX2)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_IdctAdd_AVX2)->Unit(benchmark::kMicrosecond);

// ---------------------------------------------------------------------------
// Huffman symbol decode
// ---------------------------------------------------------------------------

static BinkTree MakeHuffTree(int vlc_num) {
    BinkTree tree;
    std::memset(&tree, 0, sizeof(tree));
    tree.vlc_num = vlc_num;
    for (int i = 0; i < 16; ++i) tree.syms[i] = (uint8_t)i;
    tree.maxbits = bink_tree_lens_table[vlc_num][15];
    for (int i = 0; i < 128; ++i) {
        tree.lut[i].val = tree.syms[bink_vlc_tables[vlc_num][i].symbol];
        tree.lut[i].bits = bink_vlc_tables[vlc_num][i].bits;
    }
    return tree;
}

static void BM_HuffValue(benchmark::State& state) {
    InitBenchData();
    const int N = 4096; /* at most 7 bits each: 3.5 KB of the 64 KB buffer */
    BinkTree tree = MakeHuffTree((int)state.range(0));
    for (auto _ : state) {
        BINKBITSTREAM bs;
        std::memset(&bs, 0, sizeof(bs));
        bs.buffer = g_bitData;
        bs.bufferRemaining = (int)sizeof(g_bitData);
        uint32_t acc = 0;
        for (int i = 0; i < N; ++i)
            acc += (uint32_t)bink_huff_value_wrapper(&bs, &tree);
        benchmark::DoNotOptimize(acc);
    }
    state.SetItemsProcessed(state.iterations() * N);
}

BENCHMARK(BM_HuffValue)->Arg(0)->Arg(13)->Unit(benchmark::kMicrosecond);

BENCHMARK_MAIN();
