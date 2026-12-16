// SPDX-License-Identifier: GPL-3.0-or-later
// Physical scancode-to-Windows-VK mapping follows Moonlight Qt v6.2.0
// app/streaming/input/keyboard.cpp (GPL-3.0); no Qt code/types are linked.
#include "input.hpp"
#include "text.hpp"
#include <algorithm>
#include <cmath>

namespace viewer {
Key mapKey(SDL_Scancode sc) {
    int vk = 0; char ext = 0, flags = 0;
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) vk = 0x41 + sc - SDL_SCANCODE_A;
    else if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) vk = 0x31 + sc - SDL_SCANCODE_1;
    else if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) vk = 0x70 + sc - SDL_SCANCODE_F1;
    else if (sc >= SDL_SCANCODE_F13 && sc <= SDL_SCANCODE_F24) vk = 0x7c + sc - SDL_SCANCODE_F13;
    else if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) vk = 0x61 + sc - SDL_SCANCODE_KP_1;
    else switch (sc) {
    case SDL_SCANCODE_0: vk=0x30; break;
    case SDL_SCANCODE_BACKSPACE: vk=0x08; break;
    case SDL_SCANCODE_TAB: vk=0x09; break;
    case SDL_SCANCODE_CLEAR: vk=0x0c; break;
    case SDL_SCANCODE_KP_ENTER: ext=MODIFIER_EXTENDED; [[fallthrough]];
    case SDL_SCANCODE_RETURN: vk=0x0d; break;
    case SDL_SCANCODE_PAUSE: vk=0x13; break;
    case SDL_SCANCODE_CAPSLOCK: vk=0x14; break;
    case SDL_SCANCODE_ESCAPE: vk=0x1b; break;
    case SDL_SCANCODE_SPACE: vk=0x20; break;
    case SDL_SCANCODE_PAGEUP: vk=0x21; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_PAGEDOWN: vk=0x22; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_END: vk=0x23; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_HOME: vk=0x24; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_LEFT: vk=0x25; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_UP: vk=0x26; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_RIGHT: vk=0x27; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_DOWN: vk=0x28; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_PRINTSCREEN: vk=0x2c; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_INSERT: vk=0x2d; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_DELETE: vk=0x2e; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_KP_0: vk=0x60; break;
    case SDL_SCANCODE_KP_MULTIPLY: vk=0x6a; break;
    case SDL_SCANCODE_KP_PLUS: vk=0x6b; break;
    case SDL_SCANCODE_KP_COMMA: vk=0x6c; break;
    case SDL_SCANCODE_KP_MINUS: vk=0x6d; break;
    case SDL_SCANCODE_KP_PERIOD: vk=0x6e; break;
    case SDL_SCANCODE_KP_DIVIDE: vk=0x6f; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_NUMLOCKCLEAR: vk=0x90; break;
    case SDL_SCANCODE_SCROLLLOCK: vk=0x91; break;
    case SDL_SCANCODE_LSHIFT: vk=0xa0; break;
    case SDL_SCANCODE_RSHIFT: vk=0xa1; break;
    case SDL_SCANCODE_LCTRL: vk=0xa2; break;
    case SDL_SCANCODE_RCTRL: vk=0xa3; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_LALT: vk=0xa4; break;
    case SDL_SCANCODE_RALT: vk=0xa5; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_APPLICATION: vk=0x5d; ext=MODIFIER_EXTENDED; break;
    case SDL_SCANCODE_SEMICOLON: vk=0xba; break;
    case SDL_SCANCODE_EQUALS: vk=0xbb; break;
    case SDL_SCANCODE_COMMA: vk=0xbc; break;
    case SDL_SCANCODE_MINUS: vk=0xbd; break;
    case SDL_SCANCODE_PERIOD: vk=0xbe; break;
    case SDL_SCANCODE_SLASH: vk=0xbf; break;
    case SDL_SCANCODE_GRAVE: vk=0xc0; break;
    case SDL_SCANCODE_LEFTBRACKET: vk=0xdb; break;
    case SDL_SCANCODE_INTERNATIONAL3: flags=SS_KBE_FLAG_NON_NORMALIZED; [[fallthrough]];
    case SDL_SCANCODE_BACKSLASH: vk=0xdc; break;
    case SDL_SCANCODE_RIGHTBRACKET: vk=0xdd; break;
    case SDL_SCANCODE_APOSTROPHE: vk=0xde; break;
    case SDL_SCANCODE_INTERNATIONAL1: flags=SS_KBE_FLAG_NON_NORMALIZED; [[fallthrough]];
    case SDL_SCANCODE_NONUSBACKSLASH: vk=0xe2; break;
    // GUI/system keys stay with the desktop; system capture is a reported gap.
    default: return {};
    }
    return {short(vk | 0x8000), ext, flags};
}
Viewport fitViewport(int ww, int wh, int vw, int vh) {
    if (ww <= 0 || wh <= 0 || vw <= 0 || vh <= 0) return {0,0,0,0};
    const double ratio = std::min(double(ww)/vw, double(wh)/vh);
    const int w = std::max(1, int(vw * ratio)), h = std::max(1, int(vh * ratio));
    return {(ww-w)/2, (wh-h)/2, w, h};
}
void Input::setConnected(bool v) { if (!v) releaseAll(); connected_=v; }
void Input::setReady(bool v) { if (!v) releaseAll(); ready_=v; }
void Input::setFocused(bool v) { if (!v) {releaseAll(); composing_=false;} focused_=v; }
void Input::setInhibited(bool v) { if (v) releaseAll(); inhibited_=v; }
bool Input::releaseAll() {
    bool ok = true;
    // Release ordinary keys before modifiers; never attach currently held
    // modifier bits to releases (which could reintroduce a remote modifier).
    for (int modifiers = 0; modifiers <= 1; ++modifiers) for (size_t i=0; i<held_.size(); ++i) {
        auto& k = held_[i]; const unsigned vk = unsigned(uint16_t(k.code)) & 0xff;
        if (k.code && int(vk>=0xa0 && vk<=0xa5) == modifiers) {
            if (connected_ && sink_.key(k.code, KEY_ACTION_UP, k.extended, k.flags) != 0) ok=false;
            quarantineKeys_[i]=true; k={};
        }
    }
    for (int b=1; b<=5; ++b) if (buttons_[size_t(b)]) {
        if (connected_ && sink_.button(BUTTON_ACTION_RELEASE, b) != 0) ok=false;
        quarantineButtons_[size_t(b)]=true; buttons_[size_t(b)]=false;
    }
    if (!ok) releaseFailed_=true;
    return ok;
}
void Input::quarantine(const Uint8* keys, int count, Uint32 buttons) {
    // The caller is about to discard queued input, including pending key-ups.
    // Release first even for redundant unpause/focus controls, so that such a
    // barrier cannot discard the only release of a key already sent remotely.
    releaseAll();
    for (int i=0; i<std::min(count, int(quarantineKeys_.size())); ++i) quarantineKeys_[size_t(i)]=keys[i]!=0;
    const int sdl[] = {0, SDL_BUTTON_LEFT, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT, SDL_BUTTON_X1, SDL_BUTTON_X2};
    for (int b=1; b<=5; ++b) quarantineButtons_[size_t(b)]=(buttons & SDL_BUTTON(sdl[b]))!=0;
}
bool Input::key(const SDL_KeyboardEvent& e) {
    const int sc = e.keysym.scancode;
    if (sc <= 0 || sc >= SDL_NUM_SCANCODES) return true;
    auto& held = held_[size_t(sc)]; auto& blocked = quarantineKeys_[size_t(sc)];
    if (e.type == SDL_KEYUP) {
        blocked=false;
        if (!held.code) return true;
        const auto k = held; held={};
        return !connected_ || sink_.key(k.code, KEY_ACTION_UP, k.extended, k.flags) == 0;
    }
    if (!enabled() || blocked || e.repeat || held.code || (e.keysym.mod & KMOD_GUI)) return true;
    if(textMode_) {
        const bool printable=(e.keysym.sym>=32 && e.keysym.sym<127) ||
            (sc>=SDL_SCANCODE_KP_1 && sc<=SDL_SCANCODE_KP_PERIOD);
        const bool shortcut=(e.keysym.mod&(KMOD_CTRL|KMOD_ALT)) && !(e.keysym.mod&(KMOD_MODE|KMOD_RALT));
        // SDL owns preedit, candidate selection, dead keys and committed text.
        // Never send both the physical printable key and its TEXTINPUT commit.
        if(composing_ || (printable && !shortcut) || sc==SDL_SCANCODE_RALT) return true;
    }
    auto k=mapKey(e.keysym.scancode);
    if (!k.code) return true;
    // Derive modifiers only from keys this generation actually sent. A local
    // held/quarantined Ctrl must not leak through SDL's global modifier state.
    char mods = k.extended;
    if (held_[SDL_SCANCODE_LSHIFT].code || held_[SDL_SCANCODE_RSHIFT].code) mods |= MODIFIER_SHIFT;
    if (held_[SDL_SCANCODE_LCTRL].code || held_[SDL_SCANCODE_RCTRL].code) mods |= MODIFIER_CTRL;
    if (held_[SDL_SCANCODE_LALT].code || held_[SDL_SCANCODE_RALT].code) mods |= MODIFIER_ALT;
    held=k; // Retain even on a send error, so teardown still attempts key-up.
    return sink_.key(k.code, KEY_ACTION_DOWN, mods, k.flags) == 0;
}
void Input::setTextMode(bool value) {releaseAll(); textMode_=value; composing_=false;}
bool Input::text(std::string_view value) {
    if(!enabled() || !farloom_text::valid(value,4096,false)) return false;
    if(!releaseAll()) return false;
    // Queue the whole commit after releases. Moonlight splits it at code point boundaries.
    return sink_.text(value)==0;
}
bool Input::position(int x, int y, Viewport v, bool clamp) {
    if (v.w<=0 || v.h<=0) return true;
    if (!clamp && (x<v.x || y<v.y || x>=v.x+v.w || y>=v.y+v.h)) return true;
    // Map the center of the displayed pixel, including when downscaling.
    const auto axis=[](int pixel,int view,int source) {
        return short((2LL*std::clamp(pixel,0,view-1)+1)*source/(2LL*view));
    };
    // Common-C subtracts one from each reference extent on the wire. Sunshine
    // divides by that field, multiplies by the full stream size and rounds.
    // Send the full extent so 1:1 input can reach every pixel, including center.
    return sink_.position(axis(x-v.x,v.w,width_),axis(y-v.y,v.h,height_),
                          short(width_+1),short(height_+1)) == 0;
}
bool Input::button(const SDL_MouseButtonEvent& e, Viewport v) {
    const int b = e.button==SDL_BUTTON_LEFT ? BUTTON_LEFT : e.button==SDL_BUTTON_MIDDLE ? BUTTON_MIDDLE :
        e.button==SDL_BUTTON_RIGHT ? BUTTON_RIGHT : e.button==SDL_BUTTON_X1 ? BUTTON_X1 : e.button==SDL_BUTTON_X2 ? BUTTON_X2 : 0;
    if (!b) return true;
    if (e.type==SDL_MOUSEBUTTONUP) {
        quarantineButtons_[size_t(b)]=false;
        if (!buttons_[size_t(b)]) return true;
        buttons_[size_t(b)]=false;
        return !connected_ || sink_.button(BUTTON_ACTION_RELEASE,b)==0;
    }
    if (!enabled() || quarantineButtons_[size_t(b)] || buttons_[size_t(b)] || v.w<=0 || v.h<=0 ||
        e.x<v.x || e.y<v.y || e.x>=v.x+v.w || e.y>=v.y+v.h) return true;
    if (!position(e.x,e.y,v,false)) return false;
    buttons_[size_t(b)]=true;
    return sink_.button(BUTTON_ACTION_PRESS,b)==0;
}
bool Input::motion(const SDL_MouseMotionEvent& e, Viewport v) {
    if (!enabled()) return true;
    const bool dragging = std::any_of(buttons_.begin(),buttons_.end(),[](bool b){return b;});
    return position(e.x,e.y,v,dragging);
}
bool Input::wheel(const SDL_MouseWheelEvent& e) {
    if (!enabled()) return true;
    const int sign = e.direction==SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
    const auto y=short(std::clamp(e.preciseY*120.0f*sign,-32767.0f,32767.0f));
    const auto x=short(std::clamp(e.preciseX*120.0f*sign,-32767.0f,32767.0f));
    return (!y || sink_.scroll(y,false)==0) && (!x || sink_.scroll(x,true)==0);
}
size_t Input::heldCount() const {
    return size_t(std::count_if(held_.begin(),held_.end(),[](Key k){return k.code!=0;}))+
           size_t(std::count(buttons_.begin(),buttons_.end(),true));
}
bool Input::pointerHeld() const {
    return std::any_of(buttons_.begin(),buttons_.end(),[](bool b){return b;});
}
} // namespace viewer
