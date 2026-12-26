#pragma once

#include "cockpit.hpp"
#include "config.hpp"

#include <cstdint>
#include <deque>
#include <mutex>
#include <SDL.h>

namespace gp2 {

struct InputConfig {
    ControlProfile controls = ControlProfile::Classic;
    float steering_deadzone = 0.08f;
    float steering_sensitivity = 1.0f;
};

struct KeyEvent {
    uint8_t scancode = 0; // XT Set 1 scancode (with bit 7 set for key-up)
    uint8_t ascii = 0;    // ASCII character (0 for special keys / key-up)
    bool pressed = false;
};

struct MouseEvent {
    uint16_t condition_mask = 0; // INT 33h AX=000Ch condition bits
    uint16_t buttons = 0;
    int16_t x = 0;
    int16_t y = 0;
    int16_t total_mickey_x = 0;
    int16_t total_mickey_y = 0;
};

struct MouseCallback {
    uint16_t mask = 0;
    uint16_t selector = 0;
    uint32_t offset = 0;
};

struct HostActions {
    bool quit = false;
    bool toggle_fullscreen = false;
    bool cycle_aspect = false;
    bool toggle_frame_blend = false;
    bool toggle_animated_cockpit = false;
    bool cycle_upscaler = false;
};

class InputSystem {
public:
    explicit InputSystem(InputConfig cfg = {});
    ~InputSystem();

    // Polls SDL2 events; returns host actions (quit, fullscreen, aspect ratio, frame blend, cockpit, upscaler).
    HostActions poll_sdl_events(uint16_t screen_w, uint16_t screen_h, bool in_race = false);

    // PC Gameport (port 0x0201) mapped from SDL2 GameController / wheel
    void gameport_trigger();
    uint8_t gameport_read();

    // Live steering/pedal telemetry for animated cockpit overlay
    DrivingTelemetry driving_telemetry(bool in_race) const;

    // Keyboard port 0x60 / 0x64
    bool has_scancode() const;
    uint8_t peek_scancode() const;
    uint8_t pop_scancode();
    uint8_t last_scancode() const;

    // BIOS INT 16h key buffer
    bool has_bios_key() const;
    uint16_t peek_bios_key() const;
    uint16_t pop_bios_key();

    // Mouse state & INT 33h AX=000Ch callback
    void set_mouse_bounds(int min_x, int max_x, int min_y, int max_y);
    void set_mouse_pos(int x, int y);
    void set_mouse_callback(uint16_t mask, uint16_t sel, uint32_t off);
    MouseCallback mouse_callback() const;
    bool has_mouse_event() const;
    MouseEvent pop_mouse_event();

    int mouse_x() const;
    int mouse_y() const;
    uint16_t mouse_buttons() const;
    void consume_mickeys(int16_t& dx, int16_t& dy);

private:
    uint8_t sdl_to_xt_scancode(SDL_Scancode sc) const;
    static uint8_t sdl_to_ascii(SDL_Keycode sym);
    void push_xt_key_locked(uint8_t xt, bool down, uint8_t ascii = 0);
    void push_mouse_delta_locked(int dx, int dy, uint16_t screen_w, uint16_t screen_h);
    void push_mouse_button_locked(uint16_t mask, uint16_t cond, bool down);

    InputConfig cfg_{};
    mutable std::mutex mtx_;
    std::deque<uint8_t> scancode_queue_;
    std::deque<uint16_t> bios_key_queue_; // (scancode << 8) | ascii
    std::deque<MouseEvent> mouse_event_queue_;
    MouseCallback mouse_cb_{};
    uint8_t last_scancode_ = 0;

    int mouse_x_ = 320;
    int mouse_y_ = 240;
    int mouse_min_x_ = 0;
    int mouse_max_x_ = 639;
    int mouse_min_y_ = 0;
    int mouse_max_y_ = 479;
    int mickey_dx_ = 0;
    int mickey_dy_ = 0;
    int total_mickey_x_ = 0;
    int total_mickey_y_ = 0;
    uint16_t mouse_buttons_ = 0;

    // SDL2 GameController -> PC Gameport 0x201 state
    SDL_GameController* controller_ = nullptr;
    uint32_t gp_axis_countdown_[4]{0, 0, 0, 0};
    uint8_t gp_buttons_ = 0; // Active-high internal; inverted to active-low on port 0x201

    // Live keyboard / handheld driving states (post-profile mapping) for animated cockpit
    bool steer_left_held_ = false;
    bool steer_right_held_ = false;
    bool throttle_held_ = false;
    bool brake_held_ = false;

    // Handheld D-pad / shoulder-button state (e.g. RG Rotate with no analog sticks)
    bool dpad_up_held_ = false;
    bool dpad_down_held_ = false;
    bool dpad_left_held_ = false;
    bool dpad_right_held_ = false;
    bool select_held_ = false;
    bool trigger_r_held_ = false;
    bool trigger_l_held_ = false;
    uint32_t last_dpad_mouse_ms_ = 0;
};

} // namespace gp2
