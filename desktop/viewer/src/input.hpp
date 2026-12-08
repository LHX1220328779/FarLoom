// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SDL.h>
#include <Limelight.h>
#include <array>
#include <cstdint>
#include <string_view>

namespace viewer {
struct InputSink {
    virtual ~InputSink() = default;
    virtual int key(short, char, char, char) = 0;
    virtual int button(char, int) = 0;
    virtual int position(short, short, short, short) = 0;
    virtual int scroll(short, bool horizontal) = 0;
    virtual int text(std::string_view) = 0;
};
struct MoonlightInputSink final : InputSink {
    int key(short k, char a, char m, char f) override { return LiSendKeyboardEvent2(k, a, m, f); }
    int button(char a, int b) override { return LiSendMouseButtonEvent(a, b); }
    int position(short x, short y, short w, short h) override { return LiSendMousePositionEvent(x, y, w, h); }
    int scroll(short n, bool h) override { return h ? LiSendHighResHScrollEvent(n) : LiSendHighResScrollEvent(n); }
    int text(std::string_view s) override {return LiSendUtf8TextEvent(s.data(),static_cast<unsigned>(s.size()));}
};
struct Key { short code = 0; char extended = 0, flags = 0; };
Key mapKey(SDL_Scancode);
struct Viewport { int x, y, w, h; };
Viewport fitViewport(int windowWidth, int windowHeight, int videoWidth, int videoHeight);

// All methods run on the SDL/event thread. The wire generation is checked before
// calling these methods; no queued input or held state crosses process/session.
class Input {
public:
    Input(InputSink& sink, int width, int height) : sink_(sink), width_(width), height_(height) {}
    void setConnected(bool);
    void setReady(bool);
    void setFocused(bool);
    void setInhibited(bool);
    bool enabled() const { return connected_ && ready_ && focused_ && !inhibited_; }
    bool releaseAll();
    void quarantine(const Uint8* keyboard, int count, Uint32 buttons);
    bool key(const SDL_KeyboardEvent&);
    void setTextMode(bool);
    bool textMode() const {return textMode_;}
    void setComposing(bool v) {composing_=v;}
    bool text(std::string_view);
    bool button(const SDL_MouseButtonEvent&, Viewport);
    bool motion(const SDL_MouseMotionEvent&, Viewport);
    bool wheel(const SDL_MouseWheelEvent&);
    size_t heldCount() const;
    bool pointerHeld() const;
    bool releaseFailed() const { return releaseFailed_; }
private:
    bool position(int x, int y, Viewport, bool clamp);
    InputSink& sink_;
    int width_, height_;
    bool connected_ = false, ready_ = false, focused_ = false, inhibited_ = false;
    bool releaseFailed_ = false;
    bool textMode_=false, composing_=false;
    std::array<Key, SDL_NUM_SCANCODES> held_{};
    std::array<bool, SDL_NUM_SCANCODES> quarantineKeys_{};
    std::array<bool, 6> buttons_{}, quarantineButtons_{};
};
} // namespace viewer
