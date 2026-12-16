// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <SDL.h>
#include <memory>

namespace viewer {
// The native launcher optionally supplies an owned X11 container. SDL keeps
// ownership of its window, renderer and input events in both launch modes.
class X11Surface {
public:
    explicit X11Surface(SDL_Window*);
    ~X11Surface();
    void show();
    void focus_from_pointer();
    bool refresh();

private:
    struct Connection;
    std::unique_ptr<Connection> connection_;
    SDL_Window* window_;
};
}
