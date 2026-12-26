# Builds build\InputSwitchFix.dll and build\AltShiftFix-Setup.exe. Needs gcc and windres (MinGW-w64, 64-bit) in PATH.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force build | Out-Null

function Invoke-Tool([string]$tool, [string[]]$arguments) {
    & $tool @arguments
    if ($LASTEXITCODE) { throw "$tool failed with exit code $LASTEXITCODE" }
}

$common = '-O2', '-s', '-Wall', '-Wextra', '-Wl,--dynamicbase,--nxcompat,--high-entropy-va,--no-insert-timestamp'

# The part Explorer loads: no C runtime, imports only kernel32.dll
Invoke-Tool windres ('src/InputSwitchFix.rc', '-O', 'coff', '-o', 'build/fix.res.o')
Invoke-Tool gcc ($common + '-shared', '-nostdlib', '-fno-builtin', '-fno-tree-loop-distribute-patterns', '-fno-stack-protector',
    '-Wl,-e,DllMainCRTStartup', '-o', 'build/InputSwitchFix.dll', 'src/InputSwitchFix.c', 'src/InputSwitchFix.def', 'build/fix.res.o', '-lkernel32')

# The installer, with that DLL inside
# (some MinGW builds link a manifest of their own, which clashes with ours; an empty file with that name comes first)
Set-Content build/empty.c '' -Encoding ascii
Invoke-Tool gcc ('-c', '-o', 'build/default-manifest.o', 'build/empty.c')
Invoke-Tool windres ('-I', 'src', 'src/setup.rc', '-O', 'coff', '-o', 'build/setup.res.o')
Invoke-Tool gcc ($common + '-Bbuild/', '-municode', '-mwindows', '-static', '-o', 'build/AltShiftFix-Setup.exe', 'src/setup.c', 'build/setup.res.o',
    '-lcomctl32', '-lshlwapi', '-lpsapi', '-ladvapi32', '-lshell32', '-lole32', '-luuid')

Remove-Item build/*.o, build/empty.c
Get-ChildItem build -Include *.dll, *.exe -Recurse | Get-FileHash | ForEach-Object { '{0}  {1}' -f $_.Hash.ToLower(), (Split-Path $_.Path -Leaf) }
