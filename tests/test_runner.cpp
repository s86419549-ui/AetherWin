#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "aetherwin/emulator.hpp"
#include "aetherwin/headless_backends.hpp"
#include "aetherwin/input_keys.hpp"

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

    return g_failed ? 1 : 0;
}
