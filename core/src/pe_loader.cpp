#include "aetherwin/pe_loader.hpp"

#include <unicorn/unicorn.h>

#include <algorithm>
#include <cstring>

namespace aetherwin {

namespace {

template <typename T>
bool ReadStruct(const std::vector<uint8_t>& buf, size_t offset, T& out) {
    if (offset + sizeof(T) > buf.size()) {
        return false;
    }
    std::memcpy(&out, buf.data() + offset, sizeof(T));
    return true;
}

#pragma pack(push, 1)
struct DosHeader {
    uint16_t e_magic;
    uint8_t pad[58];
    uint32_t e_lfanew;
};

struct FileHeader {
    uint16_t Machine;
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
};

struct DataDirectory {
    uint32_t VirtualAddress;
    uint32_t Size;
};

struct OptionalHeader32 {
    uint16_t Magic;
    uint8_t MajorLinkerVersion;
    uint8_t MinorLinkerVersion;
    uint32_t SizeOfCode;
    uint32_t SizeOfInitializedData;
    uint32_t SizeOfUninitializedData;
    uint32_t AddressOfEntryPoint;
    uint32_t BaseOfCode;
    uint32_t BaseOfData;
    uint32_t ImageBase;
    uint32_t SectionAlignment;
    uint32_t FileAlignment;
    uint16_t MajorOperatingSystemVersion;
    uint16_t MinorOperatingSystemVersion;
    uint16_t MajorImageVersion;
    uint16_t MinorImageVersion;
    uint16_t MajorSubsystemVersion;
    uint16_t MinorSubsystemVersion;
    uint32_t Win32VersionValue;
    uint32_t SizeOfImage;
    uint32_t SizeOfHeaders;
    uint32_t CheckSum;
    uint16_t Subsystem;
    uint16_t DllCharacteristics;
    uint32_t SizeOfStackReserve;
    uint32_t SizeOfStackCommit;
    uint32_t SizeOfHeapReserve;
    uint32_t SizeOfHeapCommit;
    uint32_t LoaderFlags;
    uint32_t NumberOfRvaAndSizes;
    DataDirectory DataDirectories[16];
};

struct OptionalHeader64 {
    uint16_t Magic;
    uint8_t MajorLinkerVersion;
    uint8_t MinorLinkerVersion;
    uint32_t SizeOfCode;
    uint32_t SizeOfInitializedData;
    uint32_t SizeOfUninitializedData;
    uint32_t AddressOfEntryPoint;
    uint32_t BaseOfCode;
    uint64_t ImageBase;
    uint32_t SectionAlignment;
    uint32_t FileAlignment;
    uint16_t MajorOperatingSystemVersion;
    uint16_t MinorOperatingSystemVersion;
    uint16_t MajorImageVersion;
    uint16_t MinorImageVersion;
    uint16_t MajorSubsystemVersion;
    uint16_t MinorSubsystemVersion;
    uint32_t Win32VersionValue;
    uint32_t SizeOfImage;
    uint32_t SizeOfHeaders;
    uint32_t CheckSum;
    uint16_t Subsystem;
    uint16_t DllCharacteristics;
    uint64_t SizeOfStackReserve;
    uint64_t SizeOfStackCommit;
    uint64_t SizeOfHeapReserve;
    uint64_t SizeOfHeapCommit;
    uint32_t LoaderFlags;
    uint32_t NumberOfRvaAndSizes;
    DataDirectory DataDirectories[16];
};

struct SectionHeader {
    char Name[8];
    uint32_t VirtualSize;
    uint32_t VirtualAddress;
    uint32_t SizeOfRawData;
    uint32_t PointerToRawData;
    uint32_t PointerToRelocations;
    uint32_t PointerToLinenumbers;
    uint16_t NumberOfRelocations;
    uint16_t NumberOfLinenumbers;
    uint32_t Characteristics;
};

struct ImportDescriptor {
    uint32_t OriginalFirstThunk;
    uint32_t TimeDateStamp;
    uint32_t ForwarderChain;
    uint32_t Name;
    uint32_t FirstThunk;
};

struct BaseRelocBlock {
    uint32_t VirtualAddress;
    uint32_t SizeOfBlock;
};
#pragma pack(pop)

constexpr uint16_t kDosMagic = 0x5A4D;
constexpr uint32_t kNtSignature = 0x00004550;
constexpr uint16_t kMachineI386 = 0x014C;
constexpr uint16_t kMachineAmd64 = 0x8664;
constexpr uint16_t kOptMagic32 = 0x010B;
constexpr uint16_t kOptMagic64 = 0x020B;

}  // namespace

bool PeLoader::DetectArchitecture(const std::vector<uint8_t>& file_bytes, Arch& out_arch, std::string& out_error) {
    DosHeader dos{};
    if (!ReadStruct(file_bytes, 0, dos) || dos.e_magic != kDosMagic) {
        out_error = "Invalid DOS header (missing MZ)";
        return false;
    }
    uint32_t sig = 0;
    if (!ReadStruct(file_bytes, dos.e_lfanew, sig) || sig != kNtSignature) {
        out_error = "Invalid NT signature (missing PE\\0\\0)";
        return false;
    }
    FileHeader fh{};
    size_t fh_off = static_cast<size_t>(dos.e_lfanew) + 4;
    if (!ReadStruct(file_bytes, fh_off, fh)) {
        out_error = "Truncated COFF FileHeader";
        return false;
    }
    uint16_t magic = 0;
    size_t opt_off = fh_off + sizeof(FileHeader);
    if (!ReadStruct(file_bytes, opt_off, magic)) {
        out_error = "Truncated OptionalHeader";
        return false;
    }
    if (magic == kOptMagic32 && fh.Machine == kMachineI386) {
        out_arch = Arch::X86_32;
        return true;
    }
    if (magic == kOptMagic64 && fh.Machine == kMachineAmd64) {
        out_arch = Arch::X86_64;
        return true;
    }
    out_error = "Unsupported PE machine/magic combination";
    return false;
}

bool PeLoader::Load(const std::vector<uint8_t>& file_bytes, MemoryManager& memory,
                    HleDispatcher& dispatcher, LoadedImage& out_image) {
    out_image.unimplemented_imports.clear();
    DosHeader dos{};
    if (!ReadStruct(file_bytes, 0, dos) || dos.e_magic != kDosMagic) {
        out_image.error_message = "Invalid DOS header";
        return false;
    }
    uint32_t sig = 0;
    if (!ReadStruct(file_bytes, dos.e_lfanew, sig) || sig != kNtSignature) {
        out_image.error_message = "Invalid PE signature";
        return false;
    }
    size_t fh_off = static_cast<size_t>(dos.e_lfanew) + 4;
    FileHeader fh{};
    if (!ReadStruct(file_bytes, fh_off, fh)) {
        out_image.error_message = "Truncated FileHeader";
        return false;
    }

    size_t opt_off = fh_off + sizeof(FileHeader);
    uint16_t magic = 0;
    if (!ReadStruct(file_bytes, opt_off, magic)) {
        out_image.error_message = "Truncated OptionalHeader";
        return false;
    }

    uint64_t preferred_base = 0;
    uint32_t size_of_image = 0;
    uint32_t size_of_headers = 0;
    uint32_t entry_rva = 0;
    DataDirectory dirs[16] = {};
    uint32_t num_dirs = 0;

    if (magic == kOptMagic32) {
        OptionalHeader32 opt{};
        if (!ReadStruct(file_bytes, opt_off, opt)) {
            out_image.error_message = "Truncated OptionalHeader32";
            return false;
        }
        out_image.arch = Arch::X86_32;
        preferred_base = opt.ImageBase;
        size_of_image = opt.SizeOfImage;
        size_of_headers = opt.SizeOfHeaders;
        entry_rva = opt.AddressOfEntryPoint;
        out_image.subsystem = opt.Subsystem;
        num_dirs = std::min<uint32_t>(opt.NumberOfRvaAndSizes, 16);
        std::memcpy(dirs, opt.DataDirectories, sizeof(dirs));
    } else if (magic == kOptMagic64) {
        OptionalHeader64 opt{};
        if (!ReadStruct(file_bytes, opt_off, opt)) {
            out_image.error_message = "Truncated OptionalHeader64";
            return false;
        }
        out_image.arch = Arch::X86_64;
        preferred_base = opt.ImageBase;
        size_of_image = opt.SizeOfImage;
        size_of_headers = opt.SizeOfHeaders;
        entry_rva = opt.AddressOfEntryPoint;
        out_image.subsystem = opt.Subsystem;
        num_dirs = std::min<uint32_t>(opt.NumberOfRvaAndSizes, 16);
        std::memcpy(dirs, opt.DataDirectories, sizeof(dirs));
    } else {
        out_image.error_message = "Unsupported OptionalHeader.Magic";
        return false;
    }

    uint64_t aligned_image_size = AlignUp(size_of_image, kPageSize);
    uint64_t load_base = preferred_base;
    if (memory.IsMapped(preferred_base, aligned_image_size)) {
        load_base = memory.AllocateVirtual(0, aligned_image_size, UC_PROT_ALL, true);
        if (load_base == 0) {
            out_image.error_message = "Failed to allocate relocated image space";
            return false;
        }
    } else {
        if (!memory.Map(load_base, aligned_image_size, UC_PROT_ALL)) {
            out_image.error_message = "Failed to map image space at ImageBase";
            return false;
        }
        memory.ZeroFill(load_base, static_cast<size_t>(aligned_image_size));
    }

    // Copy headers
    size_t hdr_copy = std::min<size_t>(size_of_headers, file_bytes.size());
    if (!memory.WriteBytes(load_base, file_bytes.data(), hdr_copy)) {
        out_image.error_message = "Failed to write PE headers";
        return false;
    }

    // Map sections
    size_t sec_table_off = opt_off + fh.SizeOfOptionalHeader;
    for (uint16_t i = 0; i < fh.NumberOfSections; ++i) {
        SectionHeader sec{};
        if (!ReadStruct(file_bytes, sec_table_off + static_cast<size_t>(i) * sizeof(SectionHeader), sec)) {
            out_image.error_message = "Truncated section header";
            return false;
        }
        if (sec.SizeOfRawData > 0 && sec.PointerToRawData < file_bytes.size()) {
            size_t copy_len = std::min<size_t>(sec.SizeOfRawData, file_bytes.size() - sec.PointerToRawData);
            if (!memory.WriteBytes(load_base + sec.VirtualAddress,
                                   file_bytes.data() + sec.PointerToRawData, copy_len)) {
                out_image.error_message = "Failed to write section data";
                return false;
            }
        }
        if (sec.VirtualSize > sec.SizeOfRawData) {
            memory.ZeroFill(load_base + sec.VirtualAddress + sec.SizeOfRawData,
                            sec.VirtualSize - sec.SizeOfRawData);
        }
    }

    // Apply base relocations if loaded at non-preferred base (DataDirectory[5])
    if (load_base != preferred_base && num_dirs > 5 && dirs[5].VirtualAddress != 0 && dirs[5].Size != 0) {
        int64_t delta = static_cast<int64_t>(load_base) - static_cast<int64_t>(preferred_base);
        uint32_t offset = 0;
        while (offset + sizeof(BaseRelocBlock) <= dirs[5].Size) {
            BaseRelocBlock blk{};
            memory.ReadBytes(load_base + dirs[5].VirtualAddress + offset, &blk, sizeof(blk));
            if (blk.SizeOfBlock < sizeof(BaseRelocBlock)) {
                break;
            }
            uint32_t count = (blk.SizeOfBlock - sizeof(BaseRelocBlock)) / sizeof(uint16_t);
            for (uint32_t i = 0; i < count; ++i) {
                uint16_t entry = memory.ReadU16(load_base + dirs[5].VirtualAddress + offset + sizeof(BaseRelocBlock) + i * 2);
                uint16_t type = entry >> 12;
                uint16_t rva_off = entry & 0x0FFF;
                uint64_t target = load_base + blk.VirtualAddress + rva_off;
                if (type == 0) {
                    continue;  // IMAGE_REL_BASED_ABSOLUTE
                } else if (type == 3) {
                    uint32_t v = memory.ReadU32(target);
                    memory.WriteU32(target, static_cast<uint32_t>(static_cast<int64_t>(v) + delta));
                } else if (type == 10) {
                    uint64_t v = memory.ReadU64(target);
                    memory.WriteU64(target, static_cast<uint64_t>(static_cast<int64_t>(v) + delta));
                }
            }
            offset += blk.SizeOfBlock;
        }
    }

    // Resolve IAT (DataDirectory[1])
    if (num_dirs > 1 && dirs[1].VirtualAddress != 0) {
        uint64_t desc_addr = load_base + dirs[1].VirtualAddress;
        while (true) {
            ImportDescriptor desc{};
            memory.ReadBytes(desc_addr, &desc, sizeof(desc));
            if (desc.Name == 0 && desc.FirstThunk == 0) {
                break;
            }
            std::string dll_name = memory.ReadCString(load_base + desc.Name);
            uint32_t lookup_rva = (desc.OriginalFirstThunk != 0) ? desc.OriginalFirstThunk : desc.FirstThunk;
            uint64_t lookup_addr = load_base + lookup_rva;
            uint64_t iat_addr = load_base + desc.FirstThunk;
            size_t ptr_size = (out_image.arch == Arch::X86_64) ? 8 : 4;

            for (size_t idx = 0;; ++idx) {
                uint64_t thunk_val = (ptr_size == 8)
                                         ? memory.ReadU64(lookup_addr + idx * 8)
                                         : memory.ReadU32(lookup_addr + idx * 4);
                if (thunk_val == 0) {
                    break;
                }
                bool is_ordinal = (ptr_size == 8)
                                      ? ((thunk_val & (1ULL << 63)) != 0)
                                      : ((thunk_val & 0x80000000ULL) != 0);
                std::string func_name;
                if (is_ordinal) {
                    uint16_t ordinal = static_cast<uint16_t>(thunk_val & 0xFFFFU);
                    func_name = "Ordinal_" + std::to_string(ordinal);
                } else {
                    uint64_t name_rva = thunk_val & 0x7FFFFFFFULL;
                    func_name = memory.ReadCString(load_base + name_rva + 2);  // skip Hint (2 bytes)
                }

                uint64_t stub_addr = dispatcher.GetOrCreateStub(dll_name, func_name);
                if (stub_addr == 0) {
                    out_image.error_message = "Failed to allocate IAT stub for " + dll_name + "!" + func_name;
                    return false;
                }
                if (!dispatcher.IsImplemented(dll_name, func_name)) {
                    std::string full_name = HleDispatcher::NormalizeDllName(dll_name) + "!" + func_name;
                    if (std::find(out_image.unimplemented_imports.begin(),
                                  out_image.unimplemented_imports.end(),
                                  full_name) == out_image.unimplemented_imports.end()) {
                        out_image.unimplemented_imports.push_back(std::move(full_name));
                    }
                }
                memory.WritePointer(iat_addr + idx * ptr_size, stub_addr);
            }
            desc_addr += sizeof(ImportDescriptor);
        }
    }

    out_image.image_base = load_base;
    out_image.image_size = aligned_image_size;
    out_image.entry_point = load_base + entry_rva;
    return true;
}

}  // namespace aetherwin
