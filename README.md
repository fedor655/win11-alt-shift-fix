# Alt+Shift Fix for Windows 11

[Описание на русском](README.ru.md)

After a quick Alt+Shift, Windows 11 often changes the input language and changes it back a moment later. The cause is a mistake in Windows' own language switcher, `InputSwitch.dll`, which runs inside Explorer. This project corrects that mistake.

It is not another hotkey program. Nothing runs in the background and nothing listens to your keys. Explorer keeps using the genuine Windows file, and one wrong check in it is corrected in memory. The file itself is not changed.

![The installer window: Fix language switching with Alt+Shift?](docs/setup-en.png)

## Install

1. Download `AltShiftFix-Setup.exe` from the [latest release](https://github.com/fedor655/win11-alt-shift-fix/releases/latest).
2. Run it and press **Fix it**. You do not need administrator rights. Explorer restarts: the taskbar blinks and open folder windows close.

The installer first checks whether your Windows has the mistake. If not, it says so and changes nothing. If Explorer does not start properly with the fix, the installer puts everything back.

**To remove it:** Settings > Apps > Installed apps > Alt+Shift Fix.

You need 64-bit Windows 11 on an Intel or AMD processor.

The program is not code-signed, so SmartScreen may warn you. Choose *More info > Run anyway*. [GitHub Actions](.github/workflows/build.yml) builds every release from this source, and you can check that your copy came from there:

```powershell
gh attestation verify AltShiftFix-Setup.exe --repo fedor655/win11-alt-shift-fix
```

## Is this your problem?

- The language indicator changes and then changes back.
- A slow, careful Alt+Shift works, a quick one often does not.
- Win+Space works.

It happens when you release Shift before Alt and the program you are typing in is about a hundredth of a second late. If you release Alt first, it does not happen, even without the fix.

[`repro/repro.py`](repro/repro.py) shows the mistake in a small window of its own. The first line is Windows as shipped, the second is the same computer with the fix:

```
presses 12: language switched 0, changed and rolled back 12, no change 0
presses 12: language switched 12, changed and rolled back 0, no change 0
```

## What is wrong inside Windows

Two parts of Windows handle every Alt+Shift:

- **The program you are typing in** switches the language itself, when you release the first of the two keys. The Windows library `msctf.dll` inside the program does this.
- **Explorer** shows the window with the list of languages if you keep holding Alt. For Alt+Shift it must only show that window and leave the language alone.

Explorer has a check for this, but it comes too late. Translated from machine code to C, with names of my own:

```c
HideChooserWindow(this);                // this also resets this->hotkey to 0
if (hotkeys[this->hotkey].type == 4)    // 4 = Alt+Shift or Ctrl+Shift: leave the language alone
    return;                             // never happens, because entry 0 is Win+Space
ActivateLayout(this->currentLayout);    // "use the language I believe is current"
```

So when you release Alt, Explorer tells the program to use the language Explorer believes is current. If the program has already switched, that is the new language and nothing changes. If the program is late, it is the old one:

```mermaid
sequenceDiagram
    actor You
    participant P as Program
    participant E as Explorer
    You->>P: release Shift
    P-->>E: Alt+Shift was pressed
    Note over E: current language: English
    You->>E: release Alt
    E->>P: use English
    Note over P: switches to Russian, a little late
    Note over P: then obeys Explorer: back to English
```

The fix makes the check look at the hotkey that is being handled. The function still has its table entry at hand and reads the same field a few lines later:

```c
if (hotkey->type == 4)
    return;
```

The mistake is already in an early version from Windows 11 24H2 (`InputSwitch.dll` 10.0.26100.1301) and still in the version from December 2026 (10.0.26100.9949). GitHub's build machine, which runs Windows Server 2025 (10.0.26100.32234), has it too. People have described the same symptom [since April 2024](https://techcommunity.microsoft.com/discussions/windows11/windows-11-language-switch-hot-keys-dont-always-work-or-work-slowly-/4105408) and [on Windows 11 23H2](https://learn.microsoft.com/en-us/answers/questions/4377833/alt-shift-fails-to-change-keyboard-layout-when-bot).

## Why some programs suffer more than others

It is a race: the program has to switch before Explorer sends its order. Measured with `repro.py` on Windows as shipped, with Alt released 6 ms after Shift:

| The program switches this long after Shift is released (median) | Rolled back |
|---:|---:|
| 4 ms | 0 of 13 |
| 13 ms | 4 of 10 |
| 16 ms | 7 of 10 |
| 20 ms | 10 of 10 |
| 30 ms | 10 of 10 |
| 35 ms | 12 of 12 |

A small idle window needs about 4 ms and always wins. The Claude desktop app needed 23 to 54 ms and lost nearly every quick press where Shift was released first.

A busy processor alone made little difference. A window with 8 ms of work per key was rolled back 12 times out of 15 on a calm computer, 9 of 15 with one busy program per core and 13 of 15 with three per core. What counts is how late the window of that particular program answers.

## Results

| Shift released first | Windows as shipped | With the fix |
|---|---|---|
| Test window that answers 30 ms late | rolled back 12 of 12 | switched 12 of 12 |
| Test window with 8 ms of work, three busy programs per core | rolled back 13 of 15 | switched 15 of 15 |
| Real quick presses in the Claude app | rolled back 6 of 6 | switched 10 of 10 |

Win+Space, the window with the list of languages and repeated Shift presses with Alt held down still work as before.

## How the fix gets into Explorer

The installer registers a 6 KB library, [`InputSwitchFix.dll`](src/InputSwitchFix.c), as the language switcher for your user account. When Explorer asks for the switcher, the library:

1. loads the genuine `C:\Windows\System32\InputSwitch.dll`;
2. looks for the wrong check and compares the code and the hotkey table around it with what it expects;
3. if everything matches, corrects 21 bytes in Explorer's memory;
4. hands over to the genuine switcher.

If a Windows update changes this code, nothing matches and the library changes nothing, so you get the switcher as Microsoft made it.

What is on your computer afterwards:

- two files in `%LOCALAPPDATA%\Programs\AltShiftFix`;
- the registry key `HKCU\Software\Classes\CLSID\{B9BC2A50-43C3-41AA-A086-5DB14E184BAE}\InProcServer32`;
- an entry in Installed apps.

Do not delete the folder by hand: Explorer would look for the library there and lose its language switcher. Malware uses the same kind of registry key to get into Explorer, so an antivirus may ask about it.

## Limits

- Tested in use with `InputSwitch.dll` 10.0.26100.9949. A user also reports that a separate build of the same 21-byte correction works with 10.0.26100.8117 (Windows 11 build 26300.10251): scripted quick presses in the Claude app were rolled back 21 times out of 30 without it and 0 times out of 30 with it. In the other two versions named above the installer recognises the code, but I have not used the fix there. On any other version, the installer tells you whether it recognises the code.
- Ctrl+Shift goes through the same check, but I have not tested it.
- Not tested together with other programs that change Explorer, such as ExplorerPatcher, StartAllBack or Windhawk.
- If you press a letter while Alt and Shift are both still down, the language does not change. Windows does that on purpose.
- The fix works for the user who installed it. The lock screen has its own switcher and stays as it is.

## Command line

`AltShiftFix-Setup.exe` with `/install`, `/uninstall`, `/status` (is the fix active?) or `/probe` (does this Windows have the mistake?). Add `/quiet` for no windows, `/norestart` to leave Explorer running, `/lang:en` or `/lang:ru` for the language. The exit codes are at the top of [`src/setup.c`](src/setup.c).

## Other solutions

- [alt-shift-fix](https://github.com/TheWeaklessOne/alt-shift-fix) turns the Windows hotkey off and switches the language with a small program of its own.
- Win+Space takes another path through Explorer and does not have this mistake.

In July 2024 its5q [suspected a race](https://techcommunity.microsoft.com/discussions/windows11/windows-11-language-switch-hot-keys-dont-always-work-or-work-slowly-/4105408/replies/4192387) in which releasing both keys quickly triggers two switches. That was right. I have not found an earlier description of where the second switch comes from. If you know one, please open an issue.

## Build

You need 64-bit [MinGW-w64](https://www.mingw-w64.org/) (`gcc` and `windres`) in `PATH`:

```powershell
./build.ps1
```

## License

[MIT](LICENSE). This project is not connected with Microsoft and contains no Microsoft code.
