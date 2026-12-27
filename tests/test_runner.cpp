#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/headless_backends.hpp"
#include "aetherwin/hle/d3d_common.hpp"
#include "aetherwin/hle/dsound.hpp"
#include "aetherwin/image_decoder.hpp"
#include "aetherwin/input_keys.hpp"
#include "aetherwin/perf_stats.hpp"
#include "aetherwin/render_opt.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;

bool g_failed = false;

void Check(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        g_failed = true;
    } else {
        std::cout << "[PASS] " << msg << "\n";
    }
}

std::string NormalizeNewlines(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') {
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

#ifdef _WIN32
bool RunNativeExeCapture(const fs::path& exe_path, const fs::path& work_dir,
                         std::string& out_stdout, uint32_t& out_exit_code) {
    fs::create_directories(work_dir);
    fs::path local_exe = work_dir / exe_path.filename();
    std::error_code ec;
    fs::copy_file(exe_path, local_exe, fs::copy_options::overwrite_existing, ec);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr, write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        return false;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + local_exe.wstring() + L"\"";
    std::wstring cwd = work_dir.wstring();

    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, cwd.c_str(), &si, &pi);
    CloseHandle(write_pipe);
    if (!ok) {
        CloseHandle(read_pipe);
        return false;
    }

    out_stdout.clear();
    char buf[1024];
    DWORD bytes_read = 0;
    while (ReadFile(read_pipe, buf, sizeof(buf), &bytes_read, nullptr) && bytes_read > 0) {
        out_stdout.append(buf, bytes_read);
    }
    CloseHandle(read_pipe);

    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    out_exit_code = code;
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}
#endif

void RunM1CliTest(const fs::path& exe_src, const std::string& label) {
    fs::path sandbox = fs::path(AETHERWIN_FIXTURES_BIN_DIR) / ("sandbox_" + label);
    fs::path native_dir = fs::path(AETHERWIN_FIXTURES_BIN_DIR) / ("native_" + label);
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::remove_all(native_dir, ec);
    fs::create_directories(sandbox, ec);

    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);

    std::string console_out;
    emu.SetConsoleOutputCallback([&](const std::string& s) {
        console_out += s;
    });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [" << label << "] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), label + " LoadExecutable (" + load_err + ")");
    bool ok = emu.RunToExit();
    Check(ok, label + " RunToExit");
    Check(emu.ExitCode() == 42, label + " ExitCode == 42 (got " + std::to_string(emu.ExitCode()) + ")");

    // Verify CP932 UTF-8 filename created in sandbox: "テスト_設定.dat"
    std::u8string u8name = u8"テスト_設定.dat";
    fs::path cp932_target = sandbox / fs::path(u8name);
    Check(fs::exists(cp932_target), label + " CP932 UTF-8 file テスト_設定.dat exists");

#ifdef _WIN32
    std::string native_out;
    uint32_t native_code = 0;
    bool native_ok = RunNativeExeCapture(exe_src, native_dir, native_out, native_code);
    Check(native_ok, label + " native execution succeeded");
    Check(native_code == 42, label + " native exit code == 42");
    std::string n_emu = NormalizeNewlines(console_out);
    std::string n_nat = NormalizeNewlines(native_out);
    Check(n_emu == n_nat, label + " console output matches native Windows exactly");
    if (n_emu != n_nat) {
        std::cerr << "--- Native ---\n" << n_nat << "\n--- AetherWin ---\n" << n_emu << "\n";
    }
#endif
}

void RunSuiteM1() {
    std::cout << "=== Running Suite M1 ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    RunM1CliTest(bin_dir / "hello_cli_x86.exe", "m1_x86");
    RunM1CliTest(bin_dir / "hello_cli_x64.exe", "m1_x64");
}

void RunSuiteM2() {
    std::cout << "=== Running Suite M2 ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "gdi_window_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_m2";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    input.SetPollCallback([](uint32_t poll_idx, aetherwin::HeadlessInputBackend& inp) {
        if (poll_idx == 2) {
            inp.SetKey(aetherwin::dik::RIGHT, true);
            aetherwin::MouseState ms{};
            ms.x = 120;
            ms.y = 140;
            ms.buttons = 1;  // left click
            inp.SetMouseState(ms);
        } else if (poll_idx >= 3) {
            inp.SetKey(aetherwin::dik::RIGHT, false);
            aetherwin::MouseState ms{};
            ms.x = 120;
            ms.y = 140;
            ms.buttons = 0;
            inp.SetMouseState(ms);
        }
    });

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string console_out;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [m2] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "m2 LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "m2 RunToExit");
    Check(emu.ExitCode() == 0, "m2 ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("GDI_DONE create=1 pos=(132,116)") != std::string::npos,
          "m2 WndProc WM_CREATE + input movement verified (" + console_out + ")");

    Check(render.FramebufferPresentCount() == 2,
          "m2 FramebufferPresentCount == 2 (got " + std::to_string(render.FramebufferPresentCount()) + ")");

    uint8_t px1[4] = {};
    Check(render.GetHistoryFramebufferPixel(0, 100, 100, px1), "m2 frame 1 pixel (100,100) readable");
    Check(px1[0] == 255 && px1[1] == 0 && px1[2] == 0 && px1[3] == 255,
          "m2 frame 1 (100,100) is red RGBA(255,0,0,255)");

    uint8_t px2_old[4] = {};
    uint8_t px2_new[4] = {};
    Check(render.GetHistoryFramebufferPixel(1, 100, 100, px2_old), "m2 frame 2 old pixel readable");
    Check(render.GetHistoryFramebufferPixel(1, 132, 116, px2_new), "m2 frame 2 new pixel readable");
    Check(px2_old[0] == 0 && px2_old[1] == 0 && px2_old[2] == 0,
          "m2 frame 2 old pixel (100,100) cleared");
    Check(px2_new[0] == 255 && px2_new[1] == 0 && px2_new[2] == 0 && px2_new[3] == 255,
          "m2 frame 2 moved pixel (132,116) is red RGBA(255,0,0,255)");
}

void RunSuiteM3() {
    std::cout << "=== Running Suite M3 ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "mini_danmaku_d3d9_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_m3";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    input.SetPollCallback([&render](uint32_t /*poll_idx*/, aetherwin::HeadlessInputBackend& inp) {
        uint32_t frame = render.PresentCount();
        if (frame >= 10 && frame <= 29) {
            inp.SetKey(aetherwin::dik::RIGHT, true);
            inp.SetKey(aetherwin::dik::Z, true);
            aetherwin::GamepadState gp{};
            gp.left_x = 0.85f;
            gp.buttons = 0x1000U;  // XINPUT_GAMEPAD_A
            inp.SetGamepadState(0, gp);
        } else {
            inp.SetKey(aetherwin::dik::RIGHT, false);
            inp.SetKey(aetherwin::dik::Z, false);
            aetherwin::GamepadState gp{};
            inp.SetGamepadState(0, gp);
        }
    });

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string console_out;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [m3] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "m3 LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "m3 RunToExit");
    Check(emu.ExitCode() == 0, "m3 ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");

    Check(render.PresentCount() == 60,
          "m3 EndFrameAndPresent count == 60 (got " + std::to_string(render.PresentCount()) + ")");
    Check(render.TotalDrawCount() >= 120,
          "m3 DrawPrimitiveUP count >= 120 (got " + std::to_string(render.TotalDrawCount()) + ")");

    bool saw_alpha = false;
    bool saw_additive = false;
    float first_player_x = -1.0f;
    float last_player_x = -1.0f;
    for (const auto& cmd : render.DrawCommands()) {
        if (cmd.blend_mode == aetherwin::BlendMode::AlphaBlend) {
            saw_alpha = true;
            if (!cmd.vertices.empty()) {
                float cx = cmd.vertices[0].pos[0] + 16.0f;
                if (first_player_x < 0.0f) first_player_x = cx;
                last_player_x = cx;
            }
        }
        if (cmd.blend_mode == aetherwin::BlendMode::Additive) {
            saw_additive = true;
        }
    }
    Check(saw_alpha, "m3 AlphaBlend draw commands recorded");
    Check(saw_additive, "m3 Additive draw commands recorded");
    Check(last_player_x > first_player_x + 70.0f,
          "m3 player X moved during frames 10..29 (" + std::to_string(first_player_x) + " -> " + std::to_string(last_player_x) + ")");

    Check(console_out.find("player_x=400.0") != std::string::npos &&
          console_out.find("shots=20") != std::string::npos &&
          console_out.find("xinput_btn=4096") != std::string::npos,
          "m3 DirectInput + XInput + joyGetPosEx output verified (" + console_out + ")");

    Check(audio.TotalSubmittedFrames() > 0 && audio.HasNonZeroSamples(),
          "m3 DirectSound produced non-zero mixed PCM (" + std::to_string(audio.TotalSubmittedFrames()) + " frames)");

    const auto& vibs = input.VibrationHistory();
    Check(!vibs.empty(), "m3 XInputSetState vibration callback received");
    if (!vibs.empty()) {
        bool left_ok = std::fabs(vibs[0].left_motor - 0.5f) < 0.02f;
        bool right_ok = std::fabs(vibs[0].right_motor - 0.25f) < 0.02f;
        Check(left_ok && right_ok,
              "m3 Vibration motors ~0.5 / ~0.25 (got " + std::to_string(vibs[0].left_motor) + ", " + std::to_string(vibs[0].right_motor) + ")");
    }
}

void RunSuiteCrtInit() {
    std::cout << "=== Running Suite CRT Init ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "msvc_crt_init_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_crt_init";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);

    std::string console_out;
    bool saw_loader_log = false;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        if (msg.find("[LOADER] Unimplemented IAT imports") != std::string::npos) {
            saw_loader_log = true;
            std::cout << "  " << msg << "\n";
        } else if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [crt_init] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "crt_init LoadExecutable (" + load_err + ")");
    Check(saw_loader_log, "crt_init logged [LOADER] Unimplemented IAT imports");
    Check(emu.RunToExit(), "crt_init RunToExit");
    Check(emu.ExitCode() == 0, "crt_init ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("CRT_INIT_OK hc=64 ver=0x0A280105") != std::string::npos,
          "crt_init output verified (" + console_out + ")");
}

void RunSuiteD3d8() {
    std::cout << "=== Running Suite D3D8 & Win32 ABI ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "d3d8_device_test_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_d3d8";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);

    std::string console_out;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [d3d8] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "d3d8 LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "d3d8 RunToExit");
    Check(emu.ExitCode() == 0, "d3d8 ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("D3D8_TEST_OK caps=2048x2048 vp=384x448") != std::string::npos,
          "d3d8 output verified (" + console_out + ")");
}

void RunSuiteDiag() {
    std::cout << "=== Running Suite Diagnostic Logging ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "diag_log_test_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_diag";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    aetherwin::EmulatorConfig cfg;
    cfg.jit_status = "TestJIT(CS_DEBUGGED=1)";
    emu.Configure(cfg);
    emu.SetBackends(&render, &audio, &input);

    std::string console_out;
    std::vector<std::string> logs;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel /*lvl*/, const std::string& msg) {
        logs.push_back(msg);
    });

    auto count_logs_containing = [&](const std::string& needle) -> size_t {
        size_t n = 0;
        for (const auto& l : logs) {
            if (l.find(needle) != std::string::npos) ++n;
        }
        return n;
    };

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "diag LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "diag RunToExit");
    Check(emu.ExitCode() == 7, "diag ExitCode == 7 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("DIAG_TEST_OK") != std::string::npos, "diag console output DIAG_TEST_OK");

    Check(count_logs_containing("[BOOT] Exe=") == 1, "diag [BOOT] header logged once");
    Check(count_logs_containing("JIT=TestJIT(CS_DEBUGGED=1)") == 1, "diag [BOOT] includes JIT status");
    Check(count_logs_containing("[LOADER] Unimplemented IAT imports") == 1, "diag [LOADER] logged");
    Check(count_logs_containing("[VFS][MISS] missing_resource.dat") == 1, "diag [VFS][MISS] deduplicated to 1");
    Check(count_logs_containing("[DIAG][SUMMARY] VFS_MISS:missing_resource.dat total=3") == 1, "diag [DIAG][SUMMARY] count=3");
    Check(count_logs_containing("[HLE][MISS] kernel32.dll!NonExistentDiagFunc") == 1, "diag [HLE][MISS] logged");
    Check(count_logs_containing("[D3D9] CreateDevice (640x480)") == 1, "diag [D3D9] CreateDevice logged");
    Check(count_logs_containing("[D3D] First CreateTexture (64x64") == 1, "diag [D3D] First CreateTexture logged");
    Check(count_logs_containing("[D3D] First BeginScene") == 1, "diag [D3D] First BeginScene logged");
    Check(count_logs_containing("[D3D] First Present (640x480") == 1, "diag [D3D] First Present logged");
    Check(count_logs_containing("[EXIT] ExitProcess(code=7)") == 1, "diag [EXIT] dump logged");
    Check(count_logs_containing("Stack top 16 words:") == 1, "diag stack top 16 words logged");
    Check(count_logs_containing("Recent HLE calls") == 1, "diag recent HLE calls logged");
}

void RunSuiteD3d8Render() {
    std::cout << "=== Running Suite D3D8 Render & Surface Copy ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "d3d8_render_test_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_d3d8_render";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);

    std::string console_out;
    std::vector<std::string> logs;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        logs.push_back(msg);
        if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [d3d8_render] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "d3d8_render LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "d3d8_render RunToExit");
    Check(emu.ExitCode() == 0, "d3d8_render ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("D3D8_RENDER_OK") != std::string::npos, "d3d8_render output verified");

    const auto& cmds = render.DrawCommands();
    Check(render.PresentCount() == 1, "d3d8_render PresentCount == 1");
    Check(cmds.size() == 3, "d3d8_render 3 draw commands (BackBuffer + Strip + Fan; got " + std::to_string(cmds.size()) + ")");
    if (cmds.size() >= 3) {
        // 0: BackBuffer quad from CopyRects(R5G6B5 red 0xF800 -> BackBuffer, A=255)
        Check(cmds[0].is_2d_rhw && cmds[0].texture != 0, "d3d8_render cmd[0] is BackBuffer quad");
        auto bb_it = render.Textures().find(cmds[0].texture);
        Check(bb_it != render.Textures().end() && bb_it->second.rgba.size() >= 4 &&
                  bb_it->second.rgba[0] == 255 && bb_it->second.rgba[1] == 0 &&
                  bb_it->second.rgba[2] == 0 && bb_it->second.rgba[3] == 255,
              "d3d8_render BackBuffer pixel RGBA == (255,0,0,255)");

        // 1: DrawPrimitiveUP(TRIANGLESTRIP, no-diffuse FVF) with X1R5G5B5 CopyRects -> TextureSurface
        Check(cmds[1].primitive_type == aetherwin::D3DPrimitiveKind::TriangleList && cmds[1].indices.size() == 6,
              "d3d8_render cmd[1] TRIANGLESTRIP expanded to 6 TriangleList indices");
        Check(!cmds[1].vertices.empty() &&
                  std::fabs(cmds[1].vertices[0].color[0] - 1.0f) < 1e-4f &&
                  std::fabs(cmds[1].vertices[0].color[3] - 1.0f) < 1e-4f,
              "d3d8_render cmd[1] no-diffuse FVF defaults vertex color to white (1,1,1,1)");
        auto t1_it = render.Textures().find(cmds[1].texture);
        Check(t1_it != render.Textures().end() && t1_it->second.rgba.size() >= 4 &&
                  t1_it->second.rgba[0] == 0 && t1_it->second.rgba[1] == 255 &&
                  t1_it->second.rgba[2] == 0 && t1_it->second.rgba[3] == 255,
              "d3d8_render Texture1 X1R5G5B5->RGBA pixel == (0,255,0,255)");

        // 2: DrawPrimitive(TRIANGLEFAN, VB) with GetSurfaceLevel->LockRect/UnlockRect R5G6B5 blue
        Check(cmds[2].primitive_type == aetherwin::D3DPrimitiveKind::TriangleList && cmds[2].indices.size() == 6,
              "d3d8_render cmd[2] TRIANGLEFAN expanded to 6 TriangleList indices");
        auto t2_it = render.Textures().find(cmds[2].texture);
        Check(t2_it != render.Textures().end() && t2_it->second.rgba.size() >= 4 &&
                  t2_it->second.rgba[0] == 0 && t2_it->second.rgba[1] == 0 &&
                  t2_it->second.rgba[2] == 255 && t2_it->second.rgba[3] == 255,
              "d3d8_render Texture2 GetSurfaceLevel->UnlockRect R5G6B5 pixel == (0,0,255,255)");
    }

    size_t trace_count = 0;
    for (const auto& l : logs) {
        if (l.find("[D3D][TRACE]") != std::string::npos) ++trace_count;
    }
    Check(trace_count >= 3, "d3d8_render emitted [D3D][TRACE] diagnostics (" + std::to_string(trace_count) + ")");
}

void RunSuiteFpuD3d8() {
    std::cout << "=== Running Suite FPU & D3D8 Formats/XYZRHW ===\n";

    // 1. Direct CpuEngine initial FPU/MXCSR state check (32-bit x86)
    {
        aetherwin::MemoryManager mem;
        aetherwin::CpuEngine cpu;
        Check(cpu.Initialize(aetherwin::Arch::X86_32, mem, nullptr), "fpu_d3d8 CpuEngine Initialize X86_32");
        uint16_t fcw = cpu.GetFpuControlWord();
        uint16_t fsw = cpu.GetFpuStatusWord();
        uint32_t mxcsr = cpu.GetMxcsr();
        Check(fcw == 0x027FU && (fcw & 0x3FU) == 0x3FU,
              "fpu_d3d8 initial FPCW == 0x027F (all 6 exceptions masked)");
        Check(fsw == 0x0000U, "fpu_d3d8 initial FPSW == 0x0000");
        Check(mxcsr == 0x1F80U, "fpu_d3d8 initial MXCSR == 0x1F80");
    }

    // 2. Direct D3DFORMAT BytesPerPixel & RGBA8888 round-trip conversion checks
    {
        using aetherwin::hle::D3DDeviceState;
        Check(D3DDeviceState::BytesPerPixel(aetherwin::hle::kD3dFmtA4R4G4B4) == 2, "fpu_d3d8 A4R4G4B4 bpp == 2");
        Check(D3DDeviceState::BytesPerPixel(aetherwin::hle::kD3dFmtA1R5G5B5) == 2, "fpu_d3d8 A1R5G5B5 bpp == 2");
        Check(D3DDeviceState::BytesPerPixel(aetherwin::hle::kD3dFmtX1R5G5B5) == 2, "fpu_d3d8 X1R5G5B5 bpp == 2");
        Check(D3DDeviceState::BytesPerPixel(aetherwin::hle::kD3dFmtR5G6B5) == 2, "fpu_d3d8 R5G6B5 bpp == 2");
        Check(D3DDeviceState::BytesPerPixel(aetherwin::hle::kD3dFmtA8R8G8B8) == 4, "fpu_d3d8 A8R8G8B8 bpp == 4");
        Check(D3DDeviceState::BytesPerPixel(aetherwin::hle::kD3dFmtX8R8G8B8) == 4, "fpu_d3d8 X8R8G8B8 bpp == 4");
        Check(D3DDeviceState::BytesPerPixel(aetherwin::hle::kD3dFmtA8) == 1, "fpu_d3d8 A8 bpp == 1");
        Check(!D3DDeviceState::IsSupportedFormat(0x31545844U /* DXT1 */), "fpu_d3d8 DXT1 unsupported");
        Check(D3DDeviceState::IsSupportedFormat(aetherwin::hle::kD3dFmtA4R4G4B4), "fpu_d3d8 A4R4G4B4 supported");

        // A4R4G4B4: 0xA84C -> A=10(170), R=8(136), G=4(68), B=12(204)
        const uint8_t a4_src[2] = {0x4C, 0xA8};
        std::vector<uint8_t> rgba;
        D3DDeviceState::ConvertTextureToRgba8888(aetherwin::hle::kD3dFmtA4R4G4B4, a4_src, 2, 1, 1, rgba);
        Check(rgba.size() == 4 && rgba[0] == 136 && rgba[1] == 68 && rgba[2] == 204 && rgba[3] == 170,
              "fpu_d3d8 A4R4G4B4 0xA84C -> RGBA(136,68,204,170)");
        uint8_t a4_rt[2] = {};
        D3DDeviceState::ConvertRgba8888ToTextureFormat(aetherwin::hle::kD3dFmtA4R4G4B4, rgba.data(), 1, 1, a4_rt, 2);
        Check(a4_rt[0] == 0x4C && a4_rt[1] == 0xA8, "fpu_d3d8 A4R4G4B4 round-trip exact");

        // A1R5G5B5: 0x83E0 -> A=1(255), R=0, G=31(255), B=0
        const uint8_t a1_src[2] = {0xE0, 0x83};
        D3DDeviceState::ConvertTextureToRgba8888(aetherwin::hle::kD3dFmtA1R5G5B5, a1_src, 2, 1, 1, rgba);
        Check(rgba[0] == 0 && rgba[1] == 255 && rgba[2] == 0 && rgba[3] == 255,
              "fpu_d3d8 A1R5G5B5 0x83E0 -> RGBA(0,255,0,255)");

        // R5G6B5: 0xF800 -> R=255, G=0, B=0, A=255
        const uint8_t r565_src[2] = {0x00, 0xF8};
        D3DDeviceState::ConvertTextureToRgba8888(aetherwin::hle::kD3dFmtR5G6B5, r565_src, 2, 1, 1, rgba);
        Check(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255,
              "fpu_d3d8 R5G6B5 0xF800 -> RGBA(255,0,0,255)");

        // X8R8G8B8: [B=10, G=20, R=30, X=0] -> RGBA(30,20,10,255)
        const uint8_t x8_src[4] = {10, 20, 30, 0};
        D3DDeviceState::ConvertTextureToRgba8888(aetherwin::hle::kD3dFmtX8R8G8B8, x8_src, 4, 1, 1, rgba);
        Check(rgba[0] == 30 && rgba[1] == 20 && rgba[2] == 10 && rgba[3] == 255,
              "fpu_d3d8 X8R8G8B8 -> RGBA(30,20,10,255)");

        // X4R4G4B4: 0x0F48 -> R=255, G=68, B=136, A=255
        const uint8_t x4_src[2] = {0x48, 0x0F};
        D3DDeviceState::ConvertTextureToRgba8888(aetherwin::hle::kD3dFmtX4R4G4B4, x4_src, 2, 1, 1, rgba);
        Check(rgba[0] == 255 && rgba[1] == 68 && rgba[2] == 136 && rgba[3] == 255,
              "fpu_d3d8 X4R4G4B4 -> RGBA(255,68,136,255)");

        // A8 & L8 & A8L8
        const uint8_t a8_src[1] = {0x7F};
        D3DDeviceState::ConvertTextureToRgba8888(aetherwin::hle::kD3dFmtA8, a8_src, 1, 1, 1, rgba);
        Check(rgba[0] == 255 && rgba[1] == 255 && rgba[2] == 255 && rgba[3] == 0x7F,
              "fpu_d3d8 A8 -> RGBA(255,255,255,127)");
        const uint8_t a8l8_src[2] = {0x40, 0xC0};
        D3DDeviceState::ConvertTextureToRgba8888(aetherwin::hle::kD3dFmtA8L8, a8l8_src, 2, 1, 1, rgba);
        Check(rgba[0] == 0x40 && rgba[1] == 0x40 && rgba[2] == 0x40 && rgba[3] == 0xC0,
              "fpu_d3d8 A8L8 -> RGBA(64,64,64,192)");
    }

    // 3. Direct XYZRHW -> Metal NDC coordinate & FVF stride checks
    {
        using aetherwin::hle::D3DDeviceState;
        float nx = 0.0f, ny = 0.0f;
        D3DDeviceState::ScreenToMetalNdc(0.0f, 0.0f, 640, 480, nx, ny);
        Check(std::fabs(nx - (-1.0f)) < 1e-5f && std::fabs(ny - 1.0f) < 1e-5f,
              "fpu_d3d8 XYZRHW (0,0) -> NDC (-1, 1)");
        D3DDeviceState::ScreenToMetalNdc(320.0f, 240.0f, 640, 480, nx, ny);
        Check(std::fabs(nx) < 1e-5f && std::fabs(ny) < 1e-5f,
              "fpu_d3d8 XYZRHW (320,240) -> NDC (0, 0)");
        D3DDeviceState::ScreenToMetalNdc(640.0f, 480.0f, 640, 480, nx, ny);
        Check(std::fabs(nx - 1.0f) < 1e-5f && std::fabs(ny - (-1.0f)) < 1e-5f,
              "fpu_d3d8 XYZRHW (640,480) -> NDC (1, -1)");
        D3DDeviceState::ScreenToMetalNdc(160.0f, 360.0f, 640, 480, nx, ny);
        Check(std::fabs(nx - (-0.5f)) < 1e-5f && std::fabs(ny - (-0.5f)) < 1e-5f,
              "fpu_d3d8 XYZRHW (160,360) -> NDC (-0.5, -0.5)");

        Check(D3DDeviceState::ComputeFvfStride(aetherwin::hle::kD3dFvfXyzRhw | aetherwin::hle::kD3dFvfDiffuse | 0x100U) == 28,
              "fpu_d3d8 FVF XYZRHW|DIFFUSE|TEX1 stride == 28");
        Check(D3DDeviceState::ComputeFvfStride(aetherwin::hle::kD3dFvfXyzRhw | 0x100U) == 24,
              "fpu_d3d8 FVF XYZRHW|TEX1 stride == 24");
        Check(D3DDeviceState::ComputeFvfStride(aetherwin::hle::kD3dFvfXyz | aetherwin::hle::kD3dFvfDiffuse | 0x100U) == 24,
              "fpu_d3d8 FVF XYZ|DIFFUSE|TEX1 stride == 24");
    }

    // 4. Guest 32-bit /MT fixture execution
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "fpu_d3d8_fix_test_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_fpu_d3d8";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);

    std::string console_out;
    std::vector<std::string> logs;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        logs.push_back(msg);
        if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [fpu_d3d8] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "fpu_d3d8 LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "fpu_d3d8 RunToExit");
    Check(emu.ExitCode() == 0, "fpu_d3d8 ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("FPU_D3D8_FIX_OK") != std::string::npos,
          "fpu_d3d8 guest console output FPU_D3D8_FIX_OK (" + console_out + ")");

    size_t fp_inexact_count = 0;
    size_t exc_1234_warn_count = 0;
    bool has_caller_fcw = false;
    bool has_summary_5 = false;
    for (const auto& l : logs) {
        if (l.find("0xC000008F") != std::string::npos) ++fp_inexact_count;
        if (l.find("[RaiseException] code=0x12345678") != std::string::npos) {
            ++exc_1234_warn_count;
            if (l.find("caller=0x") != std::string::npos && l.find("fcw=0x") != std::string::npos) {
                has_caller_fcw = true;
            }
        }
        if (l.find("[DIAG][SUMMARY] RAISE_EXC:0x12345678 total=5") != std::string::npos) {
            has_summary_5 = true;
        }
    }
    Check(fp_inexact_count == 0, "fpu_d3d8 ZERO RaiseException(0xC000008F) occurrences");
    Check(exc_1234_warn_count == 1 && has_caller_fcw && has_summary_5,
          "fpu_d3d8 RaiseException throttled with caller/fcw + summary total=5");

    const auto& cmds = render.DrawCommands();
    Check(cmds.size() == 2, "fpu_d3d8 2 draw commands recorded (got " + std::to_string(cmds.size()) + ")");
    if (cmds.size() >= 2) {
        const auto& c0 = cmds[0];
        Check(c0.is_2d_rhw && c0.vertices.size() == 4 && c0.indices.size() == 6,
              "fpu_d3d8 cmd[0] XYZRHW TRIANGLESTRIP expanded to 6 indices");
        if (!c0.vertices.empty()) {
            Check(std::fabs(c0.vertices[0].pos[0] - 100.0f) < 1e-4f &&
                      std::fabs(c0.vertices[0].pos[1] - 120.0f) < 1e-4f &&
                      std::fabs(c0.vertices[0].uv[0] - 0.25f) < 1e-4f &&
                      std::fabs(c0.vertices[0].uv[1] - 0.50f) < 1e-4f,
                  "fpu_d3d8 cmd[0] vertex 0 position & UV exact");
            Check(std::fabs(c0.vertices[0].color[0] - (64.0f / 255.0f)) < 1e-3f &&
                      std::fabs(c0.vertices[0].color[1] - (128.0f / 255.0f)) < 1e-3f &&
                      std::fabs(c0.vertices[0].color[2] - (192.0f / 255.0f)) < 1e-3f &&
                      std::fabs(c0.vertices[0].color[3] - 1.0f) < 1e-3f,
                  "fpu_d3d8 cmd[0] vertex 0 diffuse ARGB(FF,40,80,C0) -> RGBA exact");
        }
        Check(c0.fog_enable && std::fabs(c0.fog_start - 500.0f) < 1e-3f && std::fabs(c0.fog_end - 2000.0f) < 1e-3f,
              "fpu_d3d8 cmd[0] fog_start=500 & fog_end=2000 propagated");
        Check(c0.alpha_test_enable && c0.alpha_func == 6 && c0.texture_factor == 0x80C0E0FFU &&
                  c0.color_arg2 == 3 && c0.address_u == 1 && c0.address_v == 3,
              "fpu_d3d8 cmd[0] alpha_func=6, texture_factor, TSS COLORARG2=TFACTOR, ADDRESSU/V propagated");

        auto t0 = render.Textures().find(c0.texture);
        Check(t0 != render.Textures().end() && t0->second.width == 512 && t0->second.height == 256 &&
                  t0->second.rgba.size() >= 16,
              "fpu_d3d8 512x256 A4R4G4B4 texture uploaded");
        if (t0 != render.Textures().end() && t0->second.rgba.size() >= 16) {
            const auto& px = t0->second.rgba;
            // 0xF0F0, 0x8F0F, 0xFFFF, 0x408C
            Check(px[0] == 0 && px[1] == 255 && px[2] == 0 && px[3] == 255 &&
                      px[4] == 255 && px[5] == 0 && px[6] == 255 && px[7] == 136 &&
                      px[8] == 255 && px[9] == 255 && px[10] == 255 && px[11] == 255 &&
                      px[12] == 0 && px[13] == 136 && px[14] == 204 && px[15] == 68,
                  "fpu_d3d8 512x256 A4R4G4B4 pixel values exact (v*17)");
        }

        auto t1 = render.Textures().find(cmds[1].texture);
        Check(t1 != render.Textures().end() && t1->second.rgba.size() >= 4 &&
                  t1->second.rgba[0] == 170 && t1->second.rgba[1] == 85 &&
                  t1->second.rgba[2] == 0 && t1->second.rgba[3] == 136,
              "fpu_d3d8 CopyRects->LockRect alpha patch preserved RGB=(170,85,0) & updated A=136");
    }
}

void RunSuiteD3d83dInput() {
    std::cout << "=== Running Suite D3D8 3D & Input Neutral/Trace ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "d3d8_3d_input_test_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_d3d8_3d_input";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;
    input.SetGamepadCount(0);

    input.SetPollCallback([](uint32_t poll_idx, aetherwin::HeadlessInputBackend& inp) {
        if (poll_idx >= 1) {
            inp.SetGamepadCount(1);
            aetherwin::GamepadState neutral{};
            neutral.left_x = 0.0f;
            neutral.left_y = 0.0f;
            inp.SetGamepadState(0, neutral);
            inp.SetKey(aetherwin::dik::Z, true);
        }
    });

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.verbose_input_trace = true;
    emu.Configure(cfg);

    std::string console_out;
    std::vector<std::string> logs;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        logs.push_back(msg);
        if (lvl == aetherwin::LogLevel::Error || lvl == aetherwin::LogLevel::Warn) {
            std::cerr << "  [d3d8_3d_input] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "d3d8_3d_input LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "d3d8_3d_input RunToExit");
    Check(emu.ExitCode() == 0, "d3d8_3d_input ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("D3D8_3D_INPUT_OK") != std::string::npos,
          "d3d8_3d_input output D3D8_3D_INPUT_OK (" + console_out + ")");

    // Verify Clear commands (sub-rect clear + mid-frame Z-only clear)
    const auto& clears = render.ClearCommands();
    Check(clears.size() == 2, "d3d8_3d_input 2 SubmitClear commands recorded (got " + std::to_string(clears.size()) + ")");
    if (clears.size() >= 2) {
        Check(clears[0].flags == 3 && clears[0].x == 32 && clears[0].y == 16 &&
                  clears[0].width == 384 && clears[0].height == 448 && clears[0].argb == 0xFF102030U,
              "d3d8_3d_input clears[0] sub-rect (32,16,384x448) Target|Z recorded");
        Check(clears[1].flags == 2 && clears[1].x == 32 && clears[1].y == 16 &&
                  clears[1].width == 384 && clears[1].height == 448,
              "d3d8_3d_input clears[1] mid-frame Z-only clear clipped to viewport");
    }

    // Verify BackBuffer quad + 3D XYZ draw + untextured RHW + NULL-tex RHW
    const auto& cmds = render.DrawCommands();
    Check(cmds.size() == 4, "d3d8_3d_input 4 DrawCommands recorded (got " + std::to_string(cmds.size()) + ")");
    if (cmds.size() >= 4) {
        const auto& c3d = cmds[1];
        Check(!c3d.is_2d_rhw && c3d.has_texcoord && c3d.texture != 0,
              "d3d8_3d_input cmd[1] is 3D non-RHW textured draw");
        Check(c3d.viewport_x == 32 && c3d.viewport_y == 16 &&
                  c3d.viewport_width == 384 && c3d.viewport_height == 448,
              "d3d8_3d_input cmd[1] viewport (32,16,384x448) propagated");
        Check(c3d.z_enable && c3d.z_write_enable && c3d.z_func == 4 && c3d.cull_mode == 2,
              "d3d8_3d_input cmd[1] Z/Cull states propagated");
        Check(c3d.fog_enable && c3d.fog_table_mode == 3 && c3d.fog_vertex_mode == 0 &&
                  std::fabs(c3d.fog_start - 5.0f) < 1e-4f && std::fabs(c3d.fog_end - 50.0f) < 1e-4f &&
                  std::fabs(c3d.fog_density - 0.05f) < 1e-4f,
              "d3d8_3d_input cmd[1] fog table/start/end/density propagated");
        Check(c3d.color_op == 4 && c3d.color_arg1 == 2 && c3d.color_arg2 == 3 &&
                  c3d.alpha_op == 2 && c3d.alpha_arg1 == 0 && c3d.texture_factor == 0x80406080U,
              "d3d8_3d_input cmd[1] TSS0 & TEXTUREFACTOR propagated");

        // Verify row-vector MVP transform on v0=(0, 1, 0) -> world(+2,0,0) -> view(+0,0,+10) -> proj(zn=1,zf=100)
        float clip[4] = {};
        aetherwin::hle::D3DDeviceState::TransformPoint3D(c3d.mvp, 0.0f, 1.0f, 0.0f, clip);
        const float ndc_z = clip[2] / clip[3];
        Check(std::fabs(clip[0] - 2.0f) < 1e-4f && std::fabs(clip[1] - 1.0f) < 1e-4f &&
                  std::fabs(clip[3] - 10.0f) < 1e-4f && ndc_z >= 0.0f && ndc_z <= 1.0f,
              "d3d8_3d_input cmd[1] row-vector MVP transform exact & Z/W in [0,1]");

        Check(cmds[2].is_2d_rhw && !cmds[2].has_texcoord && cmds[2].texture == 0,
              "d3d8_3d_input cmd[2] no-TEX1 FVF clears bound texture (texture==0)");
        Check(cmds[3].is_2d_rhw && cmds[3].has_texcoord && cmds[3].texture == 0,
              "d3d8_3d_input cmd[3] SetTexture(0,NULL) yields texture==0");
    }

    size_t d3d_3d_trace = 0;
    size_t input_trace_joy = 0;
    for (const auto& l : logs) {
        if (l.find("[D3D][TRACE] 3D") != std::string::npos) ++d3d_3d_trace;
        if (l.find("[INPUT][TRACE] DirectInput8/Joystick") != std::string::npos) ++input_trace_joy;
    }
    Check(d3d_3d_trace >= 2, "d3d8_3d_input emitted 3D [D3D][TRACE] logs (" + std::to_string(d3d_3d_trace) + ")");
    // Only 2 distinct joystick states logged (default 0..65535 neutral, then -1000..1000 neutral; 4 idle polls didn't spam)
    Check(input_trace_joy == 2, "d3d8_3d_input [INPUT][TRACE] joystick logged only on state change (got " + std::to_string(input_trace_joy) + ")");
}

void RunSuiteD3d8FrameDump() {
    std::cout << "=== Running D3D8 Frame Dump & Stub Suite ===\n";
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path sandbox = bin_dir / "sandbox_d3d8_frame_dump";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    const fs::path exe = sandbox / "d3d8_frame_dump_test_x86.exe";
    fs::copy_file(bin_dir / "d3d8_frame_dump_test_x86.exe", exe,
                  fs::copy_options::overwrite_existing);

    aetherwin::Emulator emu;
    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;
    input.SetGamepadCount(0);

    std::vector<std::string> logs;
    std::string stdout_buf;
    emu.SetBackends(&render, &audio, &input);
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& m) {
        logs.push_back(m);
        if (lvl == aetherwin::LogLevel::Error || m.find("FAULT") != std::string::npos) {
            std::cerr << "  [d3d8_frame_dump] " << m << "\n";
        }
    });
    emu.SetConsoleOutputCallback([&](const std::string& t) { stdout_buf += t; });

    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string err;
    Check(emu.LoadExecutable(exe, err), "Load d3d8_frame_dump_test_x86.exe: " + err);

    bool manual_requested = false;
    for (int step = 0; step < 64 && !emu.HasExited() && !emu.HasFaulted(); ++step) {
        emu.RunFrame(200000);
        if (!manual_requested && render.PresentCount() == 5) {
            manual_requested = true;
            emu.RequestD3DFrameDump();
        }
    }

    Check(emu.HasExited() && !emu.HasFaulted() && emu.ExitCode() == 0,
          "d3d8_frame_dump exited cleanly (exited=" + std::to_string(emu.HasExited() ? 1 : 0) +
              ", faulted=" + std::to_string(emu.HasFaulted() ? 1 : 0) +
              ", code=" + std::to_string(emu.ExitCode()) + ")");
    Check(stdout_buf.find("D3D8_FRAME_DUMP_OK") != std::string::npos, "d3d8_frame_dump printed OK");
    Check(render.PresentCount() == 7, "d3d8_frame_dump presented 7 frames (got " + std::to_string(render.PresentCount()) + ")");

    struct CaptureBlock {
        std::string start_line;
        std::string end_line;
        std::vector<std::string> lines;
    };
    std::vector<CaptureBlock> blocks;
    CaptureBlock current;
    bool in_block = false;
    size_t stub_set_material_live = 0;
    size_t stub_set_light_live = 0;
    size_t stub_light_enable_live = 0;
    size_t stub_set_rt_live = 0;
    size_t stub_tex0_mat_live = 0;
    bool has_diag_set_material_count2 = false;

    for (const auto& l : logs) {
        if (l.find("[D3D][DUMP] === FRAME CAPTURE START") != std::string::npos) {
            in_block = true;
            current = CaptureBlock{};
            current.start_line = l;
            continue;
        }
        if (l.find("[D3D][DUMP] === FRAME CAPTURE END") != std::string::npos) {
            current.end_line = l;
            blocks.push_back(current);
            in_block = false;
            continue;
        }
        if (in_block && l.find("[D3D][DUMP]") != std::string::npos) {
            current.lines.push_back(l);
        }
        if (l.find("[D3D][STUB] Unimplemented IDirect3DDevice8::SetMaterial") != std::string::npos) ++stub_set_material_live;
        if (l.find("[D3D][STUB] Unimplemented IDirect3DDevice8::SetLight") != std::string::npos) ++stub_set_light_live;
        if (l.find("[D3D][STUB] Unimplemented IDirect3DDevice8::LightEnable") != std::string::npos) ++stub_light_enable_live;
        if (l.find("[D3D][STUB] IDirect3DDevice8::SetRenderTarget") != std::string::npos) ++stub_set_rt_live;
        if (l.find("[D3D][STUB] D3DDevice::SetTransform(TEXTURE0)") != std::string::npos) ++stub_tex0_mat_live;
        if (l.find("[DIAG][SUMMARY] D3D_STUB:IDirect3DDevice8::SetMaterial total=2") != std::string::npos) {
            has_diag_set_material_count2 = true;
        }
    }

    Check(blocks.size() == 3, "d3d8_frame_dump captured exactly 3 frames (got " + std::to_string(blocks.size()) + ")");
    if (blocks.size() == 3) {
        const auto& b0 = blocks[0];
        auto join_block = [](const CaptureBlock& b) {
            std::string all = b.start_line + "\n";
            for (const auto& line : b.lines) all += line + "\n";
            all += b.end_line;
            return all;
        };
        const std::string t0 = join_block(b0);
        Check(b0.start_line.find("reason=AUTO_FIRST_3D_XYZ") != std::string::npos,
              "Block 0 triggered by AUTO_FIRST_3D_XYZ");
        Check(b0.start_line.find("Present=1,") != std::string::npos,
              "Block 0 is Frame 2 (after Present=1)");
        Check(t0.find("SetViewport(x=32, y=16, w=384, h=448") != std::string::npos, "Block 0 logged SetViewport");
        Check(t0.find("SetTransform(type=WORLD(256), mat=") != std::string::npos, "Block 0 logged WORLD matrix");
        Check(t0.find("SetTransform(type=VIEW(2), mat=") != std::string::npos, "Block 0 logged VIEW matrix");
        Check(t0.find("SetTransform(type=PROJECTION(3), mat=") != std::string::npos, "Block 0 logged PROJECTION matrix");
        Check(t0.find("SetTransform(type=TEXTURE0(16), mat=") != std::string::npos, "Block 0 logged TEXTURE0 matrix");
        Check(t0.find("Clear(count=1, flags=0x3(TARGET|ZBUFFER), color=0xFF102030") != std::string::npos &&
                  t0.find("metalIssued=YES(") != std::string::npos,
              "Block 0 logged Clear with flags/color/rects/metalIssued");
        Check(t0.find("CopyRects(src=ImageSurface 32x32 fmt=26(A4R4G4B4) -> dst=TextureSurface 64x64 fmt=21(A8R8G8B8)") != std::string::npos,
              "Block 0 logged CopyRects");
        Check(t0.find("UpdateTexture(srcTex=") != std::string::npos, "Block 0 logged UpdateTexture");
        Check(t0.find("SetRenderTarget") != std::string::npos, "Block 0 logged SetRenderTarget");
        Check(t0.find("DrawPrimitiveUP(pt=5(TRIANGLESTRIP)") != std::string::npos, "Block 0 logged DrawPrimitiveUP");
        Check(t0.find("DrawPrimitive(pt=4(TRIANGLELIST)") != std::string::npos, "Block 0 logged DrawPrimitive");
        Check(t0.find("DrawIndexedPrimitive(pt=4(TRIANGLELIST)") != std::string::npos, "Block 0 logged DrawIndexedPrimitive");
        Check(t0.find("DrawIndexedPrimitiveUP(pt=4(TRIANGLELIST)") != std::string::npos, "Block 0 logged DrawIndexedPrimitiveUP");
        Check(t0.find("mtlfmt=RGBA8Unorm, lockWrites=2, unlocks=2, copyWrites=2") != std::string::npos,
              "Block 0 logged tex0 lockWrites/unlocks/copyWrites/mtlfmt");
        Check(t0.find("RS: ZENABLE=1 ZWRITE=1 ZFUNC=4(LESSEQUAL) CULL=2(CW)") != std::string::npos &&
                  t0.find("LIGHTING=0 FOG=1") != std::string::npos &&
                  t0.find("TFACTOR=0x80AABBCC") != std::string::npos,
              "Block 0 logged RenderStates");
        Check(t0.find("TSS0: COLOROP=4(MODULATE) ARG1=2(TEXTURE) ARG2=0(DIFFUSE)") != std::string::npos &&
                  t0.find("ADDRU=3(CLAMP) ADDRV=3(CLAMP)") != std::string::npos,
              "Block 0 logged TSS0");
        Check(t0.find("v2: pos=(1.000,-1.000,0.000) diffuse=0xFF778899") != std::string::npos &&
                  t0.find("v3: pos=(-1.000,1.000,0.000) diffuse=0xFF112233") != std::string::npos &&
                  t0.find("clip=(") != std::string::npos && t0.find("ndc=(") != std::string::npos,
              "Block 0 logged first 4 vertices with clip & NDC coords");
        Check(b0.end_line.find("totalDraws=4, rhwDraws=1, nonRhw3dDraws=3") != std::string::npos &&
                  b0.end_line.find("metalRenderPasses=1, metalEncoders=1") != std::string::npos,
              "Block 0 end summary counts exact (total=4, rhw=1, 3d=3, passes=1, enc=1)");

        Check(blocks[1].start_line.find("reason=AUTO_ACTIVE_TEXTURES_GE_20") != std::string::npos &&
                  blocks[1].start_line.find("ActiveTextures=20") != std::string::npos,
              "Block 1 triggered by AUTO_ACTIVE_TEXTURES_GE_20");
        Check(join_block(blocks[1]).find("tex0: NULL (effTex=0)") != std::string::npos,
              "Block 1 logged NULL tex0");

        Check(blocks[2].start_line.find("reason=MANUAL") != std::string::npos &&
                  blocks[2].start_line.find("Present=5,") != std::string::npos,
              "Block 2 triggered manually on Frame 6 (after Present=5)");
    }

    Check(stub_set_material_live == 1 && has_diag_set_material_count2,
          "SetMaterial stub logged once live and aggregated total=2 in DIAG SUMMARY");
    Check(stub_set_light_live == 1 && stub_light_enable_live == 1 &&
              stub_set_rt_live == 1 && stub_tex0_mat_live == 0,
          "D3D8 stubs logged via [D3D][STUB] and TEXTURE0 is no longer a stub");
}

void RunSuiteD3d8TexAudio() {
    std::cout << "=== Running Suite D3D8 TEXTURE0 / Backbuffer / Fog & DirectSound8 Streaming ===\n";

    // 1. Direct unit tests: TEXTURE0 matrix UV transform, linear fog, volume/pan/soft-clip
    {
        using aetherwin::hle::D3DDeviceState;
        const std::array<float, 16> th07_tex0 = {
            0.496f, 0.000f, 0.000f, 0.000f,
            0.000f, 0.496f, 0.000f, 0.000f,
            0.002f, 0.002f, 1.000f, 0.000f,
            0.000f, 0.000f, 0.000f, 1.000f,
        };
        float u = 0.0f, v = 0.0f;
        D3DDeviceState::TransformTexCoord2D(th07_tex0, aetherwin::hle::kD3dTtffDisable, 1.0f, 1.0f, u, v);
        Check(std::fabs(u - 1.0f) < 1e-5f && std::fabs(v - 1.0f) < 1e-5f,
              "d3d8_tex_audio D3DTTFF_DISABLE preserves UV (1,1)");

        D3DDeviceState::TransformTexCoord2D(th07_tex0, aetherwin::hle::kD3dTtffCount2, 0.0f, 0.0f, u, v);
        Check(std::fabs(u - 0.002f) < 1e-5f && std::fabs(v - 0.002f) < 1e-5f,
              "d3d8_tex_audio D3DTTFF_COUNT2 (0,0) -> (0.002, 0.002)");

        D3DDeviceState::TransformTexCoord2D(th07_tex0, aetherwin::hle::kD3dTtffCount2, 1.0f, 1.0f, u, v);
        Check(std::fabs(u - 0.498f) < 1e-5f && std::fabs(v - 0.498f) < 1e-5f,
              "d3d8_tex_audio D3DTTFF_COUNT2 (1,1) -> (0.498, 0.498)");

        const std::array<float, 16> proj_tex = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.5f, 0.5f, 2.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
        };
        D3DDeviceState::TransformTexCoord2D(
            proj_tex, aetherwin::hle::kD3dTtffCount3 | aetherwin::hle::kD3dTtffProjected,
            0.5f, 0.5f, u, v);
        Check(std::fabs(u - 0.5f) < 1e-5f && std::fabs(v - 0.5f) < 1e-5f,
              "d3d8_tex_audio D3DTTFF_COUNT3|PROJECTED divides by Z");

        Check(std::fabs(D3DDeviceState::ComputeLinearFogFactor(100.0f, 201.0f, 800.0f) - 1.0f) < 1e-5f,
              "d3d8_tex_audio LinearFog depth=100 -> 1.0");
        Check(std::fabs(D3DDeviceState::ComputeLinearFogFactor(500.5f, 201.0f, 800.0f) - 0.5f) < 1e-5f,
              "d3d8_tex_audio LinearFog depth=500.5 -> 0.5");
        Check(std::fabs(D3DDeviceState::ComputeLinearFogFactor(800.0f, 201.0f, 800.0f) - 0.0f) < 1e-5f,
              "d3d8_tex_audio LinearFog depth=800 -> 0.0");

        Check(std::fabs(aetherwin::hle::VolumeMillibelsToGain(0) - 1.0f) < 1e-5f,
              "d3d8_tex_audio Volume 0mB -> 1.0");
        Check(std::fabs(aetherwin::hle::VolumeMillibelsToGain(-600) - std::pow(10.0f, -0.3f)) < 1e-4f,
              "d3d8_tex_audio Volume -600mB -> 10^-0.3");
        Check(std::fabs(aetherwin::hle::VolumeMillibelsToGain(-2000) - 0.1f) < 1e-5f,
              "d3d8_tex_audio Volume -2000mB -> 0.1");
        Check(aetherwin::hle::VolumeMillibelsToGain(-10000) == 0.0f,
              "d3d8_tex_audio Volume -10000mB -> 0.0");

        float pl = 0.0f, pr = 0.0f;
        aetherwin::hle::ComputePanGains(-2000, pl, pr);
        Check(std::fabs(pl - 1.0f) < 1e-5f && std::fabs(pr - 0.1f) < 1e-5f,
              "d3d8_tex_audio Pan -2000mB -> L=1.0, R=0.1");
        aetherwin::hle::ComputePanGains(2000, pl, pr);
        Check(std::fabs(pl - 0.1f) < 1e-5f && std::fabs(pr - 1.0f) < 1e-5f,
              "d3d8_tex_audio Pan +2000mB -> L=0.1, R=1.0");

        bool clipped = false;
        float sc_lin = aetherwin::hle::ApplySoftClip(0.5f, clipped);
        Check(!clipped && std::fabs(sc_lin - 0.5f) < 1e-5f,
              "d3d8_tex_audio SoftClip linear below threshold");
        float sc_hi = aetherwin::hle::ApplySoftClip(2.5f, clipped);
        Check(clipped && sc_hi > 0.85f && sc_hi <= 1.0f,
              "d3d8_tex_audio SoftClip smoothly limits peak to (0.85, 1.0]");
    }

    // 2. Guest 32-bit .exe verification
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "d3d8_tex_audio_test_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_d3d8_tex_audio";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string console_out;
    std::vector<std::string> logs;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        logs.push_back(msg);
        if (lvl == aetherwin::LogLevel::Error) {
            std::cerr << "  [d3d8_tex_audio] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "d3d8_tex_audio LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(), "d3d8_tex_audio RunToExit");
    Check(emu.ExitCode() == 0, "d3d8_tex_audio ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("D3D8_TEX_AUDIO_OK") != std::string::npos,
          "d3d8_tex_audio guest OK (" + console_out + ")");

    // Extract refills=N
    int refills = 0;
    auto rpos = console_out.find("refills=");
    if (rpos != std::string::npos) {
        refills = std::atoi(console_out.c_str() + rpos + 8);
    }
    Check(refills >= 2, "d3d8_tex_audio cooperative streaming worker refilled >= 2 times (got " + std::to_string(refills) + ")");
    Check(emu.Cpu().CountHookRunCount() == 0,
          "d3d8_tex_audio NEVER invoked count_hook/tb_flush during cooperative streaming (count=" +
              std::to_string(emu.Cpu().CountHookRunCount()) + ")");

    // Frame 1: BackBuffer + 2D = 2 draws
    // Frame 2: NO BackBuffer + 3D + 2D = 2 draws (total 4)
    // Frame 3: BackBuffer (from LockRect) + 2D = 2 draws (total 6)
    // Frames 4..28 (25 audio loop frames): Present with no draws
    const auto& cmds = render.DrawCommands();
    Check(cmds.size() == 6, "d3d8_tex_audio exact 6 draw commands (BackBuffer emitted ONLY when dirty; got " + std::to_string(cmds.size()) + ")");
    if (cmds.size() >= 6) {
        // cmd[0] = Frame 1 BackBuffer quad
        // cmd[2] = Frame 2 3D draw (must NOT have a BackBuffer quad before it!)
        Check(cmds[0].is_2d_rhw && cmds[0].texture != 0, "d3d8_tex_audio cmd[0] is Frame 1 BackBuffer quad");
        Check(!cmds[2].is_2d_rhw && cmds[2].tex0_transform_flags == 2 &&
                  std::fabs(cmds[2].tex0_matrix[0] - 0.496f) < 1e-4f &&
                  std::fabs(cmds[2].tex0_matrix[8] - 0.002f) < 1e-4f,
              "d3d8_tex_audio cmd[2] is 3D draw with TEXTURE0 matrix & D3DTTFF_COUNT2");
        Check(std::fabs(cmds[2].mv[14] - 500.5f) < 1e-3f && cmds[2].is_perspective,
              "d3d8_tex_audio cmd[2] propagated view matrix mv[14]=500.5 & perspective flag");
        Check(cmds[2].fog_enable && cmds[2].fog_vertex_mode == 3 &&
                  std::fabs(cmds[2].fog_start - 201.0f) < 1e-3f &&
                  std::fabs(cmds[2].fog_end - 800.0f) < 1e-3f,
              "d3d8_tex_audio cmd[2] linear vertex fog states propagated");
        Check(cmds[3].is_2d_rhw && cmds[3].tex0_transform_flags == 2,
              "d3d8_tex_audio cmd[3] is 2D RHW (shader ignores TEXTURE0 on RHW)");
        // cmd[4] = Frame 3 BackBuffer quad written via LockRect/UnlockRect (green pixel)
        auto bb_it = render.Textures().find(cmds[4].texture);
        Check(bb_it != render.Textures().end() && bb_it->second.rgba.size() >= 4 &&
                  bb_it->second.rgba[0] == 0 && bb_it->second.rgba[1] == 255 &&
                  bb_it->second.rgba[2] == 0 && bb_it->second.rgba[3] == 255,
              "d3d8_tex_audio Frame 3 BackBuffer LockRect->UnlockRect green pixel emitted");
    }

    size_t tex0_stub_count = 0;
    size_t audio_stats_count = 0;
    for (const auto& l : logs) {
        if (l.find("[D3D][STUB] D3DDevice::SetTransform(TEXTURE0)") != std::string::npos) ++tex0_stub_count;
        if (l.find("[AUDIO][STATS]") != std::string::npos) ++audio_stats_count;
    }
    Check(tex0_stub_count == 0, "d3d8_tex_audio ZERO [D3D][STUB] SetTransform(TEXTURE0) logs");
    Check(audio_stats_count >= 3, "d3d8_tex_audio emitted [AUDIO][STATS] logs (got " + std::to_string(audio_stats_count) + ")");
    Check(audio.TotalSubmittedFrames() > 0 && audio.HasNonZeroSamples(),
          "d3d8_tex_audio produced non-zero streamed+mixed PCM (" + std::to_string(audio.TotalSubmittedFrames()) + " frames)");
}

void RunSuitePerfOpt() {
    std::cout << "=== Running PerfOpt Suite ===\n";

    // 1. RingBumpAllocator unit tests (alignment, 3 slots, Reserve/Allocate growth, reset)
    {
        aetherwin::RingBumpAllocator alloc(8192);
        auto a0 = alloc.Allocate(0, 100, 16);
        auto a1 = alloc.Allocate(0, 64, 256);
        auto a2 = alloc.Allocate(1, 512, 16);
        Check(a0.offset == 0 && !a0.grew, "perf_opt RingBumpAllocator first alloc at offset 0");
        Check(a1.offset == 256 && (a1.offset % 256 == 0), "perf_opt RingBumpAllocator aligns 256B cleanly");
        Check(a2.offset == 0 && alloc.SlotUsed(0) == 320 && alloc.SlotUsed(1) == 512,
              "perf_opt RingBumpAllocator keeps slots independent");

        size_t new_cap = 0;
        bool grew_fit = alloc.Reserve(0, 1024, new_cap);
        Check(!grew_fit && new_cap == 8192, "perf_opt Reserve returns false when fitting in capacity");

        bool grew_big = alloc.Reserve(0, 20000, new_cap);
        Check(grew_big && new_cap >= 20000 && (new_cap % 4096 == 0) && alloc.SlotUsed(0) == 0,
              "perf_opt Reserve grows capacity cleanly & resets offset for atomic multi-slice draw");

        auto a3 = alloc.Allocate(2, 12000, 16);
        Check(a3.grew && alloc.TotalGrows() == 2,
              "perf_opt Allocate grows slot independently & tracks TotalGrows");
        alloc.BeginFrame(0);
        Check(alloc.SlotUsed(0) == 0 && alloc.SlotUsed(1) == 512,
              "perf_opt BeginFrame resets target slot only");
    }

    // 2. DrawBatching & compact state cache keys
    {
        aetherwin::D3DDrawCommand d1;
        d1.primitive_type = aetherwin::D3DPrimitiveKind::TriangleList;
        d1.is_2d_rhw = true;
        d1.texture = 42;
        d1.alpha_blend_enable = true;
        d1.vertices.resize(4);
        d1.indices = {0, 1, 2, 1, 3, 2};

        aetherwin::D3DDrawCommand d2 = d1;
        Check(aetherwin::CanBatchDrawCommands(d1, d2), "perf_opt CanBatchDrawCommands matches identical 2D state");
        Check(aetherwin::TryAppendBatchedDraw(d1, d2), "perf_opt TryAppendBatchedDraw merges indexed quads");
        Check(d1.vertices.size() == 8 && d1.indices.size() == 12 &&
                  d1.indices[6] == 4 && d1.indices[10] == 7,
              "perf_opt TryAppendBatchedDraw offsets appended indices by base vertex 4");

        // Unindexed TriangleList merge path
        aetherwin::D3DDrawCommand u1;
        u1.primitive_type = aetherwin::D3DPrimitiveKind::TriangleList;
        u1.is_2d_rhw = true;
        u1.vertices.resize(3);
        aetherwin::D3DDrawCommand u2 = u1;
        Check(aetherwin::TryAppendBatchedDraw(u1, u2) && u1.vertices.size() == 6 && u1.indices.empty(),
              "perf_opt TryAppendBatchedDraw fast-paths unindexed TriangleList");

        // Incompatible state checks
        aetherwin::D3DDrawCommand diff_tex = d2;
        diff_tex.texture = 99;
        Check(!aetherwin::CanBatchDrawCommands(d1, diff_tex), "perf_opt splits batch on different texture");

        aetherwin::D3DDrawCommand diff_blend = d2;
        diff_blend.alpha_blend_enable = false;
        Check(!aetherwin::CanBatchDrawCommands(d1, diff_blend), "perf_opt splits batch on blend state change");

        aetherwin::D3DDrawCommand diff_aref = d2;
        diff_aref.alpha_ref = 0.5f;
        Check(!aetherwin::CanBatchDrawCommands(d1, diff_aref), "perf_opt splits batch on alpha_ref change");

        aetherwin::D3DDrawCommand d3d_a = d2;
        d3d_a.is_2d_rhw = false;
        aetherwin::D3DDrawCommand d3d_b = d3d_a;
        d3d_b.mvp[12] = 10.0f;
        Check(!aetherwin::CanBatchDrawCommands(d3d_a, d3d_b), "perf_opt splits 3D batch on different MVP");

        aetherwin::D3DDrawCommand huge = d2;
        huge.vertices.resize(65530);
        Check(!aetherwin::CanBatchDrawCommands(d1, huge), "perf_opt splits batch exceeding 65535 verts");

        Check(aetherwin::MakePsoCacheKey(true, 5, 6, 1, true) ==
                  aetherwin::MakePsoCacheKey(true, 5, 6, 1, true) &&
                  aetherwin::MakePsoCacheKey(true, 5, 6, 1, true) !=
                      aetherwin::MakePsoCacheKey(true, 5, 2, 1, true) &&
                  aetherwin::MakeDepthStencilCacheKey(true, true, 4) !=
                      aetherwin::MakeDepthStencilCacheKey(false, false, 8) &&
                  aetherwin::MakeSamplerCacheKey(1, 3) != aetherwin::MakeSamplerCacheKey(3, 3),
              "perf_opt compact PSO/DepthStencil/Sampler keys uniquely distinguish states");
    }

    // 3. Guest 125-frame run: MemoryManager::TranslateGuestPtr, [PERF] emission, Zero-Alloc HLE history
    fs::path bin_dir(AETHERWIN_FIXTURES_BIN_DIR);
    fs::path exe_src = bin_dir / "perf_opt_test_x86.exe";
    fs::path sandbox = bin_dir / "sandbox_perf_opt";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox, ec);
    fs::path emu_exe = sandbox / exe_src.filename();
    fs::copy_file(exe_src, emu_exe, fs::copy_options::overwrite_existing);

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;

    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string console_out;
    std::vector<std::string> logs;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        logs.push_back(msg);
        if (lvl == aetherwin::LogLevel::Error) {
            std::cerr << "  [perf_opt] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(emu_exe, load_err), "perf_opt LoadExecutable (" + load_err + ")");

    // Direct pointer tests on initialized MemoryManager
    {
        auto& mem = emu.Memory();
        mem.ConsumeUcReadCount();
        mem.ConsumeDirectReadCount();
        uint64_t heap_ptr = mem.AllocateHeap(256, true);
        Check(heap_ptr != 0, "perf_opt AllocateHeap for direct-ptr test");
        const uint8_t* direct_r = mem.TranslateGuestPtr(heap_ptr, 64);
        uint8_t* direct_w = mem.TranslateGuestPtrWritable(heap_ptr, 64);
        Check(direct_r != nullptr && direct_w != nullptr, "perf_opt TranslateGuestPtr returns non-null for RW heap");
        mem.WriteU32(heap_ptr + 8, 0xCAFEBABEU);
        uint32_t read_back = mem.ReadU32(heap_ptr + 8);
        uint32_t raw_back = 0;
        std::memcpy(&raw_back, direct_r + 8, 4);
        Check(read_back == 0xCAFEBABEU && raw_back == 0xCAFEBABEU,
              "perf_opt direct-ptr read/write roundtrip matches guest RAM");
        Check(mem.DirectReadCount() > 0 && mem.UcReadCount() == 0,
              "perf_opt in-region ReadU32 used direct host memory (ucReads == 0)");
        Check(mem.TranslateGuestPtr(0x00001000ULL, 16) == nullptr,
              "perf_opt TranslateGuestPtr rejects unmapped memory");
        Check(mem.TranslateGuestPtrWritable(aetherwin::layout32::kReturnSentinel, 4) == nullptr,
              "perf_opt TranslateGuestPtrWritable rejects exec page to preserve TB invalidation");
    }

    uint32_t iters = 0;
    while (!emu.HasExited() && !emu.HasFaulted() && iters < 400) {
        if (!emu.RunFrame(200000)) {
            break;
        }
        ++iters;
    }
    Check(emu.HasExited() && !emu.HasFaulted() && emu.ExitCode() == 0,
          "perf_opt 125-frame RunFrame loop exited cleanly with code 0");
    Check(console_out.find("PERF_OPT_OK frames=125") != std::string::npos,
          "perf_opt guest printed PERF_OPT_OK (" + console_out + ")");
    Check(render.PresentCount() == 125,
          "perf_opt rendered 125 Present frames (got " + std::to_string(render.PresentCount()) + ")");
    Check(render.TotalDrawCount() >= 125U * 9U,
          "perf_opt rendered >= 1125 draws (got " + std::to_string(render.TotalDrawCount()) + ")");

    std::string perf_line;
    for (const auto& l : logs) {
        if (l.rfind("[PERF]", 0) == 0) {
            perf_line = l;
            break;
        }
    }
    Check(!perf_line.empty(), "perf_opt emitted [PERF] summary line at 120 frames");
    if (!perf_line.empty()) {
        Check(perf_line.find("fps=") != std::string::npos &&
                  perf_line.find("frameMs=") != std::string::npos &&
                  perf_line.find("cpuEmu=") != std::string::npos &&
                  perf_line.find("d3d=") != std::string::npos &&
                  perf_line.find("draws=") != std::string::npos &&
                  perf_line.find("verts=") != std::string::npos &&
                  perf_line.find("hleCalls=") != std::string::npos &&
                  perf_line.find("ucReads=") != std::string::npos,
              "perf_opt [PERF] line contains all required telemetry fields: " + perf_line);
    }

    std::string dump = emu.Cpu().BuildStateDump("perf_opt_dump");
    Check(dump.find("Recent HLE calls") != std::string::npos &&
              (dump.find("ExitProcess") != std::string::npos || dump.find("Present") != std::string::npos),
          "perf_opt zero-alloc HLE ring buffer preserved recent API names in BuildStateDump");
}

void RunSuiteTh12Perf() {
    std::cout << "=== Running Th12Perf Suite ===\n";

    // 1. Unit tests for pure C++ image decoder (PNG & BMP)
    {
        static const uint8_t kPng2x2[77] = {
            0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
            0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
            0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02,
            0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D,
            0x24, 0x00, 0x00, 0x00, 0x14, 0x49, 0x44, 0x41,
            0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
            0xFF, 0x3F, 0x08, 0x31, 0x00, 0x49, 0x10, 0x1B,
            0x00, 0x4F, 0xC2, 0x08, 0xF8, 0xC8, 0x89, 0x27,
            0x78, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E,
            0x44, 0xAE, 0x42, 0x60, 0x82
        };
        aetherwin::DecodedImage img;
        Check(aetherwin::DecodeImageFromMemory(kPng2x2, sizeof(kPng2x2), img),
              "th12_perf DecodeImageFromMemory decodes 2x2 RGBA PNG");
        Check(img.width == 2 && img.height == 2 && img.format == aetherwin::ImageFormat::Png &&
                  img.rgba.size() == 16 &&
                  img.rgba[0] == 255 && img.rgba[1] == 0 && img.rgba[2] == 0 && img.rgba[3] == 255 &&
                  img.rgba[4] == 255 && img.rgba[5] == 0 && img.rgba[6] == 255 && img.rgba[7] == 255 &&
                  img.rgba[8] == 0 && img.rgba[9] == 255 && img.rgba[10] == 0 && img.rgba[11] == 255 &&
                  img.rgba[12] == 0 && img.rgba[13] == 0 && img.rgba[14] == 255 && img.rgba[15] == 255,
              "th12_perf PNG decoded pixel values exact");

        // Minimal 2x1 24-bit BI_RGB BMP (bottom-up)
        std::vector<uint8_t> bmp(54 + 8, 0);
        bmp[0] = 'B'; bmp[1] = 'M';
        bmp[10] = 54;
        bmp[14] = 40;
        bmp[18] = 2;  // width = 2
        bmp[22] = 1;  // height = 1
        bmp[26] = 1;  // planes = 1
        bmp[28] = 24; // bpp = 24
        // Pixel (0,0): Blue (BGR: FF,00,00); Pixel (1,0): Red (BGR: 00,00,FF)
        bmp[54] = 0xFF; bmp[55] = 0x00; bmp[56] = 0x00;
        bmp[57] = 0x00; bmp[58] = 0x00; bmp[59] = 0xFF;
        aetherwin::DecodedImage bimg;
        Check(aetherwin::DecodeImageFromMemory(bmp.data(), bmp.size(), bimg) &&
                  bimg.width == 2 && bimg.height == 1 && bimg.format == aetherwin::ImageFormat::Bmp &&
                  bimg.rgba[0] == 0 && bimg.rgba[2] == 255 &&
                  bimg.rgba[4] == 255 && bimg.rgba[6] == 0,
              "th12_perf DecodeImageFromMemory decodes 24-bit BMP");
    }

    // 2. Verify all 41 th12.exe IAT APIs are registered & free-list heap/COM reuse works
    fs::path exe_path = fs::path(AETHERWIN_FIXTURES_BIN_DIR) / "th12_perf_test_x86.exe";
    Check(fs::exists(exe_path), "th12_perf fixture exists: " + exe_path.string());

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;
    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string console_out;
    std::vector<std::string> logs;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        logs.push_back(msg);
        if (lvl == aetherwin::LogLevel::Error) {
            std::cerr << "  [th12_perf] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(exe_path, load_err), "th12_perf LoadExecutable (" + load_err + ")");

    // MemoryManager free-list coalescing & FreeCom unit checks
    {
        uint64_t p1 = emu.Memory().AllocateHeap(256, true);
        uint64_t p2 = emu.Memory().AllocateHeap(256, true);
        emu.Memory().FreeHeap(p1);
        emu.Memory().FreeHeap(p2);
        uint64_t p_merged = emu.Memory().AllocateHeap(512, false);
        Check(p_merged == p1, "th12_perf MemoryManager coalesces freed adjacent heap blocks");
        emu.Memory().FreeHeap(p_merged);

        uint64_t c1 = emu.Memory().AllocateCom(16, 16);
        emu.Memory().FreeCom(c1, 16);
        uint64_t c2 = emu.Memory().AllocateCom(16, 16);
        Check(c2 == c1, "th12_perf MemoryManager FreeCom reuses COM slots");
        emu.Memory().FreeCom(c2, 16);
    }

    const auto& disp = emu.Dispatcher();
    const char* d3dx_apis[] = {
        "D3DXMatrixLookAtLH", "D3DXMatrixPerspectiveFovLH", "D3DXMatrixMultiply",
        "D3DXMatrixTranslation", "D3DXMatrixRotationX", "D3DXMatrixRotationY",
        "D3DXMatrixRotationZ", "D3DXVec3Normalize", "D3DXVec2Normalize",
        "D3DXVec3Transform", "D3DXVec3Project", "D3DXVec3ProjectArray",
        "D3DXCreateTexture", "D3DXCreateTextureFromFileInMemoryEx",
        "D3DXLoadSurfaceFromFileInMemory", "D3DXLoadSurfaceFromMemory",
        "D3DXLoadSurfaceFromSurface"
    };
    const char* u32_apis[] = {
        "DialogBoxParamA", "EndDialog", "GetDlgItem", "IsDlgButtonChecked",
        "FindWindowA", "SetForegroundWindow", "DrawTextA"
    };
    const char* k32_apis[] = {
        "GetUserDefaultLCID", "SetConsoleCtrlHandler", "CreateProcessA",
        "GetExitCodeProcess", "FindResourceA", "LoadResource", "LockResource",
        "FreeResource", "SizeofResource", "FormatMessageA", "IsValidCodePage",
        "FatalAppExitA", "EnumSystemLocalesA", "IsValidLocale", "GetLocaleInfoW",
        "WriteConsoleA", "WriteConsoleW"
    };
    bool all_41 = true;
    for (const char* fn : d3dx_apis) {
        if (!disp.IsImplemented("d3dx9_40.dll", fn)) {
            std::cerr << "  missing d3dx9_40.dll!" << fn << "\n";
            all_41 = false;
        }
    }
    for (const char* fn : u32_apis) {
        if (!disp.IsImplemented("user32.dll", fn)) {
            std::cerr << "  missing user32.dll!" << fn << "\n";
            all_41 = false;
        }
    }
    for (const char* fn : k32_apis) {
        if (!disp.IsImplemented("kernel32.dll", fn)) {
            std::cerr << "  missing kernel32.dll!" << fn << "\n";
            all_41 = false;
        }
    }
    Check(all_41, "th12_perf all 41 th12.exe IAT imports implemented");

    for (int f = 0; f < 400 && !emu.HasExited() && !emu.HasFaulted(); ++f) {
        emu.RunFrame();
    }
    Check(!emu.HasFaulted() && emu.HasExited() && emu.ExitCode() == 0,
          "th12_perf ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("TH12_PERF_OK") != std::string::npos,
          "th12_perf guest OK (" + console_out + ")");
    Check(render.Textures().size() <= 4,
          "th12_perf released textures freed from backend (remaining=" + std::to_string(render.Textures().size()) + ")");
    uint32_t audio_bufs = aetherwin::hle::GetActiveAudioBufferCount(emu);
    Check(audio_bufs <= 2,
          "th12_perf released DirectSound buffers pruned (remaining=" + std::to_string(audio_bufs) + ")");

    // Verify D3D9 RenderTarget ping-pong, StretchRect, multi-pass stats, and X8R8G8B8 opaque alpha
    Check(render.SetRenderTargetCommands().size() >= 3,
          "th12_perf emitted >= 3 SetRenderTarget commands (got " + std::to_string(render.SetRenderTargetCommands().size()) + ")");
    Check(render.StretchRectCommands().size() >= 1,
          "th12_perf emitted >= 1 StretchRect command (got " + std::to_string(render.StretchRectCommands().size()) + ")");
    Check(render.GetLastFrameStats().render_pass_count >= 3,
          "th12_perf multi-pass render_pass_count >= 3 (got " + std::to_string(render.GetLastFrameStats().render_pass_count) + ")");
    const auto& th12_draws = render.DrawCommands();
    Check(!th12_draws.empty() && th12_draws.back().texture != 0 && !th12_draws.back().texture_has_alpha,
          "th12_perf final X8R8G8B8 draw propagated texture_has_alpha=false");

    bool found_stub_5_or_19 = false;
    bool found_ext_perf = false;
    size_t input_trace_lines = 0;
    for (const auto& l : logs) {
        if (l.find("IDirect3DDevice9::Slot_5") != std::string::npos ||
            l.find("IDirect3DDevice9::Slot_19") != std::string::npos) {
            found_stub_5_or_19 = true;
        }
        if (l.find("[INPUT][TRACE]") != std::string::npos) {
            ++input_trace_lines;
        }
        if (l.find("[PERF]") != std::string::npos &&
            l.find("maxMs=") != std::string::npos &&
            l.find("worker=") != std::string::npos &&
            l.find("gSleep=") != std::string::npos &&
            l.find("pacing=") != std::string::npos &&
            l.find("activeTex=") != std::string::npos &&
            l.find("metalBufs=") != std::string::npos &&
            l.find("audioBufs=") != std::string::npos &&
            l.find("jitUsedMB=") != std::string::npos &&
            l.find("jitFlushes=") != std::string::npos &&
            l.find("rssMB=") != std::string::npos) {
            found_ext_perf = true;
            std::cout << "  " << l << "\n";
        }
    }
    Check(!found_stub_5_or_19, "th12_perf ZERO [D3D][STUB] logs for Slot_5 / Slot_19");
    Check(found_ext_perf, "th12_perf [PERF] includes maxMs/worker/gSleep/pacing/activeTex/metalBufs/audioBufs/jitUsedMB/jitFlushes/rssMB");
    Check(input_trace_lines == 0, "th12_perf default verbose_input_trace=false emits ZERO [INPUT][TRACE] lines (got " + std::to_string(input_trace_lines) + ")");

    // 3. Stereo-linked peak limiter unit test: 7 simultaneous full-scale sine waves -> 0 clips & healthy RMS
    {
        float limiter_gain = 1.0f;
        uint64_t clips = 0;
        double sum_sq = 0.0;
        constexpr uint32_t kSr = 48000;
        constexpr size_t kFrames = 2000;
        constexpr float kPi2 = 6.28318530718f;
        for (size_t i = 0; i < kFrames; ++i) {
            float mix_l = 0.0f;
            float mix_r = 0.0f;
            for (int v = 0; v < 7; ++v) {
                float freq = 220.0f + 137.0f * static_cast<float>(v);
                float s = std::sin(kPi2 * freq * static_cast<float>(i) / static_cast<float>(kSr));
                mix_l += s * 0.60f;
                mix_r += s * 0.60f;
            }
            aetherwin::hle::ApplyStereoPeakLimiter(mix_l, mix_r, limiter_gain, kSr);
            bool cl = false, cr = false;
            float ol = aetherwin::hle::ApplySoftClip(mix_l, cl);
            float or_ = aetherwin::hle::ApplySoftClip(mix_r, cr);
            if (cl) ++clips;
            if (cr) ++clips;
            sum_sq += static_cast<double>(ol) * ol;
            (void)or_;
        }
        double rms = std::sqrt(sum_sq / static_cast<double>(kFrames));
        Check(clips == 0, "th12_perf stereo peak limiter eliminates clips on 7-voice mix (clips=" + std::to_string(clips) + ")");
        Check(rms > 0.25, "th12_perf stereo peak limiter preserves healthy loudness RMS=" + std::to_string(rms));
    }
}

void RunSuitePersistentBb() {
    std::cout << "[Suite PersistentBb]\n";
    const std::string exe_path = std::string(AETHERWIN_FIXTURES_BIN_DIR) + "/persistent_bb_test_x86.exe";

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;
    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string console_out;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        if (lvl == aetherwin::LogLevel::Error) {
            std::cerr << "  [persistent_bb] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(exe_path, load_err), "persistent_bb LoadExecutable (" + load_err + ")");

    for (int f = 0; f < 50 && !emu.HasExited() && !emu.HasFaulted(); ++f) {
        emu.RunFrame();
    }
    Check(!emu.HasFaulted() && emu.HasExited() && emu.ExitCode() == 0,
          "persistent_bb ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("PERSISTENT_BB_OK") != std::string::npos,
          "persistent_bb guest OK (" + console_out + ")");

    const auto& clr_hist = render.BeginClearFlagsHistory();
    Check(clr_hist.size() >= 2,
          "persistent_bb recorded >= 2 BeginFrame calls (got " + std::to_string(clr_hist.size()) + ")");
    if (clr_hist.size() >= 2) {
        Check((clr_hist[0] & 1U) != 0,
              "persistent_bb frame 1 BeginFrame has TARGET clear flag (got " + std::to_string(clr_hist[0]) + ")");
        Check((clr_hist[1] & 1U) == 0,
              "persistent_bb frame 2 BeginFrame preserves color (no TARGET clear, got " + std::to_string(clr_hist[1]) + ")");
        Check((clr_hist[1] & 2U) != 0,
              "persistent_bb frame 2 BeginFrame keeps ZBUFFER clear flag (got " + std::to_string(clr_hist[1]) + ")");
    }

    uint8_t hud_px[4] = {0, 0, 0, 0};
    uint8_t play_px[4] = {0, 0, 0, 0};
    uint8_t dirty_px[4] = {0, 0, 0, 0};
    Check(render.GetPersistentPixel(450, 60, hud_px), "persistent_bb read HUD pixel (450,60)");
    Check(render.GetPersistentPixel(100, 100, play_px), "persistent_bb read playfield pixel (100,100)");
    Check(render.GetPersistentPixel(490, 110, dirty_px), "persistent_bb read dirty tile pixel (490,110)");

    Check(hud_px[0] == 0x20 && hud_px[1] == 0x60 && hud_px[2] == 0xFF && hud_px[3] == 0xFF,
          "persistent_bb HUD retains blue after Z-only clear frame (got " +
              std::to_string(hud_px[0]) + "," + std::to_string(hud_px[1]) + "," +
              std::to_string(hud_px[2]) + "," + std::to_string(hud_px[3]) + ")");
    Check(play_px[0] == 0xFF && play_px[1] == 0x30 && play_px[2] == 0x30 && play_px[3] == 0xFF,
          "persistent_bb playfield updated to red (got " +
              std::to_string(play_px[0]) + "," + std::to_string(play_px[1]) + "," +
              std::to_string(play_px[2]) + "," + std::to_string(play_px[3]) + ")");
    Check(dirty_px[0] == 0xFF && dirty_px[1] == 0xFF && dirty_px[2] == 0x00 && dirty_px[3] == 0xFF,
          "persistent_bb dirty score tile updated to yellow (got " +
              std::to_string(dirty_px[0]) + "," + std::to_string(dirty_px[1]) + "," +
              std::to_string(dirty_px[2]) + "," + std::to_string(dirty_px[3]) + ")");
}

void RunSuiteGdiText() {
    std::cout << "[Suite GdiText]\n";
    const std::string exe_path = std::string(AETHERWIN_FIXTURES_BIN_DIR) + "/gdi_text_test_x86.exe";

    aetherwin::HeadlessRenderBackend render;
    aetherwin::HeadlessAudioBackend audio;
    aetherwin::HeadlessInputBackend input;
    aetherwin::Emulator emu;
    emu.SetBackends(&render, &audio, &input);
    aetherwin::EmulatorConfig cfg;
    cfg.deterministic_clock = true;
    emu.Configure(cfg);

    std::string console_out;
    bool saw_gdi_text_log = false;
    bool saw_nonzero_diag = false;
    bool saw_dib_masks_diag = false;
    bool saw_d3d_tex_upload_diag = false;
    emu.SetConsoleOutputCallback([&](const std::string& s) { console_out += s; });
    emu.SetLogCallback([&](aetherwin::LogLevel lvl, const std::string& msg) {
        if (msg.find("[GDI][TEXT]") != std::string::npos) {
            saw_gdi_text_log = true;
            auto pos = msg.find("nonZeroPx=");
            if (pos != std::string::npos) {
                unsigned long nz = std::strtoul(msg.c_str() + pos + 10, nullptr, 10);
                if (nz > 0) saw_nonzero_diag = true;
            }
            if (msg.find("comp=") != std::string::npos && msg.find("masks=") != std::string::npos) {
                saw_dib_masks_diag = true;
            }
            std::cout << "  " << msg << "\n";
        }
        if (msg.find("[D3D][TEX] Upload") != std::string::npos && msg.find("fmt=26") != std::string::npos) {
            auto pos = msg.find("nonZeroAlphaPx=");
            if (pos != std::string::npos) {
                unsigned long nz = std::strtoul(msg.c_str() + pos + 15, nullptr, 10);
                if (nz > 0) saw_d3d_tex_upload_diag = true;
            }
            std::cout << "  " << msg << "\n";
        }
        if (lvl == aetherwin::LogLevel::Error) {
            std::cerr << "  [gdi_text] " << msg << "\n";
        }
    });

    std::string load_err;
    Check(emu.LoadExecutable(exe_path, load_err), "gdi_text LoadExecutable (" + load_err + ")");
    Check(emu.RunToExit(500000), "gdi_text RunToExit");
    Check(!emu.HasFaulted() && emu.HasExited() && emu.ExitCode() == 0,
          "gdi_text ExitCode == 0 (got " + std::to_string(emu.ExitCode()) + ")");
    Check(console_out.find("GDI_TEXT_OK") != std::string::npos,
          "gdi_text guest OK (" + console_out + ")");
    Check(saw_gdi_text_log, "gdi_text emitted one-time [GDI][TEXT] diagnostic log");
    Check(saw_nonzero_diag, "gdi_text emitted non-whitespace [GDI][TEXT] log with nonZeroPx > 0");
    Check(saw_dib_masks_diag, "gdi_text [GDI][TEXT] log includes comp= and masks=");
    Check(saw_d3d_tex_upload_diag, "gdi_text emitted [D3D][TEX] Upload fmt=26 nonZeroAlphaPx > 0");

    // Verify D3D8 A4R4G4B4 dynamic texture re-upload (3 LockRect/UnlockRect cycles)
    // and Touhou InvertAlpha 512x64 A4R4G4B4 texture upload.
    bool found_reupload_tex = false;
    bool cyan_pixel_ok = false;
    bool found_invert_alpha_tex = false;
    uint32_t outline_rgba_px = 0;
    uint32_t fg_rgba_px = 0;
    uint32_t margin_alpha_bad = 0;
    for (const auto& kv : render.Textures()) {
        uint32_t updates = render.TextureUpdateCount(kv.first);
        if (updates >= 3 && kv.second.width == 256 && kv.second.height == 64) {
            found_reupload_tex = true;
            size_t off = (4U * kv.second.width + 4U) * 4U;
            if (off + 4 <= kv.second.rgba.size()) {
                const uint8_t r = kv.second.rgba[off + 0];
                const uint8_t g = kv.second.rgba[off + 1];
                const uint8_t b = kv.second.rgba[off + 2];
                const uint8_t a = kv.second.rgba[off + 3];
                cyan_pixel_ok = (r == 0 && g == 255 && b == 255 && a == 255);
            }
        }
        if (kv.second.width == 512 && kv.second.height == 64 &&
            kv.second.rgba.size() >= 512U * 64U * 4U) {
            found_invert_alpha_tex = true;
            for (uint32_t y = 4; y < 44; ++y) {
                for (uint32_t x = 10; x < 512; ++x) {
                    size_t off = (static_cast<size_t>(y) * 512U + x) * 4U;
                    const uint8_t r = kv.second.rgba[off + 0];
                    const uint8_t g = kv.second.rgba[off + 1];
                    const uint8_t b = kv.second.rgba[off + 2];
                    const uint8_t a = kv.second.rgba[off + 3];
                    if (a > 0 && r == 0 && g == 0 && b == 0) {
                        ++outline_rgba_px;
                    }
                    if (a > 0 && r >= 200 && g >= 220 && b >= 240) {
                        ++fg_rgba_px;
                    }
                }
            }
            for (uint32_t y = 52; y < 64; ++y) {
                for (uint32_t x = 0; x < 512; ++x) {
                    size_t off = (static_cast<size_t>(y) * 512U + x) * 4U;
                    if (kv.second.rgba[off + 3] != 0) {
                        ++margin_alpha_bad;
                    }
                }
            }
        }
    }
    Check(found_reupload_tex, "gdi_text D3D8 A4R4G4B4 texture re-uploaded >= 3 times");
    Check(cyan_pixel_ok, "gdi_text 3rd LockRect/UnlockRect wrote opaque cyan (0,255,255,255) at (4,4)");
    Check(found_invert_alpha_tex, "gdi_text found 512x64 InvertAlpha A4R4G4B4 texture");
    Check(outline_rgba_px >= 50, "gdi_text InvertAlpha RGBA cache has opaque black outline px >= 50 (got " + std::to_string(outline_rgba_px) + ")");
    Check(fg_rgba_px >= 50, "gdi_text InvertAlpha RGBA cache has opaque bright text px >= 50 (got " + std::to_string(fg_rgba_px) + ")");
    Check(margin_alpha_bad == 0, "gdi_text InvertAlpha RGBA cache margin alpha all zero (bad=" + std::to_string(margin_alpha_bad) + ")");
}

}  // namespace

int main(int argc, char** argv) {
    std::string suite = "all";
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--suite") {
            suite = argv[i + 1];
        }
    }

    if (suite == "m1" || suite == "all") {
        RunSuiteM1();
    }
    if (suite == "m2" || suite == "all") {
        RunSuiteM2();
    }
    if (suite == "m3" || suite == "all") {
        RunSuiteM3();
    }
    if (suite == "crt_init" || suite == "all") {
        RunSuiteCrtInit();
    }
    if (suite == "d3d8" || suite == "all") {
        RunSuiteD3d8();
    }
    if (suite == "diag" || suite == "all") {
        RunSuiteDiag();
    }
    if (suite == "d3d8_render" || suite == "all") {
        RunSuiteD3d8Render();
    }
    if (suite == "fpu_d3d8" || suite == "all") {
        RunSuiteFpuD3d8();
    }
    if (suite == "d3d8_3d_input" || suite == "all") {
        RunSuiteD3d83dInput();
    }
    if (suite == "d3d8_frame_dump" || suite == "all") {
        RunSuiteD3d8FrameDump();
    }
    if (suite == "d3d8_tex_audio" || suite == "all") {
        RunSuiteD3d8TexAudio();
    }
    if (suite == "perf_opt" || suite == "all") {
        RunSuitePerfOpt();
    }
    if (suite == "th12_perf" || suite == "all") {
        RunSuiteTh12Perf();
    }
    if (suite == "persistent_bb" || suite == "all") {
        RunSuitePersistentBb();
    }
    if (suite == "gdi_text" || suite == "all") {
        RunSuiteGdiText();
    }

    return g_failed ? 1 : 0;
}
