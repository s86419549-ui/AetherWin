#include "aetherwin/cpu_engine.hpp"

#include <unicorn/unicorn.h>

#include <cstdio>
#include <cstring>
#include <sstream>

namespace aetherwin {

namespace {

uint64_t MakeGdtEntry(uint32_t base, uint32_t limit, uint8_t access, uint8_t flags_hi) {
    uint64_t desc = 0;
    desc |= (limit & 0xFFFFULL);
    desc |= (static_cast<uint64_t>(base & 0xFFFFU) << 16);
    desc |= (static_cast<uint64_t>((base >> 16) & 0xFFU) << 32);
    desc |= (static_cast<uint64_t>(access) << 40);
    desc |= (static_cast<uint64_t>((limit >> 16) & 0x0FU) << 48);
    desc |= (static_cast<uint64_t>(flags_hi & 0xF0U) << 48);
    desc |= (static_cast<uint64_t>((base >> 24) & 0xFFU) << 56);
    return desc;
}

}  // namespace

CpuContextSnapshot::~CpuContextSnapshot() {
    if (ctx) {
        uc_context_free(ctx);
        ctx = nullptr;
    }
}

CpuContextSnapshot::CpuContextSnapshot(CpuContextSnapshot&& other) noexcept : ctx(other.ctx) {
    other.ctx = nullptr;
}

CpuContextSnapshot& CpuContextSnapshot::operator=(CpuContextSnapshot&& other) noexcept {
    if (this != &other) {
        if (ctx) {
            uc_context_free(ctx);
        }
        ctx = other.ctx;
        other.ctx = nullptr;
    }
    return *this;
}

CpuEngine::~CpuEngine() {
    Shutdown();
}

void CpuEngine::Log(LogLevel level, const std::string& msg) const {
    if (logger_) {
        logger_(level, msg);
    }
}

bool CpuEngine::Initialize(Arch arch, MemoryManager& memory, LogCallback logger) {
    Shutdown();
    arch_ = arch;
    mem_ = &memory;
    logger_ = std::move(logger);
    faulted_ = false;
    stop_requested_ = false;
    pending_stub_id_.reset();
    recent_hle_head_ = 0;
    recent_hle_count_ = 0;
    hle_call_count_ = 0;

    uc_mode mode = (arch == Arch::X86_64) ? UC_MODE_64 : UC_MODE_32;
    uc_err err = uc_open(UC_ARCH_X86, mode, &uc_);
    if (err != UC_ERR_OK) {
        Log(LogLevel::Error, std::string("uc_open failed: ") + uc_strerror(err));
        uc_ = nullptr;
        return false;
    }

    mem_->Initialize(uc_, arch_);

    uc_hook h_read = 0, h_write = 0, h_fetch = 0, h_insn = 0;
    if (uc_hook_add(uc_, &h_read, UC_HOOK_MEM_READ_UNMAPPED, reinterpret_cast<void*>(&CpuEngine::OnUnmappedMem), this, 1, 0) == UC_ERR_OK) {
        hook_handles_.push_back(h_read);
    }
    if (uc_hook_add(uc_, &h_write, UC_HOOK_MEM_WRITE_UNMAPPED, reinterpret_cast<void*>(&CpuEngine::OnUnmappedMem), this, 1, 0) == UC_ERR_OK) {
        hook_handles_.push_back(h_write);
    }
    if (uc_hook_add(uc_, &h_fetch, UC_HOOK_MEM_FETCH_UNMAPPED, reinterpret_cast<void*>(&CpuEngine::OnUnmappedMem), this, 1, 0) == UC_ERR_OK) {
        hook_handles_.push_back(h_fetch);
    }
    if (uc_hook_add(uc_, &h_insn, UC_HOOK_INSN_INVALID, reinterpret_cast<void*>(&CpuEngine::OnInvalidInsn), this, 1, 0) == UC_ERR_OK) {
        hook_handles_.push_back(h_insn);
    }

    EnableSse();
    return true;
}

void CpuEngine::Shutdown() {
    if (uc_) {
        for (size_t h : hook_handles_) {
            uc_hook_del(uc_, static_cast<uc_hook>(h));
        }
        hook_handles_.clear();
        uc_close(uc_);
        uc_ = nullptr;
    }
    if (mem_) {
        mem_->Reset();
    }
}

bool CpuEngine::EnableSse() {
    if (!uc_) {
        return false;
    }
    uint64_t cr0 = 0;
    uc_reg_read(uc_, UC_X86_REG_CR0, &cr0);
    cr0 |= 0x00000023ULL;   // PE | MP | NE
    cr0 &= ~0x0000000CULL;  // clear EM | TS
    uc_reg_write(uc_, UC_X86_REG_CR0, &cr0);

    uint64_t cr4 = 0;
    uc_reg_read(uc_, UC_X86_REG_CR4, &cr4);
    cr4 |= 0x00000600ULL;  // OSFXSR | OSXMMEXCPT
    uc_reg_write(uc_, UC_X86_REG_CR4, &cr4);

    uint32_t mxcsr = 0x1F80;
    uc_reg_write(uc_, UC_X86_REG_MXCSR, &mxcsr);
    ResetFpuState(0x027F);
    return true;
}

bool CpuEngine::SetupEnvironment(uint64_t image_base, uint64_t stub_base, uint64_t stub_size, uint64_t return_sentinel) {
    if (!uc_ || !mem_) {
        return false;
    }
    stub_base_ = stub_base;
    stub_size_ = stub_size;
    return_sentinel_ = return_sentinel;

    // 1. Map stack
    if (arch_ == Arch::X86_32) {
        if (!mem_->Map(layout32::kStackBase, layout32::kStackSize, UC_PROT_READ | UC_PROT_WRITE)) {
            return false;
        }
        mem_->ZeroFill(layout32::kStackBase, static_cast<size_t>(layout32::kStackSize));
        SetSP(layout32::kStackInitialEsp);
        mem_->WriteU32(layout32::kStackInitialEsp, static_cast<uint32_t>(return_sentinel_));
    } else {
        if (!mem_->Map(layout64::kStackBase, layout64::kStackSize, UC_PROT_READ | UC_PROT_WRITE)) {
            return false;
        }
        mem_->ZeroFill(layout64::kStackBase, static_cast<size_t>(layout64::kStackSize));
        SetSP(layout64::kStackInitialRsp);
        mem_->WriteU64(layout64::kStackInitialRsp, return_sentinel_);
    }

    // 2. Map COM region
    if (arch_ == Arch::X86_32) {
        if (!mem_->Map(layout32::kComBase, layout32::kComSize, UC_PROT_READ | UC_PROT_WRITE)) {
            return false;
        }
    } else {
        if (!mem_->Map(layout64::kComBase, layout64::kComSize, UC_PROT_READ | UC_PROT_WRITE)) {
            return false;
        }
    }

    // 3. Map HLE Trampoline region and fill with NOP (0x90)
    if (!mem_->Map(stub_base_, stub_size_, UC_PROT_READ | UC_PROT_EXEC)) {
        return false;
    }
    {
        std::vector<uint8_t> nops(static_cast<size_t>(stub_size_), 0x90);
        mem_->WriteBytes(stub_base_, nops.data(), nops.size());
    }

    // 4. Map Return Sentinel region and place HLT (0xF4)
    if (!mem_->Map(return_sentinel_, kPageSize, UC_PROT_READ | UC_PROT_EXEC)) {
        return false;
    }
    mem_->WriteU8(return_sentinel_, 0xF4);

    // 5. Register trampoline hook scoped strictly to [stub_base_, stub_base_ + stub_size_ - 1]
    uc_hook h_stub = 0;
    uc_err err = uc_hook_add(uc_, &h_stub, UC_HOOK_CODE,
                             reinterpret_cast<void*>(&CpuEngine::OnTrampolineCode),
                             this, stub_base_, stub_base_ + stub_size_ - 1);
    if (err != UC_ERR_OK) {
        Log(LogLevel::Error, std::string("Failed to add trampoline hook: ") + uc_strerror(err));
        return false;
    }
    hook_handles_.push_back(h_stub);

    // 6. Initialize TEB / PEB
    bool ok = (arch_ == Arch::X86_32) ? InitTebPeb32() : InitTebPeb64();
    if (!ok) {
        return false;
    }

    // Store image_base in PEB+0x08 (32bit) / PEB+0x10 (64bit)
    if (arch_ == Arch::X86_32) {
        mem_->WriteU32(layout32::kPebAddr + 0x08, static_cast<uint32_t>(image_base));
    } else {
        mem_->WriteU64(layout64::kPebAddr + 0x10, image_base);
    }

    return true;
}

bool CpuEngine::InitTebPeb32() {
    if (!mem_->Map(layout32::kTebPebBase, layout32::kTebPebSize, UC_PROT_READ | UC_PROT_WRITE)) {
        return false;
    }
    mem_->ZeroFill(layout32::kTebPebBase, static_cast<size_t>(layout32::kTebPebSize));

    // Populate TEB32 fields
    const uint64_t teb = layout32::kTebAddr;
    const uint64_t peb = layout32::kPebAddr;
    mem_->WriteU32(teb + 0x00, 0xFFFFFFFFU);  // SEH chain end
    mem_->WriteU32(teb + 0x04, static_cast<uint32_t>(layout32::kStackInitialEsp));
    mem_->WriteU32(teb + 0x08, static_cast<uint32_t>(layout32::kStackLimit));
    mem_->WriteU32(teb + 0x18, static_cast<uint32_t>(teb));  // Self
    mem_->WriteU32(teb + 0x20, 1000U);                       // PID
    mem_->WriteU32(teb + 0x24, 1001U);                       // TID
    mem_->WriteU32(teb + 0x30, static_cast<uint32_t>(peb));  // PEB

    // PEB32 minimum fields (OSVersion + BeingDebugged=0)
    mem_->WriteU32(peb + 0xA4, 10);    // OSMajorVersion
    mem_->WriteU32(peb + 0xA8, 0);     // OSMinorVersion
    mem_->WriteU16(peb + 0xAC, 19045); // OSBuildNumber
    mem_->WriteU32(peb + 0xB0, 2);     // OSPlatformId

    // Build GDT at layout32::kGdtAddr
    uint64_t gdt[8] = {};
    gdt[0] = 0;
    gdt[1] = MakeGdtEntry(0x00000000U, 0xFFFFFU, 0x9A, 0xC0);  // 0x08: 32bit CS
    gdt[2] = MakeGdtEntry(0x00000000U, 0xFFFFFU, 0x92, 0xC0);  // 0x10: 32bit DS/ES/SS
    gdt[5] = MakeGdtEntry(static_cast<uint32_t>(teb), 0x0FFFFU, 0x92, 0x40);  // 0x28: FS (TEB)
    mem_->WriteBytes(layout32::kGdtAddr, gdt, sizeof(gdt));

    uc_x86_mmr gdtr{};
    gdtr.base = layout32::kGdtAddr;
    gdtr.limit = sizeof(gdt) - 1;
    uc_err err = uc_reg_write(uc_, UC_X86_REG_GDTR, &gdtr);
    if (err != UC_ERR_OK) {
        Log(LogLevel::Error, std::string("Failed to write GDTR: ") + uc_strerror(err));
        return false;
    }

    uint16_t cs = 0x08;
    uint16_t ds = 0x10;
    uint16_t fs = 0x28;
    uc_reg_write(uc_, UC_X86_REG_CS, &cs);
    uc_reg_write(uc_, UC_X86_REG_DS, &ds);
    uc_reg_write(uc_, UC_X86_REG_ES, &ds);
    uc_reg_write(uc_, UC_X86_REG_SS, &ds);
    uc_reg_write(uc_, UC_X86_REG_FS, &fs);
    return true;
}

bool CpuEngine::InitTebPeb64() {
    if (!mem_->Map(layout64::kTebPebBase, layout64::kTebPebSize, UC_PROT_READ | UC_PROT_WRITE)) {
        return false;
    }
    mem_->ZeroFill(layout64::kTebPebBase, static_cast<size_t>(layout64::kTebPebSize));

    const uint64_t teb = layout64::kTebAddr;
    const uint64_t peb = layout64::kPebAddr;
    mem_->WriteU64(teb + 0x08, layout64::kStackTop);
    mem_->WriteU64(teb + 0x10, layout64::kStackLimit);
    mem_->WriteU64(teb + 0x30, teb);
    mem_->WriteU32(teb + 0x40, 1000U);  // PID
    mem_->WriteU32(teb + 0x48, 1001U);  // TID
    mem_->WriteU64(teb + 0x60, peb);

    mem_->WriteU32(peb + 0x118, 10);
    mem_->WriteU32(peb + 0x11C, 0);
    mem_->WriteU16(peb + 0x120, 19045);
    mem_->WriteU32(peb + 0x124, 2);

    uint64_t gs_base = teb;
    uc_err err = uc_reg_write(uc_, UC_X86_REG_GS_BASE, &gs_base);
    if (err != UC_ERR_OK) {
        Log(LogLevel::Error, std::string("Failed to write GS_BASE: ") + uc_strerror(err));
        return false;
    }
    return true;
}

RunStopReason CpuEngine::RunUntil(uint64_t start_ip, uint64_t until_ip, size_t max_insns) {
    if (!uc_) {
        return RunStopReason::Fault;
    }
    pending_stub_id_.reset();
    faulted_ = false;
    stop_requested_ = false;
    if (max_insns > 0) {
        ++count_hook_runs_;
    }

    uc_err err = uc_emu_start(uc_, start_ip, until_ip, 0, max_insns);
    if (pending_stub_id_.has_value()) {
        return RunStopReason::StubCall;
    }
    if (faulted_) {
        return RunStopReason::Fault;
    }
    if (err != UC_ERR_OK) {
        last_fault_report_ = BuildCrashReport(std::string("uc_emu_start error: ") + uc_strerror(err));
        Log(LogLevel::Error, last_fault_report_);
        return RunStopReason::Fault;
    }
    if (stop_requested_) {
        return RunStopReason::Stopped;
    }
    if (max_insns > 0 && GetIP() != until_ip) {
        return RunStopReason::SliceLimit;
    }
    return RunStopReason::ReachedUntil;
}

void CpuEngine::RequestStop() {
    stop_requested_ = true;
    if (uc_) {
        uc_emu_stop(uc_);
    }
}

uint64_t CpuEngine::GetIP() const {
    return GetReg(arch_ == Arch::X86_64 ? UC_X86_REG_RIP : UC_X86_REG_EIP);
}

void CpuEngine::SetIP(uint64_t ip) {
    SetReg(arch_ == Arch::X86_64 ? UC_X86_REG_RIP : UC_X86_REG_EIP, ip);
}

uint64_t CpuEngine::GetSP() const {
    return GetReg(arch_ == Arch::X86_64 ? UC_X86_REG_RSP : UC_X86_REG_ESP);
}

void CpuEngine::SetSP(uint64_t sp) {
    SetReg(arch_ == Arch::X86_64 ? UC_X86_REG_RSP : UC_X86_REG_ESP, sp);
}

uint64_t CpuEngine::GetReg(int uc_reg) const {
    uint64_t val = 0;
    if (uc_) {
        uc_reg_read(uc_, uc_reg, &val);
    }
    return val;
}

void CpuEngine::SetReg(int uc_reg, uint64_t val) {
    if (uc_) {
        uc_reg_write(uc_, uc_reg, &val);
    }
}

double CpuEngine::GetXmmF64(int index) const {
    uint8_t buf[16] = {};
    if (uc_ && index >= 0 && index < 16) {
        uc_reg_read(uc_, UC_X86_REG_XMM0 + index, buf);
    }
    double v = 0.0;
    std::memcpy(&v, buf, sizeof(v));
    return v;
}

float CpuEngine::GetXmmF32(int index) const {
    uint8_t buf[16] = {};
    if (uc_ && index >= 0 && index < 16) {
        uc_reg_read(uc_, UC_X86_REG_XMM0 + index, buf);
    }
    float v = 0.0f;
    std::memcpy(&v, buf, sizeof(v));
    return v;
}

void CpuEngine::SetXmmF64(int index, double val) {
    if (!uc_ || index < 0 || index >= 16) {
        return;
    }
    uint8_t buf[16] = {};
    std::memcpy(buf, &val, sizeof(val));
    uc_reg_write(uc_, UC_X86_REG_XMM0 + index, buf);
}

void CpuEngine::SetXmmF32(int index, float val) {
    if (!uc_ || index < 0 || index >= 16) {
        return;
    }
    uint8_t buf[16] = {};
    std::memcpy(buf, &val, sizeof(val));
    uc_reg_write(uc_, UC_X86_REG_XMM0 + index, buf);
}

void CpuEngine::SetSt0F64(double val) {
    if (!uc_) {
        return;
    }
    // Unicorn stores x87 ST0 as 80-bit extended float or double depending on reg read/write;
    // writing 80-bit extended precision bytes ensures standard x87 FPU interoperability.
    uint8_t fp80[10] = {};
    uint64_t bits = 0;
    std::memcpy(&bits, &val, sizeof(bits));
    if (val != 0.0) {
        uint64_t sign = (bits >> 63) & 1ULL;
        int64_t exp = static_cast<int64_t>((bits >> 52) & 0x7FFULL) - 1023 + 16383;
        uint64_t frac = (bits & 0xFFFFFFFFFFFFFULL) << 11;
        uint64_t mant = (1ULL << 63) | frac;
        std::memcpy(fp80, &mant, 8);
        uint16_t se = static_cast<uint16_t>((sign << 15) | (exp & 0x7FFF));
        std::memcpy(fp80 + 8, &se, 2);
    }
    uc_reg_write(uc_, UC_X86_REG_ST0, fp80);
}

void CpuEngine::ResetFpuState(uint16_t fcw) {
    if (!uc_) {
        return;
    }
    uint16_t fsw = 0x0000;
    uint16_t fptag = 0xFFFF;
    uint32_t mxcsr = 0x1F80;
    uc_reg_write(uc_, UC_X86_REG_FPCW, &fcw);
    uc_reg_write(uc_, UC_X86_REG_FPSW, &fsw);
    uc_reg_write(uc_, UC_X86_REG_FPTAG, &fptag);
    uc_reg_write(uc_, UC_X86_REG_MXCSR, &mxcsr);
}

uint16_t CpuEngine::GetFpuControlWord() const {
    uint16_t val = 0;
    if (uc_) {
        uc_reg_read(uc_, UC_X86_REG_FPCW, &val);
    }
    return val;
}

void CpuEngine::SetFpuControlWord(uint16_t fcw) {
    if (uc_) {
        uc_reg_write(uc_, UC_X86_REG_FPCW, &fcw);
    }
}

uint16_t CpuEngine::GetFpuStatusWord() const {
    uint16_t val = 0;
    if (uc_) {
        uc_reg_read(uc_, UC_X86_REG_FPSW, &val);
    }
    return val;
}

void CpuEngine::SetFpuStatusWord(uint16_t fsw) {
    if (uc_) {
        uc_reg_write(uc_, UC_X86_REG_FPSW, &fsw);
    }
}

uint32_t CpuEngine::GetMxcsr() const {
    uint32_t val = 0;
    if (uc_) {
        uc_reg_read(uc_, UC_X86_REG_MXCSR, &val);
    }
    return val;
}

void CpuEngine::SetMxcsr(uint32_t mxcsr) {
    if (uc_) {
        uc_reg_write(uc_, UC_X86_REG_MXCSR, &mxcsr);
    }
}

CpuContextSnapshot CpuEngine::SaveContext() const {
    CpuContextSnapshot snap;
    if (uc_ && uc_context_alloc(uc_, &snap.ctx) == UC_ERR_OK) {
        uc_context_save(uc_, snap.ctx);
    }
    return snap;
}

bool CpuEngine::RestoreContext(const CpuContextSnapshot& snapshot) {
    if (!uc_ || !snapshot.ctx) {
        return false;
    }
    return uc_context_restore(uc_, snapshot.ctx) == UC_ERR_OK;
}

void CpuEngine::RecordHleCallFast(const char* dll, const char* name, uint64_t ret_addr, bool unimplemented) noexcept {
    HleCallRecord& rec = recent_hle_calls_[recent_hle_head_];
    rec.dll = dll;
    rec.name = name;
    rec.ret_addr = ret_addr;
    rec.unimplemented = unimplemented;
    rec.note[0] = '\0';
    recent_hle_head_ = (recent_hle_head_ + 1) % kRecentHleCapacity;
    if (recent_hle_count_ < kRecentHleCapacity) {
        ++recent_hle_count_;
    }
    ++hle_call_count_;
}

void CpuEngine::RecordHleCall(const std::string& entry) {
    HleCallRecord& rec = recent_hle_calls_[recent_hle_head_];
    rec.dll = nullptr;
    rec.name = nullptr;
    rec.ret_addr = 0;
    rec.unimplemented = false;
    const size_t n = std::min(entry.size(), rec.note.size() - 1);
    std::memcpy(rec.note.data(), entry.data(), n);
    rec.note[n] = '\0';
    recent_hle_head_ = (recent_hle_head_ + 1) % kRecentHleCapacity;
    if (recent_hle_count_ < kRecentHleCapacity) {
        ++recent_hle_count_;
    }
    ++hle_call_count_;
}

std::string CpuEngine::BuildStateDump(const std::string& header, uint64_t fault_addr, int access_size) const {
    std::ostringstream oss;
    oss << header;
    if (fault_addr != 0) {
        oss << " addr=0x" << std::hex << fault_addr << " size=" << std::dec << access_size;
    }
    oss << "\n";

    if (arch_ == Arch::X86_32) {
        oss << std::hex
            << "  EIP=0x" << GetReg(UC_X86_REG_EIP)
            << " ESP=0x" << GetReg(UC_X86_REG_ESP)
            << " EBP=0x" << GetReg(UC_X86_REG_EBP) << "\n"
            << "  EAX=0x" << GetReg(UC_X86_REG_EAX)
            << " EBX=0x" << GetReg(UC_X86_REG_EBX)
            << " ECX=0x" << GetReg(UC_X86_REG_ECX)
            << " EDX=0x" << GetReg(UC_X86_REG_EDX) << "\n"
            << "  ESI=0x" << GetReg(UC_X86_REG_ESI)
            << " EDI=0x" << GetReg(UC_X86_REG_EDI)
            << " FS=0x" << GetReg(UC_X86_REG_FS)
            << " EFLAGS=0x" << GetReg(UC_X86_REG_EFLAGS) << "\n";
        uint64_t sp = GetSP();
        oss << "  Stack top 16 words:";
        for (int i = 0; i < 16; ++i) {
            oss << " [" << std::dec << (i * 4) << "]=0x" << std::hex << mem_->ReadU32(sp + i * 4);
        }
        oss << "\n";
    } else {
        oss << std::hex
            << "  RIP=0x" << GetReg(UC_X86_REG_RIP)
            << " RSP=0x" << GetReg(UC_X86_REG_RSP)
            << " RBP=0x" << GetReg(UC_X86_REG_RBP) << "\n"
            << "  RAX=0x" << GetReg(UC_X86_REG_RAX)
            << " RBX=0x" << GetReg(UC_X86_REG_RBX)
            << " RCX=0x" << GetReg(UC_X86_REG_RCX)
            << " RDX=0x" << GetReg(UC_X86_REG_RDX) << "\n"
            << "  RSI=0x" << GetReg(UC_X86_REG_RSI)
            << " RDI=0x" << GetReg(UC_X86_REG_RDI)
            << " R8=0x" << GetReg(UC_X86_REG_R8)
            << " R9=0x" << GetReg(UC_X86_REG_R9) << "\n"
            << "  R10=0x" << GetReg(UC_X86_REG_R10)
            << " R11=0x" << GetReg(UC_X86_REG_R11)
            << " R12=0x" << GetReg(UC_X86_REG_R12)
            << " R13=0x" << GetReg(UC_X86_REG_R13) << "\n"
            << "  R14=0x" << GetReg(UC_X86_REG_R14)
            << " R15=0x" << GetReg(UC_X86_REG_R15)
            << " GS=0x" << GetReg(UC_X86_REG_GS)
            << " RFLAGS=0x" << GetReg(UC_X86_REG_EFLAGS) << "\n";
        uint64_t sp = GetSP();
        oss << "  Stack top 16 qwords:";
        for (int i = 0; i < 16; ++i) {
            oss << " [" << std::dec << (i * 8) << "]=0x" << std::hex << mem_->ReadU64(sp + i * 8);
        }
        oss << "\n";
    }

    oss << "  Recent HLE calls (" << std::dec << recent_hle_count_ << "):\n";
    for (size_t i = 0; i < recent_hle_count_; ++i) {
        const size_t idx = (recent_hle_count_ < kRecentHleCapacity)
                               ? i
                               : ((recent_hle_head_ + i) % kRecentHleCapacity);
        const HleCallRecord& rec = recent_hle_calls_[idx];
        oss << "    - ";
        if (rec.note[0] != '\0') {
            oss << rec.note.data();
        } else {
            oss << (rec.dll ? rec.dll : "?") << "!" << (rec.name ? rec.name : "?")
                << " (ret=0x" << std::hex << rec.ret_addr << ")" << std::dec;
            if (rec.unimplemented) {
                oss << " [UNIMPL]";
            }
        }
        oss << "\n";
    }
    return oss.str();
}

std::string CpuEngine::BuildCrashReport(const std::string& reason, uint64_t fault_addr, int access_size) const {
    return BuildStateDump("[CPU FAULT] " + reason, fault_addr, access_size);
}

bool CpuEngine::OnUnmappedMem(uc_engine* /*uc*/, int type, uint64_t addr, int size, int64_t /*value*/, void* user_data) {
    auto* self = static_cast<CpuEngine*>(user_data);
    const char* kind = "UNMAPPED";
    if (type == UC_MEM_READ_UNMAPPED) kind = "READ_UNMAPPED";
    else if (type == UC_MEM_WRITE_UNMAPPED) kind = "WRITE_UNMAPPED";
    else if (type == UC_MEM_FETCH_UNMAPPED) kind = "FETCH_UNMAPPED";
    self->faulted_ = true;
    self->last_fault_report_ = self->BuildCrashReport(kind, addr, size);
    self->Log(LogLevel::Error, self->last_fault_report_);
    return false;
}

bool CpuEngine::OnInvalidInsn(uc_engine* /*uc*/, void* user_data) {
    auto* self = static_cast<CpuEngine*>(user_data);
    self->faulted_ = true;
    self->last_fault_report_ = self->BuildCrashReport("UC_HOOK_INSN_INVALID");
    self->Log(LogLevel::Error, self->last_fault_report_);
    return false;
}

void CpuEngine::OnTrampolineCode(uc_engine* uc, uint64_t addr, uint32_t /*size*/, void* user_data) {
    auto* self = static_cast<CpuEngine*>(user_data);
    if (addr >= self->stub_base_ && addr < self->stub_base_ + self->stub_size_) {
        uint32_t stub_id = static_cast<uint32_t>((addr - self->stub_base_) / kStubStride);
        self->pending_stub_id_ = stub_id;
        uc_emu_stop(uc);
    }
}

}  // namespace aetherwin
