#pragma once
#include <string>
#include <cstdint>
#include <vector>

namespace kw {
struct KeyEvent {
    unsigned code = 0;
    std::string key, text;
    bool shift = false, ctrl = false, alt = false, pressed = false, repeat = false;
    uint64_t timeUs=0;
    bool reordered=false;
};
// Numeric Linux input codes keep the decoder independently testable on macOS.
class KeyDecoder {
public:
    std::vector<KeyEvent> feed(unsigned type, unsigned code, int value);
    // evdev may split one SYN_REPORT across reads.
    void report(unsigned type,unsigned code,int value,uint64_t stamp,std::vector<KeyEvent>& out);
    void reset();
    bool dropped()const{return dropped_;}
    void numLock(bool enabled){num_lock_=enabled;}
private:
    std::vector<KeyEvent> report_;
    bool left_shift_=false, right_shift_=false, left_ctrl_=false, right_ctrl_=false;
    bool left_alt_=false, right_alt_=false, caps_=false, fn_=false,num_lock_=false, dropped_=false;
};
// Oasis reports the forward button as Linux KEY_PAGEUP in native portrait.
inline const char* oasisPage(unsigned code,unsigned rotation){
    if(code!=104&&code!=109)return nullptr;
    return ((code==104) != (rotation>=2))?"PageDown":"PageUp";
}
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
    std::vector<KeyEvent> process(int ready_fd,unsigned rotation=0);
    void attach();
    void invalidate(int fd);
    bool watch(int fd)const{return fd==notify_fd_;}
    bool connected() const { return input_fd_ >= 0; }
    const std::string& status() const { return status_; }
private:

    void detach();
    std::string selector_, status_;
    bool exclusive_;
    [[maybe_unused]] bool monotonic_=false;
    int input_fd_=-1, notify_fd_=-1, page_fd_=-1;
    KeyDecoder decoder_;
};
}
