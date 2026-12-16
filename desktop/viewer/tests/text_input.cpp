// SPDX-License-Identifier: GPL-3.0-or-later
#include "input.hpp"
#include <Input.h>
#include <arpa/inet.h>
#include <endian.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
extern int AppVersionQuad[4];
int extractVersionQuadFromString(const char*, int*);
int initializeInputStream();
int startInputStream();
int stopInputStream();
void destroyInputStream();
}

namespace {
// Only the input thread writes these. Inspect after stopInputStream joins it.
std::vector<std::string> events;
int flushes, polls;
std::vector<int> sleeps;
bool lastTextHasMore;

void check(bool ok, const char* reason) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", reason);
        std::abort();
    }
}

void run(bool sunshine) {
    events.clear();
    sleeps.clear();
    flushes = polls = 0;
    check(extractVersionQuadFromString(sunshine ? "7.1.431.-1" : "7.1.431.0", AppVersionQuad) == 0, "version");
    check(initializeInputStream() == 0 && startInputStream() == 0, "start sender");
    viewer::MoonlightInputSink sink;
    viewer::Input input(sink, 1920, 1080);
    input.setConnected(true);
    input.setReady(true);
    input.setFocused(true);
    input.setTextMode(true);
    auto key = [&](SDL_Scancode sc, bool down) {
        SDL_KeyboardEvent e{};
        e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        e.keysym.scancode = sc;
        if (sc == SDL_SCANCODE_C) {
            e.keysym.sym = SDLK_c;
            e.keysym.mod = KMOD_LCTRL;
        }
        check(input.key(e), "key enqueue");
    };
    key(SDL_SCANCODE_LCTRL, true);
    key(SDL_SCANCODE_C, true);
    // A commit releases C before Ctrl. The physical ups must not duplicate them.
    check(input.text(u8"中文éA🌕"), "commit");
    key(SDL_SCANCODE_C, false);
    key(SDL_SCANCODE_LCTRL, false);
    if (sunshine) {
        // A four-byte character cannot fit in the two bytes left in packet one.
        check(input.text(u8"一二三四五六七八九十🌕文") && input.text(u8"继续"), "burst");
    }
    key(SDL_SCANCODE_RETURN, true);
    key(SDL_SCANCODE_RETURN, false);
    check(input.heldCount() == 0 && !input.releaseFailed(), "release state");
    check(stopInputStream() == 0, "drain sender");
    destroyInputStream();

    std::vector<std::string> expected{"+162", "+67", "-67", "-162"};
    if (sunshine) {
        expected.insert(expected.end(), {u8"中文éA🌕", u8"一二三四五六七八九十", u8"🌕文", u8"继续"});
        check(!flushes && !polls && sleeps.empty(), "unexpected Sunshine compatibility wait");
    } else {
        expected.insert(expected.end(), {u8"中", u8"文", u8"é", "A", u8"🌕"});
        check(flushes == 1 && polls == 1 && sleeps == std::vector<int>{50}, "GFE compatibility wait");
    }
    expected.insert(expected.end(), {"+13", "-13"});
    check(events == expected && !lastTextHasMore, "packet order, content or final flush");
}
} // namespace

extern "C" void __wrap_flushInputOnControlStream() { ++flushes; }
extern "C" bool __wrap_isControlDataInTransit() { ++polls; return false; }
extern "C" void __wrap_PltSleepMs(int ms) { sleeps.push_back(ms); }
extern "C" int __wrap_sendInputPacketOnControlStream(unsigned char* data, int length, uint8_t channel,
                                                    uint32_t flags, bool moreData) {
    NV_INPUT_HEADER header;
    check(length >= int(sizeof(header)), "short header");
    std::memcpy(&header, data, sizeof(header));
    check(ntohl(header.size) + sizeof(header.size) == size_t(length), "payload size");
    const auto magic = le32toh(header.magic);
    if (magic == ENABLE_HAPTICS_MAGIC) return 0;
    // ENet reliable flag and Moonlight keyboard channel (GFE remaps to 0 later).
    check(flags == 1 && (AppVersionQuad[3] >= 0 || channel == 2), "reliable keyboard channel");
    if (magic == UTF8_TEXT_EVENT_MAGIC) {
        events.emplace_back(reinterpret_cast<char*>(data) + sizeof(header), length - sizeof(header));
        lastTextHasMore = moreData;
    } else {
        NV_KEYBOARD_PACKET packet;
        check(length == sizeof(packet) && (magic == KEY_DOWN_EVENT_MAGIC || magic == KEY_UP_EVENT_MAGIC), "key packet");
        std::memcpy(&packet, data, sizeof(packet));
        const auto vk = le16toh(packet.keyCode) & 0xff;
        if (vk == 'C') check(bool(packet.modifiers & MODIFIER_CTRL) == (magic == KEY_DOWN_EVENT_MAGIC), "Ctrl+C");
        events.push_back((magic == KEY_DOWN_EVENT_MAGIC ? "+" : "-") + std::to_string(vk));
    }
    return 0;
}

int main() {
    run(true);
    run(false);
}
