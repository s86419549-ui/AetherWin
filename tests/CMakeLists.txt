add_executable(test_runner
    test_runner.cpp
)

target_link_libraries(test_runner
    PRIVATE
        aetherwin_core
)

target_compile_definitions(test_runner
    PRIVATE
        AETHERWIN_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
        AETHERWIN_FIXTURES_BIN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/bin"
)

if(MSVC)
    target_compile_definitions(test_runner PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(test_runner PRIVATE /W4 /utf-8 /permissive-)
else()
    target_compile_options(test_runner PRIVATE -Wall -Wextra)
endif()

add_test(NAME aetherwin_m1 COMMAND test_runner --suite m1)
add_test(NAME aetherwin_m2 COMMAND test_runner --suite m2)
add_test(NAME aetherwin_m3 COMMAND test_runner --suite m3)
add_test(NAME aetherwin_crt_init COMMAND test_runner --suite crt_init)
add_test(NAME aetherwin_d3d8 COMMAND test_runner --suite d3d8)
add_test(NAME aetherwin_diag COMMAND test_runner --suite diag)
add_test(NAME aetherwin_d3d8_render COMMAND test_runner --suite d3d8_render)
add_test(NAME aetherwin_fpu_d3d8 COMMAND test_runner --suite fpu_d3d8)
add_test(NAME aetherwin_d3d8_3d_input COMMAND test_runner --suite d3d8_3d_input)
add_test(NAME aetherwin_d3d8_frame_dump COMMAND test_runner --suite d3d8_frame_dump)
add_test(NAME aetherwin_d3d8_tex_audio COMMAND test_runner --suite d3d8_tex_audio)
add_test(NAME aetherwin_perf_opt COMMAND test_runner --suite perf_opt)
add_test(NAME aetherwin_th12_perf COMMAND test_runner --suite th12_perf)
add_test(NAME aetherwin_persistent_bb COMMAND test_runner --suite persistent_bb)
add_test(NAME aetherwin_gdi_text COMMAND test_runner --suite gdi_text)
