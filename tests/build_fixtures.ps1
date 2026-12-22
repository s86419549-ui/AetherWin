param(
    [string]$OutDir = "$PSScriptRoot\bin"
)

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$vcvars = "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvarsall.bat not found at $vcvars"
}

function Build-WithArch {
    param([string]$Arch, [string]$CmdArgs)
    $tmpBat = Join-Path $OutDir "_build_$Arch.bat"
    @"
@echo off
call "$vcvars" $Arch >nul
if errorlevel 1 exit /b 1
$CmdArgs
if errorlevel 1 exit /b 1
"@ | Set-Content -Encoding ASCII $tmpBat
    & cmd.exe /c $tmpBat
    $rc = $LASTEXITCODE
    Remove-Item $tmpBat -ErrorAction SilentlyContinue
    if ($rc -ne 0) {
        throw "Build failed for $Arch with exit code $rc"
    }
}

$fixturesDir = "$PSScriptRoot\fixtures"

# M1: hello_cli x86 & x64
if (Test-Path "$fixturesDir\hello_cli.c") {
    Write-Output "Building hello_cli_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MD /Fe:`"$OutDir\hello_cli_x86.exe`" /Fo:`"$OutDir\hello_cli_x86.obj`" `"$fixturesDir\hello_cli.c`" kernel32.lib"
    Write-Output "Building hello_cli_x64.exe..."
    Build-WithArch "x64" "cl /nologo /O2 /MD /Fe:`"$OutDir\hello_cli_x64.exe`" /Fo:`"$OutDir\hello_cli_x64.obj`" `"$fixturesDir\hello_cli.c`" kernel32.lib"
}

# M2: gdi_window x86
if (Test-Path "$fixturesDir\gdi_window.c") {
    Write-Output "Building gdi_window_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MD /Fe:`"$OutDir\gdi_window_x86.exe`" /Fo:`"$OutDir\gdi_window_x86.obj`" `"$fixturesDir\gdi_window.c`" user32.lib gdi32.lib kernel32.lib"
}

# M3: mini_danmaku_d3d9 x86
if (Test-Path "$fixturesDir\mini_danmaku_d3d9.c") {
    Write-Output "Building mini_danmaku_d3d9_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MD /Fe:`"$OutDir\mini_danmaku_d3d9_x86.exe`" /Fo:`"$OutDir\mini_danmaku_d3d9_x86.obj`" `"$fixturesDir\mini_danmaku_d3d9.c`" user32.lib gdi32.lib kernel32.lib d3d9.lib dsound.lib dinput8.lib dxguid.lib xinput.lib winmm.lib"
}

# MSVC CRT init x86 (/MT)
if (Test-Path "$fixturesDir\msvc_crt_init.c") {
    Write-Output "Building msvc_crt_init_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\msvc_crt_init_x86.exe`" /Fo:`"$OutDir\msvc_crt_init_x86.obj`" `"$fixturesDir\msvc_crt_init.c`" kernel32.lib"
}

# D3D8 + th07 Win32 API stack balance test x86 (/MT)
if (Test-Path "$fixturesDir\d3d8_device_test.c") {
    Write-Output "Building d3d8_device_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\d3d8_device_test_x86.exe`" /Fo:`"$OutDir\d3d8_device_test_x86.obj`" `"$fixturesDir\d3d8_device_test.c`" kernel32.lib user32.lib gdi32.lib ole32.lib winmm.lib"
}

# Diagnostic logging test x86 (/MT)
if (Test-Path "$fixturesDir\diag_log_test.c") {
    Write-Output "Building diag_log_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\diag_log_test_x86.exe`" /Fo:`"$OutDir\diag_log_test_x86.obj`" `"$fixturesDir\diag_log_test.c`" kernel32.lib"
}

# D3D8 BackBuffer / CopyRects / Strip&Fan / No-Diffuse FVF test x86 (/MT)
if (Test-Path "$fixturesDir\d3d8_render_test.c") {
    Write-Output "Building d3d8_render_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\d3d8_render_test_x86.exe`" /Fo:`"$OutDir\d3d8_render_test_x86.obj`" `"$fixturesDir\d3d8_render_test.c`" kernel32.lib"
}

# FPU mask + D3D8 A4R4G4B4 / XYZRHW / TSS / RaiseException throttle test x86 (/MT)
if (Test-Path "$fixturesDir\fpu_d3d8_fix_test.c") {
    Write-Output "Building fpu_d3d8_fix_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\fpu_d3d8_fix_test_x86.exe`" /Fo:`"$OutDir\fpu_d3d8_fix_test_x86.obj`" `"$fixturesDir\fpu_d3d8_fix_test.c`" kernel32.lib"
}

# D3D8 3D/Clear/Fog/TSS & Input Neutral/Trace regression test x86 (/MT)
if (Test-Path "$fixturesDir\d3d8_3d_input_test.c") {
    Write-Output "Building d3d8_3d_input_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\d3d8_3d_input_test_x86.exe`" /Fo:`"$OutDir\d3d8_3d_input_test_x86.obj`" `"$fixturesDir\d3d8_3d_input_test.c`" kernel32.lib user32.lib"
}

# D3D8 Frame Capture ([D3D][DUMP]) & COM Stub ([D3D][STUB]) test x86 (/MT)
if (Test-Path "$fixturesDir\d3d8_frame_dump_test.c") {
    Write-Output "Building d3d8_frame_dump_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\d3d8_frame_dump_test_x86.exe`" /Fo:`"$OutDir\d3d8_frame_dump_test_x86.obj`" `"$fixturesDir\d3d8_frame_dump_test.c`" kernel32.lib"
}

# D3D8 TEXTURE0 / Backbuffer Dirty / Fog & DirectSound8 Streaming / Notify / Volume test x86 (/MT)
if (Test-Path "$fixturesDir\d3d8_tex_audio_test.c") {
    Write-Output "Building d3d8_tex_audio_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\d3d8_tex_audio_test_x86.exe`" /Fo:`"$OutDir\d3d8_tex_audio_test_x86.obj`" `"$fixturesDir\d3d8_tex_audio_test.c`" kernel32.lib user32.lib"
}

# Perf optimization / batching / direct ptr / [PERF] 125-frame test x86 (/MT)
if (Test-Path "$fixturesDir\perf_opt_test.c") {
    Write-Output "Building perf_opt_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\perf_opt_test_x86.exe`" /Fo:`"$OutDir\perf_opt_test_x86.obj`" `"$fixturesDir\perf_opt_test.c`" kernel32.lib user32.lib"
}

# th12 D3DX9/IAT compatibility + 125-frame leak/perf regression test x86 (/MT)
if (Test-Path "$fixturesDir\th12_perf_test.c") {
    Write-Output "Building th12_perf_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\th12_perf_test_x86.exe`" /Fo:`"$OutDir\th12_perf_test_x86.obj`" `"$fixturesDir\th12_perf_test.c`" kernel32.lib user32.lib"
}

# Persistent backbuffer HUD retention (th07 ZBUFFER-only Clear) test x86 (/MT)
if (Test-Path "$fixturesDir\persistent_bb_test.c") {
    Write-Output "Building persistent_bb_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\persistent_bb_test_x86.exe`" /Fo:`"$OutDir\persistent_bb_test_x86.obj`" `"$fixturesDir\persistent_bb_test.c`" kernel32.lib"
}

# GDI Shift-JIS dynamic text rendering + GetGlyphOutlineA test x86 (/MT)
if (Test-Path "$fixturesDir\gdi_text_test.c") {
    Write-Output "Building gdi_text_test_x86.exe..."
    Build-WithArch "x64_x86" "cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /wd4996 /Fe:`"$OutDir\gdi_text_test_x86.exe`" /Fo:`"$OutDir\gdi_text_test_x86.obj`" `"$fixturesDir\gdi_text_test.c`" kernel32.lib user32.lib gdi32.lib"
}

Write-Output "Fixture build complete in $OutDir"
