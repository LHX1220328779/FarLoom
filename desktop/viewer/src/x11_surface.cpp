// SPDX-License-Identifier: GPL-3.0-or-later
#include "x11_surface.hpp"
#include <SDL_syswm.h>
#include <charconv>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <xcb/xcb.h>

namespace viewer {
struct X11Surface::Connection {
    xcb_connection_t* display = xcb_connect(nullptr, nullptr);
    xcb_window_t child = 0;
    xcb_window_t owner = 0;
    ~Connection() { if (display) xcb_disconnect(display); }
};

X11Surface::X11Surface(SDL_Window* window) : window_(window) {
    const char* id = std::getenv("FARLOOM_VIEWER_X11_PARENT");
    if (!id) return;
    const std::string_view value(id);
    xcb_window_t parent = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), parent);

    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || !parent ||
        !SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_X11)
        throw std::runtime_error("The video container requires X11");

    connection_ = std::make_unique<Connection>();
    auto* display = connection_->display;
    const uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    const auto listen = xcb_change_window_attributes_checked(display, parent, XCB_CW_EVENT_MASK, &mask);
    const auto geometry = xcb_get_geometry(display, parent);
    const auto tree = xcb_query_tree(display, parent);
    auto* error = xcb_request_check(display, listen);
    auto* rect = xcb_get_geometry_reply(display, geometry, nullptr);
    auto* hierarchy = xcb_query_tree_reply(display, tree, nullptr);
    const bool ready = !error && rect && hierarchy && hierarchy->parent &&
        hierarchy->parent != hierarchy->root && !xcb_connection_has_error(display);
    if (ready) {
        connection_->owner = hierarchy->parent;
        SDL_SetWindowSize(window, rect->width, rect->height);
    }
    std::free(error);
    std::free(rect);
    std::free(hierarchy);
    if (!ready) throw std::runtime_error("The video container is unavailable");

    connection_->child = static_cast<xcb_window_t>(info.info.x11.window);
    error = xcb_request_check(display, xcb_reparent_window_checked(display, connection_->child, parent, 0, 0));
    if (error) {
        std::free(error);
        throw std::runtime_error("The video window could not be attached");
    }
}

X11Surface::~X11Surface() = default;

void X11Surface::show() {
    if (!connection_) {
        SDL_ShowWindow(window_);
        return;
    }
    // The container remains hidden until the shell receives the first present.
    // Mapping a child directly avoids SDL asking X11 to focus it while hidden.
    xcb_map_window(connection_->display, connection_->child);
    xcb_flush(connection_->display);
}

void X11Surface::focus_from_pointer() {
    if (!connection_) return;
    auto* display = connection_->display;
    auto* current = xcb_get_input_focus_reply(display, xcb_get_input_focus(display), nullptr);
    // The desktop keeps ownership of which application is active. Moving into
    // the video only transfers keyboard focus inside the already focused shell.
    bool ownerFocused = current && current->focus == connection_->owner;
    // Under a window manager GTK may focus its InputOnly child instead of
    // the toplevel. Only accept a direct focus proxy of this same shell.
    if (current && !ownerFocused && current->focus > XCB_INPUT_FOCUS_POINTER_ROOT &&
        current->focus != connection_->child) {
        const auto tree = xcb_query_tree(display, current->focus);
        const auto attributes = xcb_get_window_attributes(display, current->focus);
        auto* parent = xcb_query_tree_reply(display, tree, nullptr);
        auto* attr = xcb_get_window_attributes_reply(display, attributes, nullptr);
        ownerFocused = parent && parent->parent == connection_->owner && attr &&
                       attr->_class == XCB_WINDOW_CLASS_INPUT_ONLY;
        std::free(attr);
        std::free(parent);
    }
    if (ownerFocused) {
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
        xcb_set_input_focus(display, XCB_INPUT_FOCUS_PARENT, connection_->child, XCB_CURRENT_TIME);
        xcb_flush(display);
    }
    std::free(current);
}

bool X11Surface::refresh() {
    if (!connection_) return true;
    auto* display = connection_->display;
    int width = 0, height = 0;
    bool alive = true;
    while (auto* event = xcb_poll_for_event(display)) {
        const auto type = event->response_type & 0x7f;
        if (type == XCB_CONFIGURE_NOTIFY) {
            const auto* rect = reinterpret_cast<xcb_configure_notify_event_t*>(event);
            width = rect->width;
            height = rect->height;
        } else if (type == XCB_DESTROY_NOTIFY) {
            alive = false;
        }
        std::free(event);
    }
    if (alive && width && height) SDL_SetWindowSize(window_, width, height);
    return alive && !xcb_connection_has_error(display);
}
}
