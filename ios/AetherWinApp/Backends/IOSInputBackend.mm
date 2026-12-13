#import "IOSInputBackend.h"

#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "aetherwin/input_keys.hpp"

namespace aetherwin {

namespace {

uint8_t MapDikName(const std::string& name) {
    if (name == "DIK_Z") return dik::Z;
    if (name == "DIK_X") return dik::X;
    if (name == "DIK_C") return dik::C;
    if (name == "DIK_V") return dik::V;
    if (name == "DIK_LSHIFT") return dik::LSHIFT;
    if (name == "DIK_RSHIFT") return dik::RSHIFT;
    if (name == "DIK_LCONTROL") return dik::LCONTROL;
    if (name == "DIK_SPACE") return dik::SPACE;
    if (name == "DIK_RETURN") return dik::RETURN;
    if (name == "DIK_ESCAPE") return dik::ESCAPE;
    if (name == "DIK_UP") return dik::UP;
    if (name == "DIK_DOWN") return dik::DOWN;
    if (name == "DIK_LEFT") return dik::LEFT;
    if (name == "DIK_RIGHT") return dik::RIGHT;
    return 0;
}

uint8_t MapGCKeyCodeToDik(GCKeyCode code) {
    if (code == GCKeyCodeUpArrow) return dik::UP;
    if (code == GCKeyCodeDownArrow) return dik::DOWN;
    if (code == GCKeyCodeLeftArrow) return dik::LEFT;
    if (code == GCKeyCodeRightArrow) return dik::RIGHT;
    if (code == GCKeyCodeEscape) return dik::ESCAPE;
    if (code == GCKeyCodeReturnOrEnter) return dik::RETURN;
    if (code == GCKeyCodeSpacebar) return dik::SPACE;
    if (code == GCKeyCodeLeftShift) return dik::LSHIFT;
    if (code == GCKeyCodeRightShift) return dik::RSHIFT;
    if (code == GCKeyCodeLeftControl) return dik::LCONTROL;
    if (code == GCKeyCodeRightControl) return dik::RCONTROL;
    if (code == GCKeyCodeLeftAlt) return dik::LALT;
    if (code == GCKeyCodeRightAlt) return dik::RALT;
    if (code == GCKeyCodeTab) return dik::TAB;
    if (code == GCKeyCodeDeleteOrBackspace) return dik::BACK;
    if (code == GCKeyCodeKeyZ) return dik::Z;
    if (code == GCKeyCodeKeyX) return dik::X;
    if (code == GCKeyCodeKeyC) return dik::C;
    if (code == GCKeyCodeKeyV) return dik::V;
    if (code == GCKeyCodeKeyA) return dik::A;
    if (code == GCKeyCodeKeyS) return dik::S;
    if (code == GCKeyCodeKeyD) return dik::D;
    if (code == GCKeyCodeKeyW) return dik::W;
    if (code == GCKeyCodeKeyQ) return dik::Q;
    if (code == GCKeyCodeKeyE) return dik::E;
    if (code == GCKeyCodeKeyR) return dik::R;
    if (code == GCKeyCodeKeyF) return dik::F;
    return 0;
}

}  // namespace

struct IOSInputBackend::Impl {
    id connectObserver = nil;
    id disconnectObserver = nil;
    id kbdConnectObserver = nil;
    id mouseConnectObserver = nil;
    NSMutableArray<CHHapticEngine *> *hapticEngines = nil;
};

IOSInputBackend::IOSInputBackend() : impl_(new Impl()) {
    physical_dik_.fill(0);
    virtual_dik_.fill(0);
    button_bindings_["buttonA"] = dik::Z;
    button_bindings_["buttonB"] = dik::X;
    button_bindings_["leftShoulder"] = dik::LSHIFT;
    button_bindings_["buttonMenu"] = dik::ESCAPE;

    impl_->hapticEngines = [[NSMutableArray alloc] init];

    auto setupKeyboard = ^(GCKeyboard *kbd) {
        if (!kbd || !kbd.keyboardInput) return;
        IOSInputBackend *self = this;
        kbd.keyboardInput.keyChangedHandler = ^(GCKeyboardInput *keyboard, GCControllerButtonInput *key,
                                                GCKeyCode keyCode, BOOL pressed) {
            (void)keyboard;
            (void)key;
            uint8_t dik = MapGCKeyCodeToDik(keyCode);
            if (dik != 0) {
                std::lock_guard<std::mutex> lock(self->mu_);
                self->physical_dik_[dik] = pressed ? 0x80 : 0x00;
            }
        };
    };

    auto setupMouse = ^(GCMouse *mouse) {
        if (!mouse || !mouse.mouseInput) return;
        IOSInputBackend *self = this;
        mouse.mouseInput.mouseMovedHandler = ^(GCMouseInput *mi, float dx, float dy) {
            (void)mi;
            std::lock_guard<std::mutex> lock(self->mu_);
            self->mouse_.dx += static_cast<int32_t>(dx);
            self->mouse_.dy -= static_cast<int32_t>(dy);
            self->mouse_.x = std::clamp<int32_t>(self->mouse_.x + static_cast<int32_t>(dx), 0, 640);
            self->mouse_.y = std::clamp<int32_t>(self->mouse_.y - static_cast<int32_t>(dy), 0, 480);
        };
    };

    if (GCKeyboard.coalescedKeyboard) {
        setupKeyboard(GCKeyboard.coalescedKeyboard);
    }
    if (GCMouse.coalescedMouse) {
        setupMouse(GCMouse.coalescedMouse);
    }

    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    impl_->kbdConnectObserver = [nc addObserverForName:GCKeyboardDidConnectNotification
                                                object:nil
                                                 queue:nil
                                            usingBlock:^(NSNotification *n) {
        setupKeyboard((GCKeyboard *)n.object);
    }];
    impl_->mouseConnectObserver = [nc addObserverForName:GCMouseDidConnectNotification
                                                  object:nil
                                                   queue:nil
                                              usingBlock:^(NSNotification *n) {
        setupMouse((GCMouse *)n.object);
    }];
}

IOSInputBackend::~IOSInputBackend() {
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    if (impl_->kbdConnectObserver) [nc removeObserver:impl_->kbdConnectObserver];
    if (impl_->mouseConnectObserver) [nc removeObserver:impl_->mouseConnectObserver];
    for (CHHapticEngine *eng in impl_->hapticEngines) {
        if (![eng isKindOfClass:[NSNull class]]) {
            [eng stopWithCompletionHandler:nil];
        }
    }
    delete impl_;
    impl_ = nullptr;
}

void IOSInputBackend::Poll() {
    std::lock_guard<std::mutex> lock(mu_);
    ++poll_tick_;

    if (GCMouse.coalescedMouse && GCMouse.coalescedMouse.mouseInput) {
        GCMouseInput *mi = GCMouse.coalescedMouse.mouseInput;
        uint32_t btns = 0;
        if (mi.leftButton.isPressed) btns |= 1U;
        if (mi.rightButton && mi.rightButton.isPressed) btns |= 2U;
        if (mi.middleButton && mi.middleButton.isPressed) btns |= 4U;
        mouse_.buttons = (mouse_.buttons & ~7U) | btns;
    }
}

void IOSInputBackend::GetKeyboardState(uint8_t dik_keys[256]) {
    std::lock_guard<std::mutex> lock(mu_);
    for (int i = 0; i < 256; ++i) {
        dik_keys[i] = physical_dik_[i] | virtual_dik_[i];
    }
    if (keyboard_map_mode_ && GCController.controllers.count > 0) {
        GCExtendedGamepad *gp = GCController.controllers[0].extendedGamepad;
        if (gp) {
            if (gp.dpad.up.isPressed || gp.leftThumbstick.yAxis.value > deadzone_) dik_keys[dik::UP] = 0x80;
            if (gp.dpad.down.isPressed || gp.leftThumbstick.yAxis.value < -deadzone_) dik_keys[dik::DOWN] = 0x80;
            if (gp.dpad.left.isPressed || gp.leftThumbstick.xAxis.value < -deadzone_) dik_keys[dik::LEFT] = 0x80;
            if (gp.dpad.right.isPressed || gp.leftThumbstick.xAxis.value > deadzone_) dik_keys[dik::RIGHT] = 0x80;
            if (gp.buttonA.isPressed && button_bindings_.count("buttonA")) dik_keys[button_bindings_["buttonA"]] = 0x80;
            if (gp.buttonB.isPressed && button_bindings_.count("buttonB")) dik_keys[button_bindings_["buttonB"]] = 0x80;
            if (gp.leftShoulder.isPressed && button_bindings_.count("leftShoulder")) dik_keys[button_bindings_["leftShoulder"]] = 0x80;
            if (gp.buttonMenu.isPressed && button_bindings_.count("buttonMenu")) dik_keys[button_bindings_["buttonMenu"]] = 0x80;
        }
    }
    // Turbo toggle every 2 polls
    if ((poll_tick_ & 1U) != 0) {
        for (uint8_t td : turbo_diks_) {
            if (dik_keys[td] & 0x80) dik_keys[td] = 0x00;
        }
    }
}

void IOSInputBackend::GetMouseState(MouseState& out) {
    std::lock_guard<std::mutex> lock(mu_);
    out = mouse_;
    mouse_.dx = 0;
    mouse_.dy = 0;
    mouse_.wheel = 0;
}

uint32_t IOSInputBackend::GetGamepadCount() {
    return std::max<uint32_t>(1, static_cast<uint32_t>(std::min<NSUInteger>(GCController.controllers.count, 4)));
}

bool IOSInputBackend::GetGamepadState(uint32_t index, GamepadState& out) {
    std::lock_guard<std::mutex> lock(mu_);
    out = GamepadState{};
    NSArray<GCController *> *ctrls = GCController.controllers;
    if (index < ctrls.count && ctrls[index].extendedGamepad) {
        GCExtendedGamepad *gp = ctrls[index].extendedGamepad;
        out.left_x = gp.leftThumbstick.xAxis.value;
        out.left_y = gp.leftThumbstick.yAxis.value;
        out.right_x = gp.rightThumbstick.xAxis.value;
        out.right_y = gp.rightThumbstick.yAxis.value;
        out.left_trigger = gp.leftTrigger.value;
        out.right_trigger = gp.rightTrigger.value;
        if (gp.dpad.up.isPressed) out.buttons |= 0x0001U;
        if (gp.dpad.down.isPressed) out.buttons |= 0x0002U;
        if (gp.dpad.left.isPressed) out.buttons |= 0x0004U;
        if (gp.dpad.right.isPressed) out.buttons |= 0x0008U;
        if (gp.buttonMenu.isPressed) out.buttons |= 0x0010U;
        if (gp.buttonOptions && gp.buttonOptions.isPressed) out.buttons |= 0x0020U;
        if (gp.leftShoulder.isPressed) out.buttons |= 0x0100U;
        if (gp.rightShoulder.isPressed) out.buttons |= 0x0200U;
        if (gp.buttonA.isPressed) out.buttons |= 0x1000U;
        if (gp.buttonB.isPressed) out.buttons |= 0x2000U;
        if (gp.buttonX.isPressed) out.buttons |= 0x4000U;
        if (gp.buttonY.isPressed) out.buttons |= 0x8000U;
        return true;
    }
    if (index == 0) {
        out.left_x = virtual_lx_;
        out.left_y = virtual_ly_;
        out.buttons = virtual_gamepad_buttons_;
        return true;
    }
    return false;
}

void IOSInputBackend::SetVibration(uint32_t index, float left_motor, float right_motor) {
    if (!haptics_enabled_) return;
    NSArray<GCController *> *ctrls = GCController.controllers;
    if (index >= ctrls.count || !ctrls[index].haptics) return;

    float intensity = std::clamp(std::max(left_motor, right_motor), 0.0f, 1.0f);
    if (intensity <= 0.01f) return;

    CHHapticEngine *engine = [ctrls[index].haptics createEngineWithLocality:GCHapticsLocalityDefault];
    if (!engine) return;
    NSError *err = nil;
    [engine startAndReturnError:&err];
    if (err) return;

    CHHapticEventParameter *pInt = [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity
                                                                                 value:intensity];
    CHHapticEvent *ev = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous
                                                      parameters:@[pInt]
                                                    relativeTime:0.0
                                                        duration:0.15];
    CHHapticPattern *pat = [[CHHapticPattern alloc] initWithEvents:@[ev] parameters:@[] error:&err];
    if (pat && !err) {
        id<CHHapticPatternPlayer> player = [engine createPlayerWithPattern:pat error:&err];
        [player startAtTime:CHHapticTimeImmediate error:&err];
    }
}

void IOSInputBackend::ApplyProfileJSON(const std::string& json_str) {
    if (json_str.empty()) return;
    NSData *data = [NSData dataWithBytes:json_str.data() length:json_str.size()];
    NSError *err = nil;
    id obj = [NSJSONSerialization JSONObjectWithData:data options:0 error:&err];
    if (![obj isKindOfClass:[NSDictionary class]] || err) return;
    NSDictionary *dict = (NSDictionary *)obj;

    std::lock_guard<std::mutex> lock(mu_);
    if ([dict[@"deadzone"] isKindOfClass:[NSNumber class]]) {
        deadzone_ = [dict[@"deadzone"] floatValue];
    }
    if ([dict[@"hapticsEnabled"] isKindOfClass:[NSNumber class]]) {
        haptics_enabled_ = [dict[@"hapticsEnabled"] boolValue];
    }
    if ([dict[@"controllerMode"] isKindOfClass:[NSString class]]) {
        keyboard_map_mode_ = [(NSString *)dict[@"controllerMode"] isEqualToString:@"keyboard_map"];
    }
    if ([dict[@"turboButtons"] isKindOfClass:[NSArray class]]) {
        turbo_diks_.clear();
        for (id item in (NSArray *)dict[@"turboButtons"]) {
            if ([item isKindOfClass:[NSString class]]) {
                uint8_t code = MapDikName([(NSString *)item UTF8String]);
                if (code != 0) turbo_diks_.push_back(code);
            }
        }
    }
    if ([dict[@"buttonBindings"] isKindOfClass:[NSDictionary class]]) {
        NSDictionary *binds = dict[@"buttonBindings"];
        for (NSString *k in binds) {
            id val = binds[k];
            if ([val isKindOfClass:[NSString class]]) {
                uint8_t code = MapDikName([(NSString *)val UTF8String]);
                if (code != 0) button_bindings_[[k UTF8String]] = code;
            }
        }
    }
}

void IOSInputBackend::SetVirtualKey(uint8_t dik_code, bool pressed) {
    std::lock_guard<std::mutex> lock(mu_);
    virtual_dik_[dik_code] = pressed ? 0x80 : 0x00;
}

void IOSInputBackend::AddTouchDelta(float dx, float dy) {
    std::lock_guard<std::mutex> lock(mu_);
    mouse_.dx += static_cast<int32_t>(dx);
    mouse_.dy += static_cast<int32_t>(dy);
    mouse_.x = std::clamp<int32_t>(mouse_.x + static_cast<int32_t>(dx), 0, 640);
    mouse_.y = std::clamp<int32_t>(mouse_.y + static_cast<int32_t>(dy), 0, 480);
}

void IOSInputBackend::SetVirtualMouseButton(uint32_t button_idx, bool pressed) {
    std::lock_guard<std::mutex> lock(mu_);
    if (pressed) mouse_.buttons |= (1U << button_idx);
    else mouse_.buttons &= ~(1U << button_idx);
}

void IOSInputBackend::SetVirtualGamepadButton(uint32_t xinput_mask, bool pressed) {
    std::lock_guard<std::mutex> lock(mu_);
    if (pressed) virtual_gamepad_buttons_ |= xinput_mask;
    else virtual_gamepad_buttons_ &= ~xinput_mask;
}

void IOSInputBackend::SetVirtualGamepadLeftStick(float x, float y) {
    std::lock_guard<std::mutex> lock(mu_);
    virtual_lx_ = std::clamp(x, -1.0f, 1.0f);
    virtual_ly_ = std::clamp(y, -1.0f, 1.0f);
}

std::vector<std::string> IOSInputBackend::ConnectedControllerNames() {
    std::vector<std::string> out;
    for (GCController *c in GCController.controllers) {
        NSString *name = c.vendorName ?: @"Game Controller";
        out.emplace_back([name UTF8String]);
    }
    return out;
}

bool IOSInputBackend::IsPhysicalKeyboardConnected() {
    return GCKeyboard.coalescedKeyboard != nil;
}

bool IOSInputBackend::IsPhysicalMouseConnected() {
    return GCMouse.coalescedMouse != nil;
}

}  // namespace aetherwin
