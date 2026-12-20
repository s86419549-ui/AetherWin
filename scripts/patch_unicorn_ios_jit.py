#!/usr/bin/env python3
"""Apply idempotent iOS TXM Split-W^X external JIT cache patches to Unicorn Engine v2.1.1."""

from __future__ import annotations

import pathlib
import sys


def read_text(path: pathlib.Path) -> str:
    return path.read_text(encoding="utf-8").replace("\r\n", "\n")


def write_text(path: pathlib.Path, content: str) -> None:
    path.write_text(content, encoding="utf-8", newline="\n")


def replace_once(content: str, old: str, new: str, label: str, already_marker: str | None = None) -> str:
    if already_marker and already_marker in content:
        return content
    count = content.count(old)
    if count != 1:
        raise RuntimeError(f"Expected 1 occurrence for {label}, found {count}")
    return content.replace(old, new, 1)


def patch_unicorn_h(root: pathlib.Path) -> None:
    path = root / "include" / "unicorn" / "unicorn.h"
    content = read_text(path)
    anchor = (
        "UNICORN_EXPORT\n"
        "uc_err uc_context_free(uc_context *context);\n\n"
        "#ifdef __cplusplus"
    )
    replacement = (
        "UNICORN_EXPORT\n"
        "uc_err uc_context_free(uc_context *context);\n\n"
        "/*\n"
        "  Configure an externally allocated Split-W^X JIT code cache (used on iOS TXM).\n"
        "  Pass NULL/0 to clear and fall back to default allocation.\n"
        "*/\n"
        "UNICORN_EXPORT\n"
        "void uc_ios_set_jit_pool(void *rx_base, void *rw_base, size_t size);\n\n"
        "UNICORN_EXPORT\n"
        "void uc_ios_get_jit_stats(uint64_t *used_bytes, uint64_t *total_bytes, uint64_t *flush_count);\n\n"
        "#ifdef __cplusplus"
    )
    updated = replace_once(content, anchor, replacement, "unicorn.h:uc_ios_set_jit_pool", "uc_ios_get_jit_stats")
    if updated != content:
        write_text(path, updated)


def patch_uc_c(root: pathlib.Path) -> None:
    path = root / "uc.c"
    content = read_text(path)

    anchor_vars = (
        "static void clear_deleted_hooks(uc_engine *uc);\n"
        "static uc_err uc_snapshot(uc_engine *uc);\n"
        "static uc_err uc_restore_latest_snapshot(uc_engine *uc);\n"
    )
    replacement_vars = (
        "static void clear_deleted_hooks(uc_engine *uc);\n"
        "static uc_err uc_snapshot(uc_engine *uc);\n"
        "static uc_err uc_restore_latest_snapshot(uc_engine *uc);\n\n"
        "void *uc_ios_jit_rx_base = NULL;\n"
        "void *uc_ios_jit_rw_base = NULL;\n"
        "size_t uc_ios_jit_pool_size = 0;\n"
        "ptrdiff_t uc_tcg_splitwx_diff = 0;\n"
        "volatile uint64_t uc_ios_jit_used_bytes = 0;\n"
        "volatile uint64_t uc_ios_jit_flush_count = 0;\n\n"
        "UNICORN_EXPORT\n"
        "void uc_ios_set_jit_pool(void *rx_base, void *rw_base, size_t size)\n"
        "{\n"
        "    if (rx_base != NULL && rw_base != NULL && size > 0) {\n"
        "        uc_ios_jit_rx_base = rx_base;\n"
        "        uc_ios_jit_rw_base = rw_base;\n"
        "        uc_ios_jit_pool_size = size;\n"
        "        uc_tcg_splitwx_diff = (intptr_t)rw_base - (intptr_t)rx_base;\n"
        "        uc_ios_jit_used_bytes = 0;\n"
        "        uc_ios_jit_flush_count = 0;\n"
        "    } else {\n"
        "        uc_ios_jit_rx_base = NULL;\n"
        "        uc_ios_jit_rw_base = NULL;\n"
        "        uc_ios_jit_pool_size = 0;\n"
        "        uc_tcg_splitwx_diff = 0;\n"
        "        uc_ios_jit_used_bytes = 0;\n"
        "        uc_ios_jit_flush_count = 0;\n"
        "    }\n"
        "}\n\n"
        "UNICORN_EXPORT\n"
        "void uc_ios_get_jit_stats(uint64_t *used_bytes, uint64_t *total_bytes, uint64_t *flush_count)\n"
        "{\n"
        "    if (used_bytes) *used_bytes = __atomic_load_n(&uc_ios_jit_used_bytes, __ATOMIC_RELAXED);\n"
        "    if (total_bytes) *total_bytes = (uint64_t)uc_ios_jit_pool_size;\n"
        "    if (flush_count) *flush_count = __atomic_load_n(&uc_ios_jit_flush_count, __ATOMIC_RELAXED);\n"
        "}\n"
    )
    content = replace_once(content, anchor_vars, replacement_vars, "uc.c:splitwx_globals", "uc_ios_get_jit_stats")

    anchor_save = (
        "static void save_jit_state(uc_engine *uc)\n"
        "{\n"
        "    if (!uc->nested) {\n"
    )
    replacement_save = (
        "static void save_jit_state(uc_engine *uc)\n"
        "{\n"
        "    if (uc_tcg_splitwx_diff != 0) {\n"
        "        return;\n"
        "    }\n"
        "    if (!uc->nested) {\n"
    )
    content = replace_once(
        content,
        anchor_save,
        replacement_save,
        "uc.c:save_jit_state",
        "static void save_jit_state(uc_engine *uc)\n{\n    if (uc_tcg_splitwx_diff != 0)",
    )

    anchor_restore = (
        "static void restore_jit_state(uc_engine *uc)\n"
        "{\n"
        "    assert(uc->nested > 0);\n"
    )
    replacement_restore = (
        "static void restore_jit_state(uc_engine *uc)\n"
        "{\n"
        "    if (uc_tcg_splitwx_diff != 0) {\n"
        "        return;\n"
        "    }\n"
        "    assert(uc->nested > 0);\n"
    )
    content = replace_once(
        content,
        anchor_restore,
        replacement_restore,
        "uc.c:restore_jit_state",
        "static void restore_jit_state(uc_engine *uc)\n{\n    if (uc_tcg_splitwx_diff != 0)",
    )

    write_text(path, content)


def patch_tcg_h(root: pathlib.Path) -> None:
    path = root / "qemu" / "include" / "tcg" / "tcg.h"
    content = read_text(path)
    anchor = '#include "tcg/tcg-mo.h"\n#include "tcg-target.h"\n'
    replacement = (
        '#include "tcg/tcg-mo.h"\n\n'
        "#ifndef UC_TCG_SPLITWX_HELPERS_DEFINED\n"
        "#define UC_TCG_SPLITWX_HELPERS_DEFINED\n"
        "extern void *uc_ios_jit_rx_base;\n"
        "extern void *uc_ios_jit_rw_base;\n"
        "extern size_t uc_ios_jit_pool_size;\n"
        "extern ptrdiff_t uc_tcg_splitwx_diff;\n\n"
        "static inline void *tcg_splitwx_to_rx(void *rw)\n"
        "{\n"
        "    return rw ? (void *)((uintptr_t)rw - (uintptr_t)uc_tcg_splitwx_diff) : NULL;\n"
        "}\n\n"
        "static inline void *tcg_splitwx_to_rw(const void *rx)\n"
        "{\n"
        "    return rx ? (void *)((uintptr_t)rx + (uintptr_t)uc_tcg_splitwx_diff) : NULL;\n"
        "}\n"
        "#endif\n\n"
        '#include "tcg-target.h"\n'
    )
    updated = replace_once(content, anchor, replacement, "tcg.h:splitwx_helpers", "UC_TCG_SPLITWX_HELPERS_DEFINED")
    if updated != content:
        write_text(path, updated)


def patch_aarch64_tcg_target_h(root: pathlib.Path) -> None:
    path = root / "qemu" / "tcg" / "aarch64" / "tcg-target.h"
    content = read_text(path)

    anchor_defs = (
        "#if defined(__APPLE__)\n"
        "#include <libkern/OSCacheControl.h>\n"
        "#endif\n"
    )
    replacement_defs = (
        "#include <stddef.h>\n"
        "#include <stdint.h>\n\n"
        "#if defined(__APPLE__)\n"
        "#include <libkern/OSCacheControl.h>\n"
        "#endif\n\n"
        "#ifndef UC_TCG_SPLITWX_HELPERS_DEFINED\n"
        "#define UC_TCG_SPLITWX_HELPERS_DEFINED\n"
        "extern void *uc_ios_jit_rx_base;\n"
        "extern void *uc_ios_jit_rw_base;\n"
        "extern size_t uc_ios_jit_pool_size;\n"
        "extern ptrdiff_t uc_tcg_splitwx_diff;\n\n"
        "static inline void *tcg_splitwx_to_rx(void *rw)\n"
        "{\n"
        "    return rw ? (void *)((uintptr_t)rw - (uintptr_t)uc_tcg_splitwx_diff) : NULL;\n"
        "}\n\n"
        "static inline void *tcg_splitwx_to_rw(const void *rx)\n"
        "{\n"
        "    return rx ? (void *)((uintptr_t)rx + (uintptr_t)uc_tcg_splitwx_diff) : NULL;\n"
        "}\n"
        "#endif\n"
    )
    content = replace_once(
        content,
        anchor_defs,
        replacement_defs,
        "aarch64/tcg-target.h:splitwx_helpers",
        "UC_TCG_SPLITWX_HELPERS_DEFINED",
    )

    anchor_flush = (
        "static inline void flush_icache_range(uintptr_t start, uintptr_t stop)\n"
        "{\n"
        "#if defined(__APPLE__)\n"
        "    /* \n"
        "     * On Intel-based Mac computers, this function does nothing.\n"
        "     * Source: https://developer.apple.com/documentation/apple_silicon/porting_just-in-time_compilers_to_apple_silicon?language=objc\n"
        "     */\n"
        "    sys_icache_invalidate((char *)start, stop - start);\n"
        "#else\n"
        "    __builtin___clear_cache((char *)start, (char *)stop);\n"
        "#endif\n"
        "}\n"
    )
    replacement_flush = (
        "static inline void flush_icache_range(uintptr_t start, uintptr_t stop)\n"
        "{\n"
        "#if defined(__APPLE__)\n"
        "    if (stop > start) {\n"
        "        size_t len = stop - start;\n"
        "        if (uc_tcg_splitwx_diff != 0) {\n"
        "            sys_dcache_flush(tcg_splitwx_to_rw((const void *)start), len);\n"
        "            __asm__ __volatile__(\"dsb ish\" ::: \"memory\");\n"
        "        }\n"
        "        sys_icache_invalidate((char *)start, len);\n"
        "    }\n"
        "#else\n"
        "    __builtin___clear_cache((char *)start, (char *)stop);\n"
        "#endif\n"
        "}\n"
    )
    content = replace_once(
        content,
        anchor_flush,
        replacement_flush,
        "aarch64/tcg-target.h:flush_icache_range",
        "sys_dcache_flush(tcg_splitwx_to_rw",
    )

    write_text(path, content)


def patch_translate_all_c(root: pathlib.Path) -> None:
    path = root / "qemu" / "accel" / "tcg" / "translate-all.c"
    content = read_text(path)

    anchor_inc = '#include "uc_priv.h"\n'
    replacement_inc = (
        '#include "uc_priv.h"\n'
        "#if defined(__APPLE__)\n"
        "#include <TargetConditionals.h>\n"
        "#endif\n"
        "extern volatile uint64_t uc_ios_jit_used_bytes;\n"
        "extern volatile uint64_t uc_ios_jit_flush_count;\n"
    )
    content = replace_once(
        content,
        anchor_inc,
        replacement_inc,
        "translate-all.c:TargetConditionals",
        "extern volatile uint64_t uc_ios_jit_used_bytes;",
    )

    anchor_restore_p = "    uint8_t *p = (uint8_t *)tb->tc.ptr + tb->tc.size;\n"
    replacement_restore_p = "    uint8_t *p = (uint8_t *)tcg_splitwx_to_rw(tb->tc.ptr) + tb->tc.size;\n"
    content = replace_once(
        content,
        anchor_restore_p,
        replacement_restore_p,
        "translate-all.c:cpu_restore_state_from_tb",
        "tcg_splitwx_to_rw(tb->tc.ptr)",
    )

    anchor_restore_chk = "    check_offset = host_pc - (uintptr_t) uc->tcg_ctx->code_gen_buffer;\n"
    replacement_restore_chk = (
        "    check_offset = host_pc - (uintptr_t) tcg_splitwx_to_rx(uc->tcg_ctx->code_gen_buffer);\n"
    )
    content = replace_once(
        content,
        anchor_restore_chk,
        replacement_restore_chk,
        "translate-all.c:cpu_restore_state",
        "tcg_splitwx_to_rx(uc->tcg_ctx->code_gen_buffer)",
    )

    anchor_free = (
        "#else\n"
        "void free_code_gen_buffer(struct uc_struct *uc)\n"
        "{\n"
        "    TCGContext *tcg_ctx = uc->tcg_ctx;\n"
        "    if (tcg_ctx->initial_buffer) {\n"
        "        if (munmap(tcg_ctx->initial_buffer, tcg_ctx->initial_buffer_size)) {\n"
        '            perror("fail code_gen_buffer");\n'
        "        }\n"
        "    }\n"
        "}\n\n"
        "static inline void *alloc_code_gen_buffer(struct uc_struct *uc)\n"
        "{\n"
        "    TCGContext *tcg_ctx = uc->tcg_ctx;\n"
        "    int prot = PROT_WRITE | PROT_READ | PROT_EXEC;\n"
    )
    replacement_free = (
        "#else\n"
        "void free_code_gen_buffer(struct uc_struct *uc)\n"
        "{\n"
        "    TCGContext *tcg_ctx = uc->tcg_ctx;\n"
        "    if (tcg_ctx->initial_buffer) {\n"
        "#if defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS\n"
        "        if (uc_ios_jit_rw_base != NULL && tcg_ctx->initial_buffer == uc_ios_jit_rw_base) {\n"
        "            return;\n"
        "        }\n"
        "#endif\n"
        "        if (munmap(tcg_ctx->initial_buffer, tcg_ctx->initial_buffer_size)) {\n"
        '            perror("fail code_gen_buffer");\n'
        "        }\n"
        "    }\n"
        "}\n\n"
        "static inline void *alloc_code_gen_buffer(struct uc_struct *uc)\n"
        "{\n"
        "    TCGContext *tcg_ctx = uc->tcg_ctx;\n"
        "#if defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS\n"
        "    if (uc_ios_jit_rx_base != NULL && uc_ios_jit_rw_base != NULL && uc_ios_jit_pool_size > 0) {\n"
        "        tcg_ctx->code_gen_buffer_size = uc_ios_jit_pool_size;\n"
        "        return uc_ios_jit_rw_base;\n"
        "    }\n"
        "#endif\n"
        "    int prot = PROT_WRITE | PROT_READ | PROT_EXEC;\n"
    )
    content = replace_once(
        content,
        anchor_free,
        replacement_free,
        "translate-all.c:alloc_free_code_gen_buffer",
        "uc_ios_jit_pool_size",
    )

    anchor_tb_ptr = "    gen_code_buf = tcg_ctx->code_gen_ptr;\n    tb->tc.ptr = gen_code_buf;\n"
    replacement_tb_ptr = (
        "    gen_code_buf = tcg_ctx->code_gen_ptr;\n"
        "    tb->tc.ptr = tcg_splitwx_to_rx(gen_code_buf);\n"
        "    if (tcg_ctx->code_gen_buffer && tcg_ctx->code_gen_ptr >= tcg_ctx->code_gen_buffer) {\n"
        "        uint64_t used = (uint64_t)((uintptr_t)tcg_ctx->code_gen_ptr - (uintptr_t)tcg_ctx->code_gen_buffer);\n"
        "        __atomic_store_n(&uc_ios_jit_used_bytes, used, __ATOMIC_RELAXED);\n"
        "    }\n"
    )
    content = replace_once(
        content,
        anchor_tb_ptr,
        replacement_tb_ptr,
        "translate-all.c:tb_tc_ptr",
        "__atomic_store_n(&uc_ios_jit_used_bytes",
    )

    anchor_flush = "    cpu->uc->tcg_ctx->tb_ctx.tb_flush_count = cpu->uc->tcg_ctx->tb_ctx.tb_flush_count + 1;\n"
    replacement_flush = (
        "    cpu->uc->tcg_ctx->tb_ctx.tb_flush_count = cpu->uc->tcg_ctx->tb_ctx.tb_flush_count + 1;\n"
        "    __atomic_fetch_add(&uc_ios_jit_flush_count, 1, __ATOMIC_RELAXED);\n"
        "    __atomic_store_n(&uc_ios_jit_used_bytes, 0, __ATOMIC_RELAXED);\n"
    )
    content = replace_once(
        content,
        anchor_flush,
        replacement_flush,
        "translate-all.c:tb_flush_stats",
        "__atomic_fetch_add(&uc_ios_jit_flush_count",
    )

    anchor_exec_change = (
        "static void tb_exec_change(struct uc_struct *uc, bool executable)\n"
        "{\n"
        "    assert(uc->current_executable == thread_executable());\n"
    )
    replacement_exec_change = (
        "static void tb_exec_change(struct uc_struct *uc, bool executable)\n"
        "{\n"
        "    if (uc_tcg_splitwx_diff != 0) {\n"
        "        return;\n"
        "    }\n"
        "    assert(uc->current_executable == thread_executable());\n"
    )
    content = replace_once(
        content,
        anchor_exec_change,
        replacement_exec_change,
        "translate-all.c:tb_exec_change",
        "static void tb_exec_change(struct uc_struct *uc, bool executable)\n{\n    if (uc_tcg_splitwx_diff != 0)",
    )

    write_text(path, content)


def patch_tcg_c(root: pathlib.Path) -> None:
    path = root / "qemu" / "tcg" / "tcg.c"
    content = read_text(path)

    anchor_guard = "        (void)qemu_mprotect_none(end, page_size);\n"
    replacement_guard = (
        "        if (uc_tcg_splitwx_diff == 0) {\n"
        "            (void)qemu_mprotect_none(end, page_size);\n"
        "        }\n"
    )
    content = replace_once(
        content,
        anchor_guard,
        replacement_guard,
        "tcg.c:tcg_region_init_guard",
        "if (uc_tcg_splitwx_diff == 0) {\n            (void)qemu_mprotect_none",
    )

    anchor_prologue = (
        "    s->data_gen_ptr = NULL;\n"
        "    s->code_gen_prologue = buf0;\n"
    )
    replacement_prologue = (
        "    s->data_gen_ptr = NULL;\n"
        "    s->code_gen_prologue = tcg_splitwx_to_rx(buf0);\n"
    )
    content = replace_once(
        content,
        anchor_prologue,
        replacement_prologue,
        "tcg.c:code_gen_prologue",
        "s->code_gen_prologue = tcg_splitwx_to_rx(buf0);",
    )

    anchor_prologue_flush = (
        "    buf1 = s->code_ptr;\n"
        "    flush_icache_range((uintptr_t)buf0, (uintptr_t)buf1);\n"
    )
    replacement_prologue_flush = (
        "    buf1 = s->code_ptr;\n"
        "    flush_icache_range((uintptr_t)tcg_splitwx_to_rx(buf0), (uintptr_t)tcg_splitwx_to_rx(buf1));\n"
    )
    content = replace_once(
        content,
        anchor_prologue_flush,
        replacement_prologue_flush,
        "tcg.c:prologue_flush",
        "flush_icache_range((uintptr_t)tcg_splitwx_to_rx(buf0)",
    )

    anchor_gen_start = (
        "    s->code_buf = tb->tc.ptr;\n"
        "    s->code_ptr = tb->tc.ptr;\n"
    )
    replacement_gen_start = (
        "    s->code_buf = tcg_splitwx_to_rw(tb->tc.ptr);\n"
        "    s->code_ptr = s->code_buf;\n"
    )
    content = replace_once(
        content,
        anchor_gen_start,
        replacement_gen_start,
        "tcg.c:gen_code_buf_rw",
        "s->code_buf = tcg_splitwx_to_rw(tb->tc.ptr);",
    )

    anchor_gen_flush = "    flush_icache_range((uintptr_t)s->code_buf, (uintptr_t)s->code_ptr);\n"
    replacement_gen_flush = (
        "    flush_icache_range((uintptr_t)tcg_splitwx_to_rx(s->code_buf), (uintptr_t)tcg_splitwx_to_rx(s->code_ptr));\n"
    )
    content = replace_once(
        content,
        anchor_gen_flush,
        replacement_gen_flush,
        "tcg.c:gen_code_flush",
        "flush_icache_range((uintptr_t)tcg_splitwx_to_rx(s->code_buf)",
    )

    write_text(path, content)


def patch_aarch64_tcg_target_inc_c(root: pathlib.Path) -> None:
    path = root / "qemu" / "tcg" / "aarch64" / "tcg-target.inc.c"
    content = read_text(path)

    anchor_movi = (
        "    if (type == TCG_TYPE_I64) {\n"
        "        tcg_target_long disp = value - (intptr_t)s->code_ptr;\n"
        "        if (disp == sextract64(disp, 0, 21)) {\n"
        "            tcg_out_insn(s, 3406, ADR, rd, disp);\n"
        "            return;\n"
        "        }\n"
        "        disp = (value >> 12) - ((intptr_t)s->code_ptr >> 12);\n"
    )
    replacement_movi = (
        "    if (type == TCG_TYPE_I64) {\n"
        "        intptr_t rx_pc = (intptr_t)tcg_splitwx_to_rx(s->code_ptr);\n"
        "        tcg_target_long disp = value - rx_pc;\n"
        "        if (disp == sextract64(disp, 0, 21)) {\n"
        "            tcg_out_insn(s, 3406, ADR, rd, disp);\n"
        "            return;\n"
        "        }\n"
        "        disp = (value >> 12) - (rx_pc >> 12);\n"
    )
    content = replace_once(
        content,
        anchor_movi,
        replacement_movi,
        "aarch64/tcg-target.inc.c:tcg_out_movi",
        "intptr_t rx_pc = (intptr_t)tcg_splitwx_to_rx(s->code_ptr);",
    )

    anchor_goto_call = (
        "static inline void tcg_out_goto_long(TCGContext *s, tcg_insn_unit *target)\n"
        "{\n"
        "    ptrdiff_t offset = target - s->code_ptr;\n"
        "    if (offset == sextract64(offset, 0, 26)) {\n"
        "        tcg_out_insn(s, 3206, BL, offset);\n"
        "    } else {\n"
        "        tcg_out_movi(s, TCG_TYPE_I64, TCG_REG_TMP, (intptr_t)target);\n"
        "        tcg_out_insn(s, 3207, BR, TCG_REG_TMP);\n"
        "    }\n"
        "}\n\n"
        "static inline void tcg_out_callr(TCGContext *s, TCGReg reg)\n"
        "{\n"
        "    tcg_out_insn(s, 3207, BLR, reg);\n"
        "}\n\n"
        "static inline void tcg_out_call(TCGContext *s, tcg_insn_unit *target)\n"
        "{\n"
        "    ptrdiff_t offset = target - s->code_ptr;\n"
    )
    replacement_goto_call = (
        "static inline void tcg_out_goto_long(TCGContext *s, tcg_insn_unit *target)\n"
        "{\n"
        "    ptrdiff_t offset = target - (tcg_insn_unit *)tcg_splitwx_to_rx(s->code_ptr);\n"
        "    if (offset == sextract64(offset, 0, 26)) {\n"
        "        tcg_out_insn(s, 3206, BL, offset);\n"
        "    } else {\n"
        "        tcg_out_movi(s, TCG_TYPE_I64, TCG_REG_TMP, (intptr_t)target);\n"
        "        tcg_out_insn(s, 3207, BR, TCG_REG_TMP);\n"
        "    }\n"
        "}\n\n"
        "static inline void tcg_out_callr(TCGContext *s, TCGReg reg)\n"
        "{\n"
        "    tcg_out_insn(s, 3207, BLR, reg);\n"
        "}\n\n"
        "static inline void tcg_out_call(TCGContext *s, tcg_insn_unit *target)\n"
        "{\n"
        "    ptrdiff_t offset = target - (tcg_insn_unit *)tcg_splitwx_to_rx(s->code_ptr);\n"
    )
    content = replace_once(
        content,
        anchor_goto_call,
        replacement_goto_call,
        "aarch64/tcg-target.inc.c:goto_long_and_call",
        "target - (tcg_insn_unit *)tcg_splitwx_to_rx(s->code_ptr)",
    )

    anchor_jmp_set = (
        "    pair = (uint64_t)i2 << 32 | i1;\n"
        "    atomic_set((uint64_t *)jmp_addr, pair);\n"
        "    flush_icache_range(jmp_addr, jmp_addr + 8);\n"
    )
    replacement_jmp_set = (
        "    pair = (uint64_t)i2 << 32 | i1;\n"
        "    atomic_set((uint64_t *)tcg_splitwx_to_rw((const void *)jmp_addr), pair);\n"
        "    flush_icache_range(jmp_addr, jmp_addr + 8);\n"
    )
    content = replace_once(
        content,
        anchor_jmp_set,
        replacement_jmp_set,
        "aarch64/tcg-target.inc.c:tb_target_set_jmp_target",
        "tcg_splitwx_to_rw((const void *)jmp_addr)",
    )

    anchor_epilogue = (
        "    s->code_gen_epilogue = s->code_ptr;\n"
        "    tcg_out_movi(s, TCG_TYPE_REG, TCG_REG_X0, 0);\n\n"
        "    /* TB epilogue */\n"
        "    tb_ret_addr = s->code_ptr;\n"
    )
    replacement_epilogue = (
        "    s->code_gen_epilogue = tcg_splitwx_to_rx(s->code_ptr);\n"
        "    tcg_out_movi(s, TCG_TYPE_REG, TCG_REG_X0, 0);\n\n"
        "    /* TB epilogue */\n"
        "    tb_ret_addr = (tcg_insn_unit *)tcg_splitwx_to_rx(s->code_ptr);\n"
    )
    content = replace_once(
        content,
        anchor_epilogue,
        replacement_epilogue,
        "aarch64/tcg-target.inc.c:epilogue_and_ret",
        "s->code_gen_epilogue = tcg_splitwx_to_rx(s->code_ptr);",
    )

    write_text(path, content)


def main() -> int:
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <unicorn_source_dir>", file=sys.stderr)
        return 2

    root = pathlib.Path(sys.argv[1]).resolve()
    if not (root / "CMakeLists.txt").is_file() or not (root / "uc.c").is_file():
        print(f"Error: invalid Unicorn source directory: {root}", file=sys.stderr)
        return 1

    patch_unicorn_h(root)
    patch_uc_c(root)
    patch_tcg_h(root)
    patch_aarch64_tcg_target_h(root)
    patch_translate_all_c(root)
    patch_tcg_c(root)
    patch_aarch64_tcg_target_inc_c(root)
    print(f"Successfully applied iOS TXM Split-W^X JIT patch to {root}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
