#pragma once
#include <string>
#include <vector>

namespace kw {
struct KeyEvent {
    unsigned code = 0;
    std::string key, text;
    bool shift = false, ctrl = false, alt = false, pressed = false, repeat = false;
};
// Numeric Linux input codes keep the decoder independently testable on macOS.
class KeyDecoder {
public:
    std::vector<KeyEvent> feed(unsigned type, unsigned code, int value);
    void reset();
private:
    bool left_shift_=false, right_shift_=false, left_ctrl_=false, right_ctrl_=false;
    bool left_alt_=false, right_alt_=false, caps_=false, fn_=false, dropped_=false;
};
struct KeyboardInfo { std::string name, path; };
class Keyboard {
public:
    explicit Keyboard(std::string selector, bool exclusive=true);
    ~Keyboard();
    Keyboard(const Keyboard&) = delete;
    Keyboard& operator=(const Keyboard&) = delete;
    static std::vector<KeyboardInfo> enumerate();
    // Includes the hotplug descriptor. Poll these with the application's other
    // descriptors and deadline; no heartbeat or reconnect timer is necessary.
    std::vector<int> descriptors() const;
    std::vector<KeyEvent> process(int ready_fd);
    bool connected() const { return input_fd_ >= 0; }
    const std::string& status() const { return status_; }
private:
    void attach();
    void detach();
    std::string selector_, exact_name_, status_;
    bool exclusive_;
    int input_fd_=-1, notify_fd_=-1;
    KeyDecoder decoder_;
};
}
