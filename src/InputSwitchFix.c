// InputSwitchFix: fixes one wrong check in Windows' own language switcher (InputSwitch.dll, loaded by Explorer).
//
// The bug (seen in InputSwitch.dll 10.0.26100.1301, the first 24H2 release, and still in 10.0.26100.9949):
//   when Alt+Shift is used, msctf.dll inside the active program switches the language, and the switcher in Explorer
//   must only show its window. The code has a check for that, "if this hotkey is Alt+Shift, do not activate anything",
//   but it runs AFTER the function that hides the window, and that function has already reset the hotkey number to 0.
//   So the check never works, and Explorer sends the program the language it still believes to be current. If the program
//   has not switched yet (busy computer, quick press, Shift released before Alt), that is the OLD language.
//
// The fix: the check takes the hotkey type from the table entry the function already holds in rbx (the same field the
// function itself reads a few lines later) instead of the number that was just reset.
//
// The Windows file is not modified. Explorer loads this DLL, it loads the genuine InputSwitch.dll from System32 and
// corrects the check in memory. If the code does not look exactly as expected (for example Microsoft fixed it),
// nothing is changed and the switcher works as shipped.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef HRESULT (WINAPI *GetClassFn)(REFCLSID, REFIID, void **);
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static GetClassFn g_real;
__declspec(dllexport) volatile LONG InputSwitchFixState = 0;   // 0 = not run, 1 = fixed, 2 = code not recognised, 3 = write refused

// mov dl,1 / mov rcx,rdi / call Hide / movsxd rax,[rdi+index] / add rax,rax / lea rcx,[types] / cmp [rcx+rax*8],4 / je
static const short kCode[] = {
    0xB2,0x01, 0x48,0x8B,0xCF, 0xE8,-1,-1,-1,-1,
    0x48,0x63,0x87,-1,-1,0x00,0x00, 0x48,0x03,0xC0, 0x48,0x8D,0x0D,-1,-1,-1,-1, 0x83,0x3C,0xC1,0x04 };
enum { kLen = sizeof(kCode) / sizeof(kCode[0]), kFrom = 10, kBytes = kLen - kFrom, kLea = 20 };

static BOOL Match(const BYTE *p)
{
    for (int i = 0; i < kLen; i++)
        if (kCode[i] >= 0 && p[i] != (BYTE)kCode[i]) return FALSE;
    return TRUE;
}

static BOOL Has(const BYTE *from, const BYTE *to, const BYTE *what, int n)
{
    for (; from + n <= to; from++) {
        int i = 0;
        while (i < n && from[i] == what[i]) i++;
        if (i == n) return TRUE;
    }
    return FALSE;
}

static LONG Fix(HMODULE m)
{
    const BYTE *base = (const BYTE *)m;
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    const IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    DWORD image = nt->OptionalHeader.SizeOfImage;
    BYTE *hit = NULL;
    for (int n = 0; n < nt->FileHeader.NumberOfSections; n++, s++) {
        if (!(s->Characteristics & IMAGE_SCN_MEM_EXECUTE) || s->Misc.VirtualSize < 1024) continue;
        const BYTE *p = base + s->VirtualAddress, *end = p + s->Misc.VirtualSize - 512;
        for (; p < end; p++)
            if (*p == 0xB2 && Match(p)) {
                if (hit) return 2;                              // must be the only such place
                hit = (BYTE *)p;
            }
    }
    if (!hit || (DWORD)(hit - base) < 1024) return 2;
    // the address used by the old check must be the "type" column of the hotkey table
    const BYTE *types = hit + kLea + 7 + *(const LONG UNALIGNED *)(hit + kLea + 3);
    if (types < base + 12 || types + 96 > base + image) return 2;
    const DWORD *t = (const DWORD *)(types - 12);               // rows: modifiers, held keys, key, type
    static const DWORD want[6][4] = { {8,8,0x20,0}, {12,8,0x20,1}, {10,8,0x20,2}, {14,8,0x20,2}, {1,1,0x10,4}, {2,2,0x10,4} };
    for (int i = 0; i < 24; i++)
        if (t[i] != want[i / 4][i % 4]) return 2;
    // rbx must hold the table entry: loaded from the object above, its type read again below
    static const BYTE load[] = { 0x48,0x8B,0x59,0x60 }, use[] = { 0x8B,0x53,0x0C };
    if (!Has(hit - 0x160, hit, load, 4) || !Has(hit + kLen, hit + kLen + 0x90, use, 3)) return 2;

    BYTE code[kBytes];
    for (int i = 0; i < kBytes; i++) code[i] = 0x90;            // nop
    code[0] = 0x83; code[1] = 0x7B; code[2] = 0x0C; code[3] = 0x04;   // cmp dword ptr [rbx+0Ch], 4   (the je after it stays)
    DWORD old;
    if (!VirtualProtect(hit + kFrom, kBytes, PAGE_EXECUTE_READWRITE, &old)) return 3;
    for (int i = 0; i < kBytes; i++) ((volatile BYTE *)hit)[kFrom + i] = code[i];
    VirtualProtect(hit + kFrom, kBytes, old, &old);
    FlushInstructionCache(GetCurrentProcess(), hit + kFrom, kBytes);
    return 1;
}

static BOOL CALLBACK Init(PINIT_ONCE once, PVOID arg, PVOID *ctx)
{
    WCHAR path[MAX_PATH + 20];
    static const WCHAR name[] = L"\\InputSwitch.dll";
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    (void)once; (void)arg; (void)ctx;
    if (!n || n >= MAX_PATH) return TRUE;
    for (int i = 0; i < (int)(sizeof(name) / sizeof(name[0])); i++) path[n + i] = name[i];
#ifdef SELFTEST                                                 // test build only: another copy of the file can be checked
    GetEnvironmentVariableW(L"ISF_REAL", path, MAX_PATH);
#endif
    HMODULE real = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!real) return TRUE;
    InputSwitchFixState = Fix(real);
    g_real = (GetClassFn)(void *)GetProcAddress(real, "DllGetClassObject");
    return TRUE;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    InitOnceExecuteOnce(&g_once, Init, NULL, NULL);
    if (g_real) return g_real(clsid, iid, out);
    if (out) *out = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

// For the installer: does this Windows have the faulty code? Same check, inside the installer's own process.
LONG WINAPI InputSwitchFixProbe(void)
{
    InitOnceExecuteOnce(&g_once, Init, NULL, NULL);
    return InputSwitchFixState;
}

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

BOOL WINAPI DllMainCRTStartup(HINSTANCE self, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(self);
    return TRUE;
}
