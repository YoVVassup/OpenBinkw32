#include <windows.h>
#include <stdio.h>

typedef void* HBINK;
typedef HBINK (__stdcall *pfn_BinkOpen)(const char*, unsigned int);
typedef void  (__stdcall *pfn_BinkClose)(HBINK);
typedef void  (__stdcall *pfn_BinkSetSoundSystem)(void*, int);

int main(int argc, char** argv) {
    HMODULE hMod = LoadLibraryA("binkw32.dll");
    if (!hMod) { printf("FAIL: LoadLibrary %lu\n", GetLastError()); return 1; }
    printf("DLL loaded\n");

    // Test 1: by decorated name
    pfn_BinkOpen fnByName = (pfn_BinkOpen)GetProcAddress(hMod, "_BinkOpen@8");
    printf("_BinkOpen@8 by name = %p\n", fnByName);

    // Test 2: by ordinal 34
    pfn_BinkOpen fnByOrd = (pfn_BinkOpen)GetProcAddress(hMod, (LPCSTR)34);
    printf("BinkOpen by ordinal 34 = %p\n", fnByOrd);

    // Test 3: BinkSetSoundSystem by decorated name
    pfn_BinkSetSoundSystem fnSound = (pfn_BinkSetSoundSystem)GetProcAddress(hMod, "_BinkSetSoundSystem@8");
    printf("_BinkSetSoundSystem@8 = %p\n", fnSound);

    // Test 4: BinkSetSoundSystem by ordinal 49
    pfn_BinkSetSoundSystem fnSoundOrd = (pfn_BinkSetSoundSystem)GetProcAddress(hMod, (LPCSTR)49);
    printf("BinkSetSoundSystem by ordinal 49 = %p\n", fnSoundOrd);

    // Actually open a file
    if (fnByOrd) {
        const char* bikPath = (argc > 1) ? argv[1] : "s03_f00e.bik";
        HBINK bk = fnByOrd(bikPath, 0);
        printf("BinkOpen(\"%s\") returned %p\n", bikPath, bk);
        if (bk) {
            pfn_BinkClose fnClose = (pfn_BinkClose)GetProcAddress(hMod, "_BinkClose@4");
            if (fnClose) fnClose(bk);
            printf("BinkClose OK\n");
        }
    }

    FreeLibrary(hMod);
    return 0;
}
