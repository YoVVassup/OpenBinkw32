/* ============================================================================
 * alloc_profile — allocation profile for one Bink open/decode/close cycle.
 *
 * Usage: alloc_profile <dll> <file.bik> [frames]   (frames default: 10)
 *
 * Hooks the DLL allocator through RADSetMemory and records every bink_malloc /
 * bink_free made during three phases: BinkOpen, BinkDoFrame/BinkCopyToBuffer
 * decoding, and BinkClose. Reports:
 *   - allocation calls and bytes per phase, free calls and bytes;
 *   - size distribution (min/median/p90/max and buckets);
 *   - lifetime categories (open->close, open->open, decode->decode, ...);
 *   - per-frame decode churn and repeated sizes;
 *   - live blocks/bytes after open, after decode, after close and peaked.
 *
 * The streaming staging buffer from bink_stage_alloc calls VirtualAlloc
 * directly and does not pass through RADSetMemory. The tool patches the
 * DLL's VirtualAlloc/VirtualFree import entries to record that buffer too, at
 * its committed size (page-rounded). With the hook set, the plane and bundle
 * buffers go through the hook like every other bink_malloc allocation.
 * See docs/benchmarks.md.
 * ========================================================================== */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void* HBINK;
typedef HBINK (__stdcall *pfn_BinkOpen)(const char*, unsigned int);
typedef void (__stdcall *pfn_BinkClose)(HBINK);
typedef int (__stdcall *pfn_BinkDoFrame)(HBINK);
typedef int (__stdcall *pfn_BinkNextFrame)(HBINK);
typedef int (__stdcall *pfn_BinkCopyToBuffer)(HBINK, void*, int, int, int, int,
                                              int);
typedef void (__stdcall *pfn_BinkGetSummary)(HBINK, void*);
typedef void (__stdcall *pfn_RadSetMemory)(void*, void*);

#define BINKSURFACE565 10

typedef LPVOID (WINAPI *fn_VirtualAlloc)(LPVOID, SIZE_T, DWORD, DWORD);
typedef BOOL (WINAPI *fn_VirtualFree)(LPVOID, SIZE_T, DWORD);
static fn_VirtualAlloc g_realVirtualAlloc = NULL;
static fn_VirtualFree g_realVirtualFree = NULL;

enum { PHASE_NONE = 0, PHASE_OPEN = 1, PHASE_DECODE = 2, PHASE_CLOSE = 3 };
enum { KIND_HEAP = 0, KIND_VIRTUAL = 1 };

typedef struct {
    void* ptr;
    unsigned size;
    int kind;
    int birth_phase;
    int birth_frame;
    int death_phase;
    int death_frame;
    int live;
} AllocRec;

typedef struct {
    unsigned size;
    int count;
} SizeCount;

static AllocRec* g_recs = NULL;
static int g_nrecs = 0;
static int g_cap = 0;

static int g_phase = PHASE_NONE;
static int g_frame = -1;

static long long g_live_blocks = 0, g_live_bytes = 0;
static long long g_peak_blocks = 0, g_peak_bytes = 0;
static long long g_alloc_calls = 0, g_alloc_bytes = 0;
static long long g_free_calls = 0, g_free_bytes = 0;
static long long g_phase_alloc[4], g_phase_alloc_bytes[4];
static long long g_phase_free[4], g_phase_free_bytes[4];
static long long g_virtual_calls = 0, g_virtual_bytes = 0;
static long long* g_frame_allocs = NULL;
static long long* g_frame_frees = NULL;
static int g_frame_cap = 0;

static int add_record(void* p, unsigned size, int kind) {
    if (g_nrecs == g_cap) {
        int nc = g_cap ? g_cap * 2 : 256;
        AllocRec* nr = (AllocRec*)realloc(g_recs, (size_t)nc * sizeof(AllocRec));
        if (!nr) return 0;
        g_recs = nr;
        g_cap = nc;
    }
    AllocRec* r = &g_recs[g_nrecs++];
    r->ptr = p;
    r->size = size;
    r->kind = kind;
    r->birth_phase = g_phase;
    r->birth_frame = (g_phase == PHASE_DECODE) ? g_frame : -1;
    r->death_phase = PHASE_NONE;
    r->death_frame = -1;
    r->live = 1;
    return 1;
}

static int record_alloc(void* p, unsigned size, int kind) {
    if (!add_record(p, size, kind)) return 0;
    g_alloc_calls++;
    g_alloc_bytes += size;
    g_live_blocks++;
    g_live_bytes += size;
    if (kind == KIND_VIRTUAL) {
        g_virtual_calls++;
        g_virtual_bytes += size;
    }
    if (g_live_blocks > g_peak_blocks) g_peak_blocks = g_live_blocks;
    if (g_live_bytes > g_peak_bytes) g_peak_bytes = g_live_bytes;
    if (g_phase != PHASE_NONE) {
        g_phase_alloc[g_phase]++;
        g_phase_alloc_bytes[g_phase] += size;
    }
    if (g_phase == PHASE_DECODE && g_frame >= 0 && g_frame < g_frame_cap) {
        g_frame_allocs[g_frame]++;
    }
    return 1;
}

static int release_record(void* ptr, int kind) {
    for (int i = g_nrecs - 1; i >= 0; i--) {
        AllocRec* r = &g_recs[i];
        if (!r->live || r->kind != kind || r->ptr != ptr) continue;
        r->live = 0;
        r->death_phase = g_phase;
        r->death_frame = (g_phase == PHASE_DECODE) ? g_frame : -1;
        g_live_blocks--;
        g_live_bytes -= r->size;
        g_free_calls++;
        g_free_bytes += r->size;
        if (g_phase != PHASE_NONE) {
            g_phase_free[g_phase]++;
            g_phase_free_bytes[g_phase] += r->size;
        }
        if (g_phase == PHASE_DECODE && g_frame >= 0 &&
            g_frame < g_frame_cap) {
            g_frame_frees[g_frame]++;
        }
        return 1;
    }
    return 0;
}

static void* __cdecl hook_malloc(unsigned int size) {
    void* p = malloc(size);
    if (!p) return NULL;
    if (!record_alloc(p, size, KIND_HEAP)) {
        free(p);
        return NULL;
    }
    return p;
}

static void __cdecl hook_free(void* ptr) {
    if (!ptr) return;
    /* Should not happen: every hook_malloc pointer is recorded. */
    if (!release_record(ptr, KIND_HEAP))
        fprintf(stderr, "alloc_profile: free of untracked pointer %p\n", ptr);
    free(ptr);
}

/* bink_stage_alloc calls VirtualAlloc directly, so RADSetMemory never sees the
 * streaming staging buffer. The DLL import entries point at these hooks. A
 * staging block takes two calls: MEM_RESERVE (create the region) and MEM_COMMIT
 * (make the pages real). MEM_RESERVE alone is not recorded; the call with
 * MEM_COMMIT records one block at its committed size. MEM_RELEASE frees it. */
static LPVOID WINAPI hook_VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type,
                                       DWORD prot) {
    LPVOID p = g_realVirtualAlloc(addr, size, type, prot);
    if (p && (type & MEM_COMMIT))
        record_alloc(p, (unsigned)size, KIND_VIRTUAL);
    return p;
}

static BOOL WINAPI hook_VirtualFree(LPVOID addr, SIZE_T size, DWORD type) {
    BOOL ok = g_realVirtualFree(addr, size, type);
    if (ok && (type & MEM_RELEASE)) release_record(addr, KIND_VIRTUAL);
    return ok;
}

typedef struct {
    const char* name;
    void* hook;
    void* orig;
    int count;
} ImportPatch;

static int walk_imports(HMODULE h, ImportPatch* patches, int n, int install) {
    BYTE* base = (BYTE*)h;
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
    IMAGE_NT_HEADERS* nt;
    IMAGE_DATA_DIRECTORY dir;
    IMAGE_IMPORT_DESCRIPTOR* desc;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return 0;
    desc = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress);
    for (; desc->Name; desc++) {
        IMAGE_THUNK_DATA* first;
        IMAGE_THUNK_DATA* orig;
        if (!desc->OriginalFirstThunk) continue;
        first = (IMAGE_THUNK_DATA*)(base + desc->FirstThunk);
        orig = (IMAGE_THUNK_DATA*)(base + desc->OriginalFirstThunk);
        for (; orig->u1.AddressOfData; orig++, first++) {
            IMAGE_IMPORT_BY_NAME* ibn;
            const char* fname;
            if (IMAGE_SNAP_BY_ORDINAL(orig->u1.Ordinal)) continue;
            ibn = (IMAGE_IMPORT_BY_NAME*)(base +
                                          (DWORD)orig->u1.AddressOfData);
            fname = (const char*)ibn->Name;
            for (int k = 0; k < n; k++) {
                void** slot;
                DWORD oldProt = 0;
                if (strcmp(fname, patches[k].name) != 0) continue;
                slot = (void**)&first->u1.Function;
                if (install) {
                    if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE,
                                       &oldProt)) {
                        patches[k].orig = *slot;
                        *slot = patches[k].hook;
                        VirtualProtect(slot, sizeof(void*), oldProt, &oldProt);
                        patches[k].count++;
                    }
                } else if (patches[k].orig && *slot == patches[k].hook) {
                    if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE,
                                       &oldProt)) {
                        *slot = patches[k].orig;
                        VirtualProtect(slot, sizeof(void*), oldProt, &oldProt);
                    }
                }
            }
        }
    }
    return 1;
}

static int cmp_u32(const void* a, const void* b) {
    unsigned x = *(const unsigned*)a, y = *(const unsigned*)b;
    return (x > y) - (x < y);
}

static int cmp_count_desc(const void* a, const void* b) {
    const SizeCount* x = (const SizeCount*)a;
    const SizeCount* y = (const SizeCount*)b;
    if (x->count != y->count) return (y->count > x->count) - (y->count < x->count);
    return (x->size > y->size) - (x->size < y->size);
}

static const char* phase_name(int phase) {
    switch (phase) {
    case PHASE_OPEN: return "open";
    case PHASE_DECODE: return "decode";
    case PHASE_CLOSE: return "close";
    default: return "other";
    }
}

static void print_report(const char* file, int decoded,
                         long long live_open_blocks, long long live_open_bytes,
                         long long live_decode_blocks, long long live_decode_bytes,
                         long long live_close_blocks, long long live_close_bytes) {
    printf("file=%s frames=%d\n", file, decoded);
    printf("total: allocs=%lld bytes=%lld frees=%lld freed_bytes=%lld\n",
           g_alloc_calls, g_alloc_bytes, g_free_calls, g_free_bytes);
    printf("live: after_open=%lld blocks/%lld bytes, after_decode=%lld blocks/%lld bytes, "
           "after_close=%lld blocks/%lld bytes\n",
           live_open_blocks, live_open_bytes, live_decode_blocks,
           live_decode_bytes, live_close_blocks, live_close_bytes);
    printf("peak: blocks=%lld bytes=%lld\n", g_peak_blocks, g_peak_bytes);
    printf("staging: VirtualAlloc allocs=%lld committed_bytes=%lld "
           "(included in totals and peak)\n", g_virtual_calls, g_virtual_bytes);

    printf("phase table (allocs bytes, frees freed_bytes):\n");
    for (int p = PHASE_OPEN; p <= PHASE_CLOSE; p++) {
        printf("  %-6s allocs=%lld bytes=%lld frees=%lld freed_bytes=%lld\n",
               phase_name(p), g_phase_alloc[p], g_phase_alloc_bytes[p],
               g_phase_free[p], g_phase_free_bytes[p]);
    }

    if (g_nrecs > 0) {
        static const unsigned bounds[] = {
            64u, 256u, 1024u, 4096u, 16384u, 65536u, 262144u, 1048576u
        };
        const size_t nb = sizeof(bounds) / sizeof(bounds[0]);
        long long bucket_count[9] = { 0 };
        long long bucket_bytes[9] = { 0 };
        unsigned* sizes = (unsigned*)malloc((size_t)g_nrecs * sizeof(unsigned));
        for (int i = 0; i < g_nrecs; i++) {
            unsigned s = g_recs[i].size;
            size_t b = 0;
            while (b < nb && s > bounds[b]) b++;
            bucket_count[b]++;
            bucket_bytes[b] += s;
            if (sizes) sizes[i] = s;
        }
        if (sizes) {
            qsort(sizes, (size_t)g_nrecs, sizeof(unsigned), cmp_u32);
            printf("size: min=%u median=%u p90=%u max=%u\n", sizes[0],
                   sizes[g_nrecs / 2], sizes[(g_nrecs * 90) / 100],
                   sizes[g_nrecs - 1]);
            free(sizes);
        }
        for (size_t b = 0; b <= nb; b++) {
            if (!bucket_count[b]) continue;
            if (b == 0)
                printf("  <=%u: count=%lld bytes=%lld\n", bounds[0],
                       bucket_count[b], bucket_bytes[b]);
            else if (b == nb)
                printf("  >%u: count=%lld bytes=%lld\n", bounds[nb - 1],
                       bucket_count[b], bucket_bytes[b]);
            else
                printf("  %u..%u: count=%lld bytes=%lld\n", bounds[b - 1] + 1,
                       bounds[b], bucket_count[b], bucket_bytes[b]);
        }
    }

    printf("lifetimes:\n");
    for (int bp = PHASE_OPEN; bp <= PHASE_CLOSE; bp++) {
        for (int dp = PHASE_OPEN; dp <= PHASE_CLOSE; dp++) {
            long long count = 0, bytes = 0;
            long long frame_life_sum = 0, frame_life_max = 0;
            for (int i = 0; i < g_nrecs; i++) {
                const AllocRec* r = &g_recs[i];
                if (r->live || r->birth_phase != bp || r->death_phase != dp)
                    continue;
                count++;
                bytes += r->size;
                if (bp == PHASE_DECODE && dp == PHASE_DECODE) {
                    long long life = r->death_frame - r->birth_frame;
                    frame_life_sum += life;
                    if (life > frame_life_max) frame_life_max = life;
                }
            }
            if (!count) continue;
            printf("  %s->%s: count=%lld bytes=%lld", phase_name(bp),
                   phase_name(dp), count, bytes);
            if (bp == PHASE_DECODE && dp == PHASE_DECODE)
                printf(" avg_frames=%.2f max_frames=%lld",
                       (double)frame_life_sum / (double)count, frame_life_max);
            printf("\n");
        }
    }

    if (decoded > 0 && g_frame_cap > 0) {
        long long min_a = -1, max_a = 0, sum_a = 0;
        long long min_f = -1, max_f = 0, sum_f = 0;
        int frames_with_alloc = 0;
        for (int f = 0; f < decoded && f < g_frame_cap; f++) {
            long long a = g_frame_allocs[f];
            long long fr = g_frame_frees[f];
            if (a > 0) frames_with_alloc++;
            if (min_a < 0 || a < min_a) min_a = a;
            if (a > max_a) max_a = a;
            sum_a += a;
            if (min_f < 0 || fr < min_f) min_f = fr;
            if (fr > max_f) max_f = fr;
            sum_f += fr;
        }
        if (min_a < 0) min_a = 0;
        if (min_f < 0) min_f = 0;
        printf("per_frame: allocs min=%lld avg=%.2f max=%lld (frames with allocs=%d), "
               "frees min=%lld avg=%.2f max=%lld\n",
               min_a, (double)sum_a / decoded, max_a, frames_with_alloc,
               min_f, (double)sum_f / decoded, max_f);
    }

    /* Repeated allocation sizes during decode: the signal for per-frame churn. */
    {
        int n = 0;
        for (int i = 0; i < g_nrecs; i++)
            if (g_recs[i].birth_phase == PHASE_DECODE) n++;
        unsigned* ds = n ? (unsigned*)malloc((size_t)n * sizeof(unsigned)) : NULL;
        SizeCount* groups = n ? (SizeCount*)malloc((size_t)n * sizeof(SizeCount)) : NULL;
        if (ds && groups) {
            int k = 0, ng = 0;
            for (int i = 0; i < g_nrecs; i++)
                if (g_recs[i].birth_phase == PHASE_DECODE)
                    ds[k++] = g_recs[i].size;
            qsort(ds, (size_t)n, sizeof(unsigned), cmp_u32);
            for (int i = 0; i < n; i++) {
                if (ng && groups[ng - 1].size == ds[i]) groups[ng - 1].count++;
                else {
                    groups[ng].size = ds[i];
                    groups[ng].count = 1;
                    ng++;
                }
            }
            qsort(groups, (size_t)ng, sizeof(SizeCount), cmp_count_desc);
            printf("decode sizes by count (top 8):\n");
            for (int i = 0; i < ng && i < 8; i++) {
                printf("  size=%u allocs=%d bytes=%lld\n", groups[i].size,
                       groups[i].count,
                       (long long)groups[i].size * groups[i].count);
            }
        }
        free(ds);
        free(groups);
    }

    if (g_live_blocks != 0) {
        printf("outstanding: %lld blocks %lld bytes (not freed after close)\n",
               g_live_blocks, g_live_bytes);
        int shown = 0;
        for (int i = 0; i < g_nrecs && shown < 10; i++) {
            if (!g_recs[i].live) continue;
            printf("  %p size=%u born=%s\n", g_recs[i].ptr, g_recs[i].size,
                   phase_name(g_recs[i].birth_phase));
            shown++;
        }
    }

    printf("RESULT file=%s frames=%d alloc_calls=%lld alloc_bytes=%lld "
           "free_calls=%lld peak_live_blocks=%lld peak_live_bytes=%lld "
           "live_after_close=%lld decode_allocs=%lld decode_bytes=%lld "
           "virtual_allocs=%lld virtual_bytes=%lld\n",
           file, decoded, g_alloc_calls, g_alloc_bytes, g_free_calls,
           g_peak_blocks, g_peak_bytes, live_close_blocks,
           g_phase_alloc[PHASE_DECODE], g_phase_alloc_bytes[PHASE_DECODE],
           g_virtual_calls, g_virtual_bytes);
}

int main(int argc, char** argv) {
    HMODULE h;
    pfn_BinkOpen open_fn;
    pfn_BinkClose close_fn;
    pfn_BinkDoFrame do_fn;
    pfn_BinkNextFrame next_fn;
    pfn_BinkCopyToBuffer copy_fn;
    pfn_BinkGetSummary summary_fn;
    pfn_RadSetMemory setmem_fn;
    unsigned char summary[512];
    unsigned width = 0, height = 0;
    int pitch;
    unsigned char* buffer;
    HBINK b;
    int max_frames = (argc > 3) ? atoi(argv[3]) : 10;
    int decoded = 0;
    long long live_open_blocks, live_open_bytes;
    long long live_decode_blocks, live_decode_bytes;
    long long live_close_blocks, live_close_bytes;
    ImportPatch patches[2];
    HMODULE k32;

    if (argc < 3) {
        printf("usage: %s <dll> <file.bik> [frames]\n", argv[0]);
        return 2;
    }
    if (max_frames < 1) max_frames = 1;

    h = LoadLibraryA(argv[1]);
    if (!h) {
        printf("ERROR: LoadLibraryA(%s) failed: %lu\n", argv[1], GetLastError());
        return 1;
    }
    open_fn = (pfn_BinkOpen)(void*)GetProcAddress(h, "_BinkOpen@8");
    close_fn = (pfn_BinkClose)(void*)GetProcAddress(h, "_BinkClose@4");
    do_fn = (pfn_BinkDoFrame)(void*)GetProcAddress(h, "_BinkDoFrame@4");
    next_fn = (pfn_BinkNextFrame)(void*)GetProcAddress(h, "_BinkNextFrame@4");
    copy_fn = (pfn_BinkCopyToBuffer)(void*)GetProcAddress(h, "_BinkCopyToBuffer@28");
    summary_fn = (pfn_BinkGetSummary)(void*)GetProcAddress(h, "_BinkGetSummary@8");
    setmem_fn = (pfn_RadSetMemory)(void*)GetProcAddress(h, "_RADSetMemory@8");
    if (!open_fn || !close_fn || !do_fn || !next_fn || !copy_fn ||
        !summary_fn || !setmem_fn) {
        printf("ERROR: required Bink export missing\n");
        FreeLibrary(h);
        return 1;
    }

    patches[0].name = "VirtualAlloc";
    patches[0].hook = (void*)hook_VirtualAlloc;
    patches[0].orig = NULL;
    patches[0].count = 0;
    patches[1].name = "VirtualFree";
    patches[1].hook = (void*)hook_VirtualFree;
    patches[1].orig = NULL;
    patches[1].count = 0;
    k32 = GetModuleHandleA("kernel32.dll");
    g_realVirtualAlloc = (fn_VirtualAlloc)(void*)GetProcAddress(
        k32, "VirtualAlloc");
    g_realVirtualFree = (fn_VirtualFree)(void*)GetProcAddress(
        k32, "VirtualFree");
    if (!g_realVirtualAlloc || !g_realVirtualFree ||
        !walk_imports(h, patches, 2, 1) || patches[0].count == 0) {
        printf("ERROR: could not hook VirtualAlloc/VirtualFree imports\n");
        FreeLibrary(h);
        return 1;
    }
    g_frame_cap = max_frames;
    g_frame_allocs = (long long*)calloc((size_t)g_frame_cap, sizeof(long long));
    g_frame_frees = (long long*)calloc((size_t)g_frame_cap, sizeof(long long));
    if (!g_frame_allocs || !g_frame_frees) {
        printf("ERROR: out of memory\n");
        walk_imports(h, patches, 2, 0);
        FreeLibrary(h);
        return 1;
    }

    setmem_fn((void*)hook_malloc, (void*)hook_free);

    g_phase = PHASE_OPEN;
    b = open_fn(argv[2], 0);
    if (!b) {
        printf("ERROR: BinkOpen failed: %s\n", argv[2]);
        setmem_fn(NULL, NULL);
        walk_imports(h, patches, 2, 0);
        FreeLibrary(h);
        return 1;
    }
    live_open_blocks = g_live_blocks;
    live_open_bytes = g_live_bytes;

    memset(summary, 0, sizeof(summary));
    summary_fn(b, summary);
    memcpy(&width, summary, sizeof(width));
    memcpy(&height, summary + 4, sizeof(height));
    pitch = (int)((width * 2u + 15u) & ~15u);
    buffer = (unsigned char*)malloc((size_t)pitch * (size_t)height);
    if (!buffer) {
        printf("ERROR: decode buffer allocation failed\n");
        close_fn(b);
        setmem_fn(NULL, NULL);
        walk_imports(h, patches, 2, 0);
        FreeLibrary(h);
        return 1;
    }

    for (int i = 0; i < max_frames; i++) {
        g_frame = i;
        g_phase = PHASE_DECODE;
        if (do_fn(b) != 0) break;
        copy_fn(b, buffer, pitch, (int)height, 0, 0, BINKSURFACE565);
        decoded++;
        if (i + 1 < max_frames) next_fn(b);
    }
    free(buffer);
    live_decode_blocks = g_live_blocks;
    live_decode_bytes = g_live_bytes;

    g_phase = PHASE_CLOSE;
    close_fn(b);
    g_phase = PHASE_NONE;
    g_frame = -1;
    live_close_blocks = g_live_blocks;
    live_close_bytes = g_live_bytes;

    setmem_fn(NULL, NULL);
    walk_imports(h, patches, 2, 0);
    print_report(argv[2], decoded, live_open_blocks, live_open_bytes,
                 live_decode_blocks, live_decode_bytes, live_close_blocks,
                 live_close_bytes);

    free(g_recs);
    free(g_frame_allocs);
    free(g_frame_frees);
    FreeLibrary(h);
    return 0;
}
