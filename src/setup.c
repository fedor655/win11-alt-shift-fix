// AltShiftFix-Setup: installs, updates or removes InputSwitchFix.dll for the current user.
// Needs no administrator rights and never touches a file that belongs to Windows.
//
//   AltShiftFix-Setup.exe               ask what to do
//   AltShiftFix-Setup.exe /install      install or update
//   AltShiftFix-Setup.exe /uninstall    remove
//   AltShiftFix-Setup.exe /status       is the fix active in Explorer?
//   AltShiftFix-Setup.exe /probe        does this Windows have the faulty code? (changes nothing)
//   options: /quiet (no windows, see the exit code)   /norestart (leave Explorer alone)   /lang:en   /lang:ru
//
// What an installation is: two files in %LOCALAPPDATA%\Programs\AltShiftFix, one COM registration for this user
// (HKCU\Software\Classes\CLSID\{B9BC2A50-...}\InProcServer32) and one entry in "Installed apps".
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <psapi.h>
#include <aclapi.h>
#include <sddl.h>
#include <wchar.h>
#include "version.h"

#define WIDE2(x) L##x
#define WIDE(x) WIDE2(x)
#define VERSION WIDE(VERSION_STR)
#define HOME L"https://github.com/fedor655/win11-alt-shift-fix"
#define DLL_NAME L"InputSwitchFix.dll"
#define COM_KEY L"Software\\Classes\\CLSID\\{B9BC2A50-43C3-41AA-A086-5DB14E184BAE}"
#define APP_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AltShiftFix"
#define LONGPATH 1024

enum { DONE = 0, FAILED = 1, NOT_NEEDED = 2, CANCELLED = 3, BUSY = 4, NOT_INSTALLED = 5, FOREIGN = 6 };
enum { CMD_ASK, CMD_INSTALL, CMD_UNINSTALL, CMD_STATUS, CMD_PROBE };

static BOOL ru, quiet, norestart;
static WCHAR dir[LONGPATH], dll[LONGPATH], exe[LONGPATH], self[LONGPATH];
#define T(en, rus) (ru ? L##rus : L##en)

// ---------------------------------------------------------------- windows

static int Dialog(PCWSTR head, PCWSTR text, PCWSTR icon, const TASKDIALOG_BUTTON *buttons, int count)
{
    int hit = IDCANCEL;
    if (quiet) return IDCANCEL;
    TASKDIALOGCONFIG c = { .cbSize = sizeof c };
    c.hInstance = GetModuleHandleW(NULL);
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    c.pszWindowTitle = T("Alt+Shift Fix", "Исправление Alt+Shift");
    c.pszMainIcon = icon ? icon : MAKEINTRESOURCEW(1);
    c.pszMainInstruction = head;
    c.pszContent = text;
    c.pButtons = buttons;
    c.cButtons = count;
    if (count == 3) c.nDefaultButton = IDCANCEL;            // already installed: Enter must not restart Explorer
    if (!count) c.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    TaskDialogIndirect(&c, &hit, NULL, NULL);
    return hit;
}

static int (*job)(void);
static int jobResult;
static HWND jobWindow;
static volatile LONG jobDone;

static DWORD WINAPI JobThread(void *unused)
{
    (void)unused;
    jobResult = job();
    InterlockedExchange(&jobDone, 1);
    SendMessageW(jobWindow, TDM_ENABLE_BUTTON, IDCLOSE, TRUE);
    PostMessageW(jobWindow, TDM_CLICK_BUTTON, IDCLOSE, 0);
    return 0;
}

static HRESULT CALLBACK JobProc(HWND w, UINT m, WPARAM wp, LPARAM lp, LONG_PTR data)
{
    (void)wp; (void)lp; (void)data;
    if (m == TDN_CREATED) {
        jobWindow = w;
        SendMessageW(w, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
        SendMessageW(w, TDM_ENABLE_BUTTON, IDCLOSE, FALSE);
        HANDLE t = CreateThread(NULL, 0, JobThread, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    return m == TDN_BUTTON_CLICKED && !jobDone ? S_FALSE : S_OK;    // cannot be closed half way
}

static int Work(int (*what)(void), PCWSTR head)
{
    if (quiet) return what();
    job = what; jobDone = 0; jobResult = FAILED;
    TASKDIALOGCONFIG c = { .cbSize = sizeof c };
    c.hInstance = GetModuleHandleW(NULL);
    c.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR;
    c.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    c.pszWindowTitle = T("Alt+Shift Fix", "Исправление Alt+Shift");
    c.pszMainIcon = MAKEINTRESOURCEW(1);
    c.pszMainInstruction = head;
    c.pszContent = T("Explorer restarts now. The taskbar disappears for a few seconds.",
                     "Проводник перезапускается, панель задач на несколько секунд пропадёт.");
    c.pfCallback = JobProc;
    TaskDialogIndirect(&c, NULL, NULL, NULL);
    return jobResult;
}

// ---------------------------------------------------------------- Explorer

static DWORD ShellPid(void)
{
    DWORD pid = 0;
    HWND w = GetShellWindow();
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid;
}

static BOOL WaitNewShell(DWORD old, int tries)
{
    while (tries--) {
        Sleep(250);
        DWORD pid = ShellPid();
        if (pid && pid != old) return TRUE;
    }
    return FALSE;
}

static BOOL RestartShell(void)
{
    DWORD old = ShellPid();
    HANDLE p = old ? OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, old) : NULL;
    if (p) {
        TerminateProcess(p, (UINT)-1);          // Windows then starts the shell again by itself (not after exit code 1)
        WaitForSingleObject(p, 5000);
        CloseHandle(p);
    }
    if (WaitNewShell(old, 40)) return TRUE;
    WCHAR path[LONGPATH];
    GetWindowsDirectoryW(path, MAX_PATH);
    wcscat(path, L"\\explorer.exe");
    ShellExecuteW(NULL, NULL, path, NULL, NULL, SW_SHOWNORMAL);
    return WaitNewShell(old, 60);
}

static BOOL ExplorerIsCopying(void) { return FindWindowW(L"OperationStatusWindow", NULL) != NULL; }

// State of the fix inside the running Explorer: -1 not loaded, 1 fixed, other values as in InputSwitchFix.c
static int LiveState(PWSTR loadedFrom)
{
    static HMODULE m[4096];
    DWORD need = 0, pid = ShellPid();
    int state = -1;
    HANDLE p = pid ? OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid) : NULL;
    if (loadedFrom) *loadedFrom = 0;
    if (!p) return -1;
    if (EnumProcessModulesEx(p, m, sizeof m, &need, LIST_MODULES_64BIT)) {
        for (DWORD i = 0; i < need / sizeof *m && i < 4096; i++) {
            WCHAR name[LONGPATH];
            if (!GetModuleFileNameExW(p, m[i], name, LONGPATH) || lstrcmpiW(PathFindFileNameW(name), DLL_NAME)) continue;
            HMODULE copy = LoadLibraryExW(name, NULL, DONT_RESOLVE_DLL_REFERENCES);     // only to find the variable
            BYTE *var = copy ? (BYTE *)GetProcAddress(copy, "InputSwitchFixState") : NULL;
            LONG value = 0;
            if (var) ReadProcessMemory(p, (BYTE *)m[i] + (var - (BYTE *)copy), &value, sizeof value, NULL);
            if (copy) FreeLibrary(copy);
            if (loadedFrom) wcscpy(loadedFrom, name);
            state = value;
            break;
        }
    }
    CloseHandle(p);
    return state;
}

// Explorer loads the switcher when the taskbar appears; then it must stay alive for a while
static BOOL WaitUntilActive(void)
{
    WCHAR from[LONGPATH];
    for (int i = 0; i < 80; i++) {
        if (LiveState(from) == 1 && !lstrcmpiW(from, dll)) {
            DWORD pid = ShellPid();
            Sleep(4000);
            return ShellPid() == pid && LiveState(NULL) == 1;
        }
        Sleep(500);
    }
    return FALSE;
}

// ---------------------------------------------------------------- files and registry

static BOOL WriteDll(PCWSTR path)
{
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(100), (PCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
    const void *data = g ? LockResource(g) : NULL;
    DWORD size = r ? SizeofResource(NULL, r) : 0, done = 0;
    if (!data) return FALSE;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = WriteFile(f, data, size, &done, NULL) && done == size;
    CloseHandle(f);
    return ok;
}

// Runs the same recognition Explorer will run, but in this process: 1 = the faulty code is there
static int Probe(void)
{
    WCHAR d[LONGPATH], f[LONGPATH];
    DWORD n = GetTempPathW(MAX_PATH, d);
    if (!n || n > MAX_PATH) return 0;
    swprintf(d + n, LONGPATH - n, L"AltShiftFix-%lu", GetCurrentProcessId());
    swprintf(f, LONGPATH, L"%ls\\" DLL_NAME, d);
    CreateDirectoryW(d, NULL);
    int state = 0;
    if (WriteDll(f)) {
        HMODULE m = LoadLibraryExW(f, NULL, 0);
        LONG (WINAPI *probe)(void) = m ? (LONG (WINAPI *)(void))(void *)GetProcAddress(m, "InputSwitchFixProbe") : NULL;
        if (probe) state = probe();
        if (m) FreeLibrary(m);
    }
    DeleteFileW(f);
    RemoveDirectoryW(d);
    return state;
}

static BOOL IsOurs(PCWSTR path) { return !lstrcmpiW(PathFindFileNameW(path), DLL_NAME); }

// The DLL registered for this user instead of the Windows one, or an empty string
static void Registered(PWSTR path)
{
    DWORD size = LONGPATH * sizeof(WCHAR);
    *path = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, COM_KEY L"\\InProcServer32", NULL, RRF_RT_REG_SZ, NULL, path, &size)) *path = 0;
}

static BOOL SetText(PCWSTR key, PCWSTR name, PCWSTR text)
{
    return !RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, text, (DWORD)((wcslen(text) + 1) * sizeof(WCHAR)));
}

static void SetNumber(PCWSTR key, PCWSTR name, DWORD v) { RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_DWORD, &v, sizeof v); }

static void Unregister(void)
{
    RegDeleteTreeW(HKEY_CURRENT_USER, COM_KEY L"\\InProcServer32");
    RegDeleteKeyW(HKEY_CURRENT_USER, COM_KEY);          // only if nothing else is in it
    RegDeleteTreeW(HKEY_CURRENT_USER, APP_KEY);
}

// Sandboxed Windows programs may load the switcher too, so let them read the folder
static void AllowPackagedApps(void)
{
    PACL old = NULL, acl = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID sid[2] = { NULL, NULL };
    EXPLICIT_ACCESSW e[2] = { 0 };
    ConvertStringSidToSidW(L"S-1-15-2-1", &sid[0]);
    ConvertStringSidToSidW(L"S-1-15-2-2", &sid[1]);
    for (int i = 0; i < 2; i++) {
        e[i].grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        e[i].grfAccessMode = SET_ACCESS;
        e[i].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        e[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        e[i].Trustee.ptstrName = (PWSTR)sid[i];
    }
    if (sid[0] && sid[1] && !GetNamedSecurityInfoW(dir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL, &sd)
        && !SetEntriesInAclW(2, e, old, &acl))
        SetNamedSecurityInfoW(dir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, acl, NULL);
    if (acl) LocalFree(acl);
    if (sd) LocalFree(sd);
    for (int i = 0; i < 2; i++) if (sid[i]) LocalFree(sid[i]);
}

static void DeleteOldCopies(void)
{
    WCHAR mask[LONGPATH], f[LONGPATH];
    WIN32_FIND_DATAW d;
    swprintf(mask, LONGPATH, L"%ls\\" DLL_NAME L".*.old", dir);
    HANDLE h = FindFirstFileW(mask, &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        swprintf(f, LONGPATH, L"%ls\\%ls", dir, d.cFileName);
        DeleteFileW(f);
    } while (FindNextFileW(h, &d));
    FindClose(h);
}

static void DeleteFiles(PCWSTR previous)
{
    for (int i = 0; i < 20 && PathFileExistsW(dll) && !DeleteFileW(dll); i++) Sleep(250);
    DeleteOldCopies();
    if (lstrcmpiW(self, exe)) DeleteFileW(exe);
    RemoveDirectoryW(dir);
    if (previous && *previous && IsOurs(previous) && lstrcmpiW(previous, dll)) {    // an earlier copy put elsewhere by hand
        WCHAR parent[LONGPATH];
        wcscpy(parent, previous);
        PathRemoveFileSpecW(parent);
        for (int i = 0; i < 20 && PathFileExistsW(previous) && !DeleteFileW(previous); i++) Sleep(250);
        RemoveDirectoryW(parent);                       // only if it is empty now
    }
}

// ---------------------------------------------------------------- the two jobs

static int Install(void)
{
    WCHAR previous[LONGPATH], cmd[LONGPATH], old[LONGPATH];
    Registered(previous);
    if (*previous && !IsOurs(previous)) return FOREIGN;

    BOOL ok = CreateDirectoryW(dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
    if (ok) AllowPackagedApps();
    if (ok && PathFileExistsW(dll) && !DeleteFileW(dll)) {      // in use by Explorer: it can still be renamed
        swprintf(old, LONGPATH, L"%ls.%llu.old", dll, GetTickCount64());
        ok = MoveFileW(dll, old);
    }
    ok = ok && WriteDll(dll);
    if (ok && lstrcmpiW(self, exe)) ok = CopyFileW(self, exe, FALSE);
    if (ok) {
        SetText(APP_KEY, L"DisplayName", L"Alt+Shift Fix");
        SetText(APP_KEY, L"DisplayVersion", VERSION);
        SetText(APP_KEY, L"Publisher", L"fedor655");
        SetText(APP_KEY, L"DisplayIcon", exe);
        SetText(APP_KEY, L"InstallLocation", dir);
        SetText(APP_KEY, L"URLInfoAbout", HOME);
        swprintf(cmd, LONGPATH, L"\"%ls\" /uninstall", exe);
        SetText(APP_KEY, L"UninstallString", cmd);
        wcscat(cmd, L" /quiet");
        SetText(APP_KEY, L"QuietUninstallString", cmd);
        SetNumber(APP_KEY, L"NoModify", 1);
        SetNumber(APP_KEY, L"NoRepair", 1);
        SetNumber(APP_KEY, L"EstimatedSize", 200);
        ok = SetText(COM_KEY L"\\InProcServer32", L"ThreadingModel", L"Apartment") && SetText(COM_KEY L"\\InProcServer32", NULL, dll);
    }
    if (ok && norestart) return DONE;
    if (ok) {
        RestartShell();
        if (WaitUntilActive()) {
            DeleteOldCopies();
            if (*previous && lstrcmpiW(previous, dll)) {
                WCHAR parent[LONGPATH];
                wcscpy(parent, previous);
                PathRemoveFileSpecW(parent);
                DeleteFileW(previous);
                RemoveDirectoryW(parent);
            }
            return DONE;
        }
    }
    Unregister();                                       // anything wrong: back to plain Windows
    if (ok) RestartShell();
    DeleteFiles(previous);
    return FAILED;
}

static int Uninstall(void)
{
    WCHAR previous[LONGPATH];
    Registered(previous);
    if (*previous && !IsOurs(previous)) RegDeleteTreeW(HKEY_CURRENT_USER, APP_KEY);     // not ours, leave it alone
    else Unregister();
    if (!norestart && LiveState(NULL) != -1) RestartShell();
    DeleteFiles(previous);
    return DONE;
}

// ---------------------------------------------------------------- what the user sees

static BOOL MayRestart(void)
{
    static const int retry = 101;
    while (!norestart && ExplorerIsCopying()) {
        TASKDIALOG_BUTTON b[] = { { retry, T("Try again", "Повторить") }, { IDCANCEL, T("Cancel", "Отмена") } };
        if (Dialog(T("Explorer is copying files", "Проводник копирует файлы"),
                   T("It has to restart. Wait until the copying ends and try again.",
                     "Его нужно перезапустить. Дождитесь конца копирования и повторите."), TD_WARNING_ICON, b, 2) != retry)
            return FALSE;
    }
    return TRUE;
}

static int DoInstall(void)
{
    if (!MayRestart()) return BUSY;
    int r = Work(Install, T("Fixing Alt+Shift", "Исправляю Alt+Shift"));
    if (r == DONE)
        Dialog(T("Alt+Shift is fixed", "Alt+Shift исправлен"),
               norestart ? T("It starts working after Explorer restarts or you sign in again.",
                             "Заработает после перезапуска Проводника или следующего входа в Windows.")
                         : T("The fix loads together with Explorer, nothing runs in the background.\n\n"
                             "To remove it: Settings > Apps > Installed apps > Alt+Shift Fix.",
                             "Исправление загружается вместе с Проводником, отдельной программы в фоне нет.\n\n"
                             "Удалить: Параметры > Приложения > Установленные приложения > Alt+Shift Fix."),
               TD_INFORMATION_ICON, NULL, 0);
    else if (r == FOREIGN)
        Dialog(T("Another program already replaced the language switcher", "Переключатель языков уже заменила другая программа"),
               T("Nothing was changed.", "Ничего не изменено."), TD_WARNING_ICON, NULL, 0);
    else
        Dialog(T("It did not work, everything is back as it was", "Не получилось, всё возвращено как было"),
               T("Explorer did not load the fix. An antivirus may have blocked it.",
                 "Проводник не загрузил исправление. Возможно, его заблокировал антивирус."), TD_ERROR_ICON, NULL, 0);
    return r;
}

static int DoUninstall(void)
{
    if (!MayRestart()) return BUSY;
    int r = Work(Uninstall, T("Removing the fix", "Удаляю исправление"));
    Dialog(T("The fix is removed", "Исправление удалено"),
           T("Windows works as it did before.", "Windows работает как раньше."), TD_INFORMATION_ICON, NULL, 0);
    return r;
}

static int NotNeeded(void)
{
    Dialog(T("Nothing to fix here", "Здесь исправлять нечего"),
           T("This version of Windows does not have the faulty code, or the code looks different. Nothing was changed.",
             "В этой версии Windows нет кода с ошибкой или он выглядит иначе. Ничего не изменено."), TD_INFORMATION_ICON, NULL, 0);
    return NOT_NEEDED;
}

static BOOL IsX64(void)
{
    USHORT process = 0, machine = 0;
    return IsWow64Process2(GetCurrentProcess(), &process, &machine) && machine == IMAGE_FILE_MACHINE_AMD64;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR line, int show)
{
    (void)inst; (void)prev; (void)line; (void)show;
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    int cmd = CMD_ASK, argc = 0;
    DWORD waitFor = 0;
    ru = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
    PWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        PCWSTR a = argv[i];
        if (!lstrcmpiW(a, L"/install")) cmd = CMD_INSTALL;
        else if (!lstrcmpiW(a, L"/uninstall")) cmd = CMD_UNINSTALL;
        else if (!lstrcmpiW(a, L"/status")) cmd = CMD_STATUS;
        else if (!lstrcmpiW(a, L"/probe")) cmd = CMD_PROBE;
        else if (!lstrcmpiW(a, L"/quiet")) quiet = TRUE;
        else if (!lstrcmpiW(a, L"/norestart")) norestart = TRUE;
        else if (!lstrcmpiW(a, L"/lang:ru")) ru = TRUE;
        else if (!lstrcmpiW(a, L"/lang:en")) ru = FALSE;
        else if (!wcsncmp(a, L"/wait:", 6)) waitFor = wcstoul(a + 6, NULL, 10);
    }

    PWSTR programs = NULL;
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_UserProgramFiles, KF_FLAG_CREATE, NULL, &programs)) || wcslen(programs) > MAX_PATH) return FAILED;
    swprintf(dir, LONGPATH, L"%ls\\AltShiftFix", programs);
    swprintf(dll, LONGPATH, L"%ls\\" DLL_NAME, dir);
    swprintf(exe, LONGPATH, L"%ls\\AltShiftFix-Setup.exe", dir);
    CoTaskMemFree(programs);
    GetModuleFileNameW(NULL, self, LONGPATH);

    // The installed copy cannot delete itself, so it hands the removal to a copy in the temporary folder
    if (cmd == CMD_UNINSTALL && !lstrcmpiW(self, exe)) {
        WCHAR temp[LONGPATH], run[LONGPATH * 2];
        DWORD n = GetTempPathW(MAX_PATH, temp);
        wcscpy(temp + n, L"AltShiftFix-Uninstall.exe");
        if (CopyFileW(self, temp, FALSE)) {
            STARTUPINFOW si = { .cb = sizeof si };
            PROCESS_INFORMATION pi;
            swprintf(run, LONGPATH * 2, L"\"%ls\" /uninstall /wait:%lu%ls%ls%ls", temp, GetCurrentProcessId(),
                     quiet ? L" /quiet" : L"", norestart ? L" /norestart" : L"", ru ? L" /lang:ru" : L" /lang:en");
            if (CreateProcessW(temp, run, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                return DONE;
            }
        }
    }
    if (waitFor) {
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, waitFor);
        if (p) { WaitForSingleObject(p, 10000); CloseHandle(p); }
    }

    WCHAR registered[LONGPATH];
    Registered(registered);
    BOOL installed = *registered && IsOurs(registered);

    if (cmd == CMD_STATUS) {
        int s = LiveState(NULL);
        Dialog(s == 1 ? T("The fix is active", "Исправление работает") : installed ? T("Installed, but not active", "Установлено, но не действует")
                                                                                   : T("Not installed", "Не установлено"),
               s == 1 ? L"" : installed ? T("Explorer has not loaded it yet, or this Windows version does not need it.",
                                            "Проводник ещё не загрузил его, или этой версии Windows оно не нужно.") : L"",
               TD_INFORMATION_ICON, NULL, 0);
        return s == 1 ? DONE : installed ? FAILED : NOT_INSTALLED;
    }
    if (cmd == CMD_UNINSTALL) {
        if (!quiet && !waitFor && !installed) {
            Dialog(T("The fix is not installed", "Исправление не установлено"), L"", TD_INFORMATION_ICON, NULL, 0);
            return NOT_INSTALLED;
        }
        TASKDIALOG_BUTTON b[] = { { IDYES, T("Remove", "Удалить") }, { IDCANCEL, T("Cancel", "Отмена") } };
        if (!quiet && Dialog(T("Remove the Alt+Shift fix?", "Удалить исправление Alt+Shift?"),
                             T("Explorer restarts: the taskbar blinks and open folder windows close.",
                               "Проводник перезапустится: панель задач мигнёт, открытые окна папок закроются."), NULL, b, 2) != IDYES)
            return CANCELLED;
        return DoUninstall();
    }

    if (!IsX64()) {
        Dialog(T("This computer is not supported", "Этот компьютер не поддерживается"),
               T("The fix works only on 64-bit Intel and AMD processors.", "Исправление работает только на 64-битных процессорах Intel и AMD."),
               TD_WARNING_ICON, NULL, 0);
        return NOT_NEEDED;
    }
    if (Probe() != 1) return NotNeeded();
    if (cmd == CMD_PROBE) {
        Dialog(T("This Windows has the bug", "В этой Windows ошибка есть"), T("The fix can be installed.", "Исправление можно установить."),
               TD_INFORMATION_ICON, NULL, 0);
        return DONE;
    }
    if (cmd == CMD_ASK) {
        if (quiet) return CANCELLED;
        if (installed) {
            TASKDIALOG_BUTTON b[] = { { IDYES, T("Install again", "Переустановить") }, { IDNO, T("Remove", "Удалить") }, { IDCANCEL, T("Close", "Закрыть") } };
            int hit = Dialog(LiveState(NULL) == 1 ? T("The fix is installed and working", "Исправление установлено и работает")
                                                  : T("The fix is installed", "Исправление установлено"), L"", NULL, b, 3);
            if (hit == IDNO) return DoUninstall();
            if (hit != IDYES) return CANCELLED;
        } else {
            TASKDIALOG_BUTTON b[] = { { IDYES, T("Fix it", "Исправить") }, { IDCANCEL, T("Cancel", "Отмена") } };
            if (Dialog(T("Fix language switching with Alt+Shift?", "Исправить переключение языка по Alt+Shift?"),
                       T("Windows 11 sometimes changes the language and immediately changes it back. The cause is a mistake inside Explorer, "
                         "and this program corrects it.\n\nExplorer restarts: the taskbar blinks and open folder windows close. "
                         "No administrator rights needed, Windows files are not changed.",
                         "Windows 11 иногда меняет язык и тут же возвращает старый. Причина в ошибке внутри Проводника, "
                         "эта программа её исправляет.\n\nПроводник перезапустится: панель задач мигнёт, открытые окна папок закроются. "
                         "Права администратора не нужны, файлы Windows не меняются."), NULL, b, 2) != IDYES)
                return CANCELLED;
        }
    }
    return DoInstall();
}
