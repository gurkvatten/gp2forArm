#pragma once

#include <cstdint>
#include <deque>
#include <SDL.h>

namespace gp2 {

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

class InputSystem {
public:
    // Polls SDL2 events; returns false if user requested quit.
    bool poll_sdl_events(uint16_t screen_w, uint16_t screen_h);

    // Keyboard port 0x60 / 0x64
    bool has_scancode() const { return !scancode_queue_.empty(); }
    uint8_t peek_scancode() const;
    uint8_t pop_scancode();
    uint8_t last_scancode() const { return last_scancode_; }

    // BIOS INT 16h key buffer
    bool has_bios_key() const { return !bios_key_queue_.empty(); }
    uint16_t peek_bios_key() const;
    uint16_t pop_bios_key();

    // Mouse state & INT 33h AX=000Ch callback
    void set_mouse_bounds(int min_x, int max_x, int min_y, int max_y);
    void set_mouse_pos(int x, int y);
    void set_mouse_callback(uint16_t mask, uint16_t sel, uint32_t off);
    const MouseCallback& mouse_callback() const { return mouse_cb_; }
    bool has_mouse_event() const { return !mouse_event_queue_.empty(); }
    MouseEvent pop_mouse_event();

    int mouse_x() const { return mouse_x_; }
    int mouse_y() const { return mouse_y_; }
    uint16_t mouse_buttons() const { return mouse_buttons_; }
    void consume_mickeys(int16_t& dx, int16_t& dy);

private:
    static uint8_t sdl_to_xt_scancode(SDL_Scancode sc);
    static uint8_t sdl_to_ascii(SDL_Keycode sym);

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
};

} // namespace gp2
