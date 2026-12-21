#pragma once

#include <cstdint>
#include <memory>

namespace aetherwin {

class Emulator;

namespace hle {

struct D3DTextureImpl;
struct D3DSurfaceImpl;

void RegisterDirect3D9(Emulator& emu);

// Helper used by D3DX9 texture creation functions.
uint64_t CreateD3D9TextureObject(Emulator& emu, uint64_t device_com,
                                 uint32_t width, uint32_t height,
                                 uint32_t format,
                                 std::shared_ptr<D3DTextureImpl>* out_tex = nullptr,
                                 bool is_render_target = false);

// Pushes a surface's backing RGBA data to its owning texture backend or backbuffer.
void SyncSurfaceRgbaToBackend(Emulator& emu, D3DSurfaceImpl& surf);

}  // namespace hle

}  // namespace aetherwin
