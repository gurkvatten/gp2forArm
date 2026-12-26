#include "input.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gp2 {

InputSystem::InputSystem(InputConfig cfg) : cfg_(cfg) {
    if (SDL_WasInit(SDL_INIT_VIDEO) != 0) {
        SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
        for (int i = 0; i < SDL_NumJoysticks(); ++i) {
            if (SDL_IsGameController(i)) {
                controller_ = SDL_GameControllerOpen(i);
                if (controller_) {
                    std::printf("[INPUT] Opened GameController: %s\n",
                                SDL_GameControllerName(controller_));
                    break;
                }
            }
        }
    }
}

InputSystem::~InputSystem() {
    if (controller_) {
        SDL_GameControllerClose(controller_);
        controller_ = nullptr;
    }
}

void InputSystem::gameport_trigger() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!controller_) {
        gp_axis_countdown_[0] = gp_axis_countdown_[1] = 0;
        gp_axis_countdown_[2] = gp_axis_countdown_[3] = 0;
        return;
    }
    // Map Left Stick X (-32768..32767) with configurable deadzone & sensitivity -> Axis 0 (steering)
    float fx = static_cast<float>(SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_LEFTX)) / 32767.0f;
    const float dz = cfg_.steering_deadzone;
    if (std::fabs(fx) < dz) {
        fx = 0.0f;
    } else {
        const float sign = (fx < 0.0f) ? -1.0f : 1.0f;
        const float mag = (std::fabs(fx) - dz) / std::max(1.0f - dz, 0.01f);
        fx = std::clamp(sign * mag * cfg_.steering_sensitivity, -1.0f, 1.0f);
    }
    const int lx = static_cast<int>(fx * 32767.0f);

    // Map Triggers (RT - LT) or Left Stick Y -> Axis 1 (throttle/brake)
    int rt = SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    int lt = SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    int ly = (rt > 2000 || lt > 2000) ? (lt - rt)
                                      : SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_LEFTY);

    auto axis_to_ticks = [](int v) -> uint32_t {
        int norm = std::clamp((v + 32768) * 255 / 65535, 0, 255);
        return static_cast<uint32_t>(20 + norm * 3);
    };
    gp_axis_countdown_[0] = axis_to_ticks(lx);
    gp_axis_countdown_[1] = axis_to_ticks(ly);
    gp_axis_countdown_[2] = 0;
    gp_axis_countdown_[3] = 0;
}

uint8_t InputSystem::gameport_read() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!controller_) {
        return 0xF0u; // All 4 buttons released (active-low), no axes active
    }
    uint8_t btn = 0;
    if (SDL_GameControllerGetButton(controller_, SDL_CONTROLLER_BUTTON_A) ||
        SDL_GameControllerGetButton(controller_, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) btn |= 0x01;
    if (SDL_GameControllerGetButton(controller_, SDL_CONTROLLER_BUTTON_B) ||
        SDL_GameControllerGetButton(controller_, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) btn |= 0x02;
    if (SDL_GameControllerGetButton(controller_, SDL_CONTROLLER_BUTTON_X)) btn |= 0x04;
    if (SDL_GameControllerGetButton(controller_, SDL_CONTROLLER_BUTTON_Y)) btn |= 0x08;
    gp_buttons_ = btn;

    uint8_t axis_bits = 0;
    for (int i = 0; i < 4; ++i) {
        if (gp_axis_countdown_[i] > 0) {
            axis_bits |= static_cast<uint8_t>(1u << i);
            gp_axis_countdown_[i]--;
        }
    }
    return static_cast<uint8_t>(((~gp_buttons_ & 0x0Fu) << 4) | axis_bits);
}

DrivingTelemetry InputSystem::driving_telemetry(bool in_race) const {
    std::lock_guard<std::mutex> lock(mtx_);
    DrivingTelemetry t{};
    t.in_race = in_race;
    t.throttle = throttle_held_;
    t.brake = brake_held_;

    float steer = 0.0f;
    if (steer_left_held_) steer -= 1.0f;
    if (steer_right_held_) steer += 1.0f;

    if (controller_) {
        float fx = static_cast<float>(SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_LEFTX)) / 32767.0f;
        const float dz = cfg_.steering_deadzone;
        if (std::fabs(fx) >= dz) {
            const float sign = (fx < 0.0f) ? -1.0f : 1.0f;
            const float mag = (std::fabs(fx) - dz) / std::max(1.0f - dz, 0.01f);
            float gp_steer = std::clamp(sign * mag * cfg_.steering_sensitivity, -1.0f, 1.0f);
            if (std::fabs(gp_steer) > std::fabs(steer)) {
                steer = gp_steer;
            }
        }
        int rt = SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        int lt = SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        int ly = SDL_GameControllerGetAxis(controller_, SDL_CONTROLLER_AXIS_LEFTY);
        if (rt > 4000 || ly < -6000) t.throttle = true;
        if (lt > 4000 || ly > 6000) t.brake = true;
    }

    t.steer_target = steer;
    return t;
}

uint8_t InputSystem::sdl_to_xt_scancode(SDL_Scancode sc) const {
    // Remap modern driving profiles directly onto GP2's default race keys (A/Z/,/.)
    if (cfg_.controls == ControlProfile::Arrows) {
        switch (sc) {
            case SDL_SCANCODE_UP:    return 0x1E; // A (Accelerate)
            case SDL_SCANCODE_DOWN:  return 0x2C; // Z (Brake)
            case SDL_SCANCODE_LEFT:  return 0x33; // , (Steer Left)
            case SDL_SCANCODE_RIGHT: return 0x34; // . (Steer Right)
            default: break;
        }
    } else if (cfg_.controls == ControlProfile::Wasd) {
        switch (sc) {
            case SDL_SCANCODE_W: return 0x1E; // A (Accelerate)
            case SDL_SCANCODE_S: return 0x2C; // Z (Brake)
            case SDL_SCANCODE_A: return 0x33; // , (Steer Left)
            case SDL_SCANCODE_D: return 0x34; // . (Steer Right)
            default: break;
        }
    }

    switch (sc) {
        case SDL_SCANCODE_ESCAPE: return 0x01;
        case SDL_SCANCODE_1: return 0x02;
        case SDL_SCANCODE_2: return 0x03;
        case SDL_SCANCODE_3: return 0x04;
        case SDL_SCANCODE_4: return 0x05;
        case SDL_SCANCODE_5: return 0x06;
        case SDL_SCANCODE_6: return 0x07;
        case SDL_SCANCODE_7: return 0x08;
        case SDL_SCANCODE_8: return 0x09;
        case SDL_SCANCODE_9: return 0x0A;
        case SDL_SCANCODE_0: return 0x0B;
        case SDL_SCANCODE_MINUS: return 0x0C;
        case SDL_SCANCODE_EQUALS: return 0x0D;
        case SDL_SCANCODE_BACKSPACE: return 0x0E;
        case SDL_SCANCODE_TAB: return 0x0F;
        case SDL_SCANCODE_Q: return 0x10;
        case SDL_SCANCODE_W: return 0x11;
        case SDL_SCANCODE_E: return 0x12;
        case SDL_SCANCODE_R: return 0x13;
        case SDL_SCANCODE_T: return 0x14;
        case SDL_SCANCODE_Y: return 0x15;
        case SDL_SCANCODE_U: return 0x16;
        case SDL_SCANCODE_I: return 0x17;
        case SDL_SCANCODE_O: return 0x18;
        case SDL_SCANCODE_P: return 0x19;
        case SDL_SCANCODE_RETURN: return 0x1C;
        case SDL_SCANCODE_LCTRL:
        case SDL_SCANCODE_RCTRL: return 0x1D;
        case SDL_SCANCODE_A: return 0x1E;
        case SDL_SCANCODE_S: return 0x1F;
        case SDL_SCANCODE_D: return 0x20;
        case SDL_SCANCODE_F: return 0x21;
        case SDL_SCANCODE_G: return 0x22;
        case SDL_SCANCODE_H: return 0x23;
        case SDL_SCANCODE_J: return 0x24;
        case SDL_SCANCODE_K: return 0x25;
        case SDL_SCANCODE_L: return 0x26;
        case SDL_SCANCODE_LSHIFT: return 0x2A;
        case SDL_SCANCODE_Z: return 0x2C;
        case SDL_SCANCODE_X: return 0x2D;
        case SDL_SCANCODE_C: return 0x2E;
        case SDL_SCANCODE_V: return 0x2F;
        case SDL_SCANCODE_B: return 0x30;
        case SDL_SCANCODE_N: return 0x31;
        case SDL_SCANCODE_M: return 0x32;
        case SDL_SCANCODE_COMMA: return 0x33;
        case SDL_SCANCODE_PERIOD: return 0x34;
        case SDL_SCANCODE_RSHIFT: return 0x36;
        case SDL_SCANCODE_LALT:
        case SDL_SCANCODE_RALT: return 0x38;
        case SDL_SCANCODE_SPACE: return 0x39;
        case SDL_SCANCODE_F1: return 0x3B;
        case SDL_SCANCODE_F2: return 0x3C;
        case SDL_SCANCODE_F3: return 0x3D;
        case SDL_SCANCODE_F4: return 0x3E;
        case SDL_SCANCODE_F5: return 0x3F;
        case SDL_SCANCODE_F6: return 0x40;
        case SDL_SCANCODE_F7: return 0x41;
        case SDL_SCANCODE_F8: return 0x42;
        case SDL_SCANCODE_F9: return 0x43;
        case SDL_SCANCODE_F10: return 0x44;
        case SDL_SCANCODE_UP: return 0x48;
        case SDL_SCANCODE_PAGEUP: return 0x49;
        case SDL_SCANCODE_LEFT: return 0x4B;
        case SDL_SCANCODE_RIGHT: return 0x4D;
        case SDL_SCANCODE_DOWN: return 0x50;
        case SDL_SCANCODE_PAGEDOWN: return 0x51;
        default: return 0;
    }
}

uint8_t InputSystem::sdl_to_ascii(SDL_Keycode sym) {
    if (sym >= 0x20 && sym <= 0x7E) return static_cast<uint8_t>(sym);
    if (sym == SDLK_RETURN) return 0x0D;
    if (sym == SDLK_ESCAPE) return 0x1B;
    if (sym == SDLK_BACKSPACE) return 0x08;
    if (sym == SDLK_TAB) return 0x09;
    return 0;
}

void InputSystem::push_xt_key_locked(uint8_t xt, bool down, uint8_t ascii) {
    if (xt == 0) return;
    if (xt == 0x33) steer_left_held_ = down;
    else if (xt == 0x34) steer_right_held_ = down;
    else if (xt == 0x1E) throttle_held_ = down;
    else if (xt == 0x2C) brake_held_ = down;

    uint8_t code = down ? xt : static_cast<uint8_t>(xt | 0x80);
    scancode_queue_.push_back(code);
    last_scancode_ = code;
    if (down) {
        bios_key_queue_.push_back(static_cast<uint16_t>((xt << 8) | ascii));
    }
}

void InputSystem::push_mouse_delta_locked(int dx, int dy, uint16_t screen_w, uint16_t screen_h) {
    mickey_dx_ += dx;
    mickey_dy_ += dy;
    total_mickey_x_ += dx;
    total_mickey_y_ += dy;
    mouse_x_ = std::clamp(mouse_x_ + dx, mouse_min_x_, std::min(mouse_max_x_, static_cast<int>(screen_w) - 1));
    mouse_y_ = std::clamp(mouse_y_ + dy, mouse_min_y_, std::min(mouse_max_y_, static_cast<int>(screen_h) - 1));
    MouseEvent mov{
        0x0001u,
        mouse_buttons_,
        static_cast<int16_t>(mouse_x_),
        static_cast<int16_t>(mouse_y_),
        static_cast<int16_t>(total_mickey_x_),
        static_cast<int16_t>(total_mickey_y_),
    };
    if (!mouse_event_queue_.empty() && mouse_event_queue_.back().condition_mask == 0x0001u) {
        mouse_event_queue_.back() = mov;
    } else {
        mouse_event_queue_.push_back(mov);
    }
}

void InputSystem::push_mouse_button_locked(uint16_t mask, uint16_t cond, bool down) {
    if (down) mouse_buttons_ |= mask;
    else mouse_buttons_ &= ~mask;
    if (cond != 0) {
        mouse_event_queue_.push_back({
            cond,
            mouse_buttons_,
            static_cast<int16_t>(mouse_x_),
            static_cast<int16_t>(mouse_y_),
            static_cast<int16_t>(total_mickey_x_),
            static_cast<int16_t>(total_mickey_y_),
        });
    }
}

HostActions InputSystem::poll_sdl_events(uint16_t screen_w, uint16_t screen_h, bool in_race) {
    HostActions actions{};
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        std::lock_guard<std::mutex> lock(mtx_);
        switch (ev.type) {
            case SDL_QUIT:
                actions.quit = true;
                return actions;
            case SDL_KEYDOWN:
            case SDL_KEYUP: {
                if (ev.type == SDL_KEYDOWN && (ev.key.keysym.mod & KMOD_GUI) &&
                    ev.key.keysym.sym == SDLK_q) {
                    actions.quit = true;
                    return actions;
                }
                if (ev.type == SDL_KEYDOWN &&
                    (ev.key.keysym.sym == SDLK_F11 ||
                     ((ev.key.keysym.mod & KMOD_GUI) && ev.key.keysym.sym == SDLK_f))) {
                    actions.toggle_fullscreen = true;
                    break;
                }
                if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_F9) {
                    actions.cycle_aspect = true;
                    break;
                }
                if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_F8) {
                    actions.toggle_frame_blend = true;
                    break;
                }
                if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_F7) {
                    actions.toggle_animated_cockpit = true;
                    break;
                }
                if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_F6) {
                    actions.cycle_upscaler = true;
                    break;
                }
                if (ev.type == SDL_KEYDOWN &&
                    (ev.key.keysym.sym == SDLK_F12 ||
                     ((ev.key.keysym.mod & KMOD_GUI) && ev.key.keysym.sym == SDLK_g))) {
                    SDL_SetRelativeMouseMode(SDL_GetRelativeMouseMode() ? SDL_FALSE : SDL_TRUE);
                    break;
                }
                uint8_t xt = sdl_to_xt_scancode(ev.key.keysym.scancode);
                if (xt != 0) {
                    const bool down = (ev.type == SDL_KEYDOWN);
                    uint8_t ascii = down ? sdl_to_ascii(ev.key.keysym.sym) : 0;
                    push_xt_key_locked(xt, down, ascii);
                }
                break;
            }
            case SDL_CONTROLLERBUTTONDOWN:
            case SDL_CONTROLLERBUTTONUP: {
                const bool down = (ev.type == SDL_CONTROLLERBUTTONDOWN);
                const auto btn = static_cast<SDL_GameControllerButton>(ev.cbutton.button);

                if (btn == SDL_CONTROLLER_BUTTON_BACK) {
                    select_held_ = down;
                    break;
                }

                // Handheld hotkey combos while holding Select / Back
                if (select_held_ && down) {
                    if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) { actions.cycle_upscaler = true; break; }
                    if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)  { actions.cycle_aspect = true; break; }
                    if (btn == SDL_CONTROLLER_BUTTON_Y)             { actions.toggle_animated_cockpit = true; break; }
                    if (btn == SDL_CONTROLLER_BUTTON_X)             { actions.toggle_frame_blend = true; break; }
                    if (btn == SDL_CONTROLLER_BUTTON_START)         { push_xt_key_locked(0x01, true, 0x1B); break; }
                }

                // Track D-pad state for both racing (steering) and menus (virtual mouse cursor)
                if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)    dpad_up_held_ = down;
                if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  dpad_down_held_ = down;
                if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  dpad_left_held_ = down;
                if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) dpad_right_held_ = down;

                if (in_race) {
                    // RG Rotate / D-pad-only racing controls:
                    // D-pad Left/Right = steer, R1 = throttle, L1 = brake, A = shift up, Start = pause
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)       push_xt_key_locked(0x33, down);
                    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) push_xt_key_locked(0x34, down);
                    else if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) push_xt_key_locked(0x1E, down);
                    else if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)  push_xt_key_locked(0x2C, down);
                    else if (btn == SDL_CONTROLLER_BUTTON_A)          push_xt_key_locked(0x39, down, ' ');
                    else if (btn == SDL_CONTROLLER_BUTTON_B)          push_xt_key_locked(0x01, down, 0x1B);
                    else if (btn == SDL_CONTROLLER_BUTTON_X)          push_xt_key_locked(0x2F, down, 'v'); // Camera view
                    else if (btn == SDL_CONTROLLER_BUTTON_START)      push_xt_key_locked(0x19, down, 'p'); // Pause
                } else {
                    // Menu navigation: A = Left Click, B = Right Click, Start = Enter
                    if (btn == SDL_CONTROLLER_BUTTON_A) {
                        push_mouse_button_locked(1u, down ? 0x0002u : 0x0004u, down);
                    } else if (btn == SDL_CONTROLLER_BUTTON_B) {
                        push_mouse_button_locked(2u, down ? 0x0008u : 0x0010u, down);
                    } else if (btn == SDL_CONTROLLER_BUTTON_START) {
                        push_xt_key_locked(0x1C, down, 0x0D);
                    }
                }
                break;
            }
            case SDL_CONTROLLERAXISMOTION: {
                // Also allow analog R2/L2 triggers to act as digital throttle/brake in race
                if (in_race) {
                    if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                        const bool pressed = (ev.caxis.value > 8000);
                        if (pressed != trigger_r_held_) {
                            trigger_r_held_ = pressed;
                            push_xt_key_locked(0x1E, pressed);
                        }
                    } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
                        const bool pressed = (ev.caxis.value > 8000);
                        if (pressed != trigger_l_held_) {
                            trigger_l_held_ = pressed;
                            push_xt_key_locked(0x2C, pressed);
                        }
                    }
                }
                break;
            }
            case SDL_FINGERMOTION:
            case SDL_FINGERDOWN:
            case SDL_FINGERUP: {
                // Direct touchscreen support on Android (menus & pause dialogs)
                const int tx = std::clamp(static_cast<int>(ev.tfinger.x * screen_w), 0, static_cast<int>(screen_w) - 1);
                const int ty = std::clamp(static_cast<int>(ev.tfinger.y * screen_h), 0, static_cast<int>(screen_h) - 1);
                const int dx = tx - mouse_x_;
                const int dy = ty - mouse_y_;
                if (dx != 0 || dy != 0) {
                    push_mouse_delta_locked(dx, dy, screen_w, screen_h);
                }
                if (ev.type == SDL_FINGERDOWN) {
                    push_mouse_button_locked(1u, 0x0002u, true);
                } else if (ev.type == SDL_FINGERUP) {
                    push_mouse_button_locked(1u, 0x0004u, false);
                }
                break;
            }
            case SDL_MOUSEMOTION: {
                int nx = std::clamp(ev.motion.x, 0, static_cast<int>(screen_w) - 1);
                int ny = std::clamp(ev.motion.y, 0, static_cast<int>(screen_h) - 1);
                mickey_dx_ += ev.motion.xrel;
                mickey_dy_ += ev.motion.yrel;
                total_mickey_x_ += ev.motion.xrel;
                total_mickey_y_ += ev.motion.yrel;
                mouse_x_ = std::clamp(nx, mouse_min_x_, mouse_max_x_);
                mouse_y_ = std::clamp(ny, mouse_min_y_, mouse_max_y_);
                MouseEvent mov{
                    0x0001u,
                    mouse_buttons_,
                    static_cast<int16_t>(mouse_x_),
                    static_cast<int16_t>(mouse_y_),
                    static_cast<int16_t>(total_mickey_x_),
                    static_cast<int16_t>(total_mickey_y_),
                };
                if (!mouse_event_queue_.empty() && mouse_event_queue_.back().condition_mask == 0x0001u) {
                    mouse_event_queue_.back() = mov;
                } else {
                    mouse_event_queue_.push_back(mov);
                }
                break;
            }
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP: {
#ifndef __ANDROID__
                if (ev.type == SDL_MOUSEBUTTONDOWN && !SDL_GetRelativeMouseMode()) {
                    SDL_SetRelativeMouseMode(SDL_TRUE);
                }
#endif
                uint16_t mask = 0;
                uint16_t cond = 0;
                const bool down = (ev.type == SDL_MOUSEBUTTONDOWN);
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    mask = 1u;
                    cond = down ? 0x0002u : 0x0004u;
                } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                    mask = 2u;
                    cond = down ? 0x0008u : 0x0010u;
                } else if (ev.button.button == SDL_BUTTON_MIDDLE) {
                    mask = 4u;
                    cond = down ? 0x0020u : 0x0040u;
                }
                push_mouse_button_locked(mask, cond, down);
                break;
            }
            case SDL_CONTROLLERDEVICEADDED: {
                if (!controller_ && SDL_IsGameController(ev.cdevice.which)) {
                    controller_ = SDL_GameControllerOpen(ev.cdevice.which);
                    if (controller_) {
                        std::printf("[INPUT] Connected GameController: %s\n",
                                    SDL_GameControllerName(controller_));
                    }
                }
                break;
            }
            case SDL_CONTROLLERDEVICEREMOVED: {
                if (controller_) {
                    SDL_Joystick* joy = SDL_GameControllerGetJoystick(controller_);
                    if (joy && SDL_JoystickInstanceID(joy) == ev.cdevice.which) {
                        SDL_GameControllerClose(controller_);
                        controller_ = nullptr;
                        std::printf("[INPUT] Disconnected GameController\n");
                    }
                }
                break;
            }
            default:
                break;
        }
    }

    // Smooth 60 Hz D-pad virtual mouse cursor when navigating GP2 menus on handhelds (RG Rotate)
    if (!in_race && (dpad_up_held_ || dpad_down_held_ || dpad_left_held_ || dpad_right_held_)) {
        const uint32_t now_ms = SDL_GetTicks();
        if (now_ms - last_dpad_mouse_ms_ >= 16) {
            last_dpad_mouse_ms_ = now_ms;
            std::lock_guard<std::mutex> lock(mtx_);
            const int dx = (dpad_right_held_ ? 6 : 0) - (dpad_left_held_ ? 6 : 0);
            const int dy = (dpad_down_held_ ? 6 : 0) - (dpad_up_held_ ? 6 : 0);
            push_mouse_delta_locked(dx, dy, screen_w, screen_h);
        }
    }

    return actions;
}

bool InputSystem::has_scancode() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return !scancode_queue_.empty();
}

uint8_t InputSystem::peek_scancode() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return scancode_queue_.empty() ? last_scancode_ : scancode_queue_.front();
}

uint8_t InputSystem::pop_scancode() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (scancode_queue_.empty()) return last_scancode_;
    uint8_t v = scancode_queue_.front();
    scancode_queue_.pop_front();
    last_scancode_ = v;
    return v;
}

uint8_t InputSystem::last_scancode() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return last_scancode_;
}

bool InputSystem::has_bios_key() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return !bios_key_queue_.empty();
}

uint16_t InputSystem::peek_bios_key() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return bios_key_queue_.empty() ? 0 : bios_key_queue_.front();
}

uint16_t InputSystem::pop_bios_key() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (bios_key_queue_.empty()) return 0;
    uint16_t v = bios_key_queue_.front();
    bios_key_queue_.pop_front();
    return v;
}

void InputSystem::set_mouse_bounds(int min_x, int max_x, int min_y, int max_y) {
    std::lock_guard<std::mutex> lock(mtx_);
    mouse_min_x_ = min_x;
    mouse_max_x_ = max_x;
    mouse_min_y_ = min_y;
    mouse_max_y_ = max_y;
    mouse_x_ = std::clamp(mouse_x_, mouse_min_x_, mouse_max_x_);
    mouse_y_ = std::clamp(mouse_y_, mouse_min_y_, mouse_max_y_);
}

void InputSystem::set_mouse_pos(int x, int y) {
    std::lock_guard<std::mutex> lock(mtx_);
    mouse_x_ = std::clamp(x, mouse_min_x_, mouse_max_x_);
    mouse_y_ = std::clamp(y, mouse_min_y_, mouse_max_y_);
}

void InputSystem::set_mouse_callback(uint16_t mask, uint16_t sel, uint32_t off) {
    std::lock_guard<std::mutex> lock(mtx_);
    mouse_cb_ = {mask, sel, off};
}

MouseCallback InputSystem::mouse_callback() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return mouse_cb_;
}

bool InputSystem::has_mouse_event() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return !mouse_event_queue_.empty();
}

MouseEvent InputSystem::pop_mouse_event() {
    std::lock_guard<std::mutex> lock(mtx_);
    MouseEvent ev = mouse_event_queue_.front();
    mouse_event_queue_.pop_front();
    return ev;
}

int InputSystem::mouse_x() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return mouse_x_;
}

int InputSystem::mouse_y() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return mouse_y_;
}

uint16_t InputSystem::mouse_buttons() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return mouse_buttons_;
}

void InputSystem::consume_mickeys(int16_t& dx, int16_t& dy) {
    std::lock_guard<std::mutex> lock(mtx_);
    dx = static_cast<int16_t>(std::clamp(mickey_dx_, -32768, 32767));
    dy = static_cast<int16_t>(std::clamp(mickey_dy_, -32768, 32767));
    mickey_dx_ = 0;
    mickey_dy_ = 0;
}

} // namespace gp2
