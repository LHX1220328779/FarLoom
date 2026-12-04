// SPDX-License-Identifier: GPL-3.0-or-later
#include "touch_coordinate.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sys/uio.h>
#include <xcb/xcb.h>
#include <xcb/xcbext.h>
#include <X11/extensions/XI2proto.h>

namespace farloom::touch_input {
  std::optional<Matrix> matrix(Viewport viewport, int root_width, int root_height) {
    if (root_width <= 0 || root_height <= 0 ||
        viewport.width <= 0 || viewport.height <= 0 || viewport.x < 0 || viewport.y < 0 ||
        static_cast<std::int64_t>(viewport.x) + viewport.width > root_width ||
        static_cast<std::int64_t>(viewport.y) + viewport.height > root_height) {
      return std::nullopt;
    }
    return Matrix {static_cast<float>(viewport.width) / root_width, 0,
                   static_cast<float>(viewport.x) / root_width,
                   0, static_cast<float>(viewport.height) / root_height,
                   static_cast<float>(viewport.y) / root_height, 0, 0, 1};
  }

  std::optional<int> owned_device(const std::vector<std::string> &owned_nodes,
                                  const std::vector<DeviceNode> &devices) {
    if (owned_nodes.size() != 1) {
      return std::nullopt;
    }
    const auto &path = owned_nodes.front();
    constexpr auto prefix = "/dev/input/event";
    constexpr auto prefix_size = sizeof("/dev/input/event") - 1;
    if (path.compare(0, prefix_size, prefix) != 0 || path.size() == prefix_size ||
        !std::all_of(path.begin() + prefix_size, path.end(), [](char c) { return c >= '0' && c <= '9'; })) {
      return std::nullopt;
    }
    std::optional<int> found;
    for (const auto &device : devices) {
      if (device.path == path) {
        if (found || device.id <= 1 || device.id > 65535) {
          return std::nullopt;
        }
        found = device.id;
      }
    }
    return found;
  }

  namespace {
    struct Free {
      void operator()(void *pointer) const { std::free(pointer); }
    };
    template<class T>
    using Reply = std::unique_ptr<T, Free>;

    // XI2 wire structures come from the installed X.Org protocol headers.
    // Using checked XCB requests avoids Xlib's fatal default BadDevice handler
    // if an input device disappears between enumeration and property access.
    unsigned int request(xcb_connection_t *connection, void *header, std::size_t size,
                         std::uint8_t opcode, bool no_reply,
                         void *data = nullptr, std::size_t data_size = 0) {
      static xcb_extension_t extension {"XInputExtension", 0};
      iovec parts[4] {};
      parts[2] = {header, size};
      parts[3] = {data, data_size};
      const xcb_protocol_request_t protocol {
        data_size ? 2U : 1U, &extension, opcode, static_cast<std::uint8_t>(no_reply)
      };
      return xcb_send_request(connection, XCB_REQUEST_CHECKED, parts + 2, &protocol);
    }

    template<class Result, class Request>
    Reply<Result> query(xcb_connection_t *connection, Request header, std::uint8_t opcode) {
      const auto sequence = request(connection, &header, sizeof(header), opcode, false);
      if (!sequence) {
        return {};
      }
      xcb_generic_error_t *error = nullptr;
      Reply<Result> result {static_cast<Result *>(xcb_wait_for_reply(connection, sequence, &error))};
      if (error) {
        std::free(error);
        return {};
      }
      return result;
    }

    xcb_atom_t atom(xcb_connection_t *connection, const char *name) {
      Reply<xcb_intern_atom_reply_t> result {
        xcb_intern_atom_reply(connection,
          xcb_intern_atom(connection, true, std::strlen(name), name), nullptr)
      };
      return result ? result->atom : static_cast<xcb_atom_t>(XCB_ATOM_NONE);
    }

    Reply<xXIGetPropertyReply> property(xcb_connection_t *connection, int id, xcb_atom_t name) {
      xXIGetPropertyReq header {};
      header.deviceid = id;
      header.property = name;
      header.len = 256;  // At most 1024 bytes, with truncation rejected below.
      return query<xXIGetPropertyReply>(connection, header, X_XIGetProperty);
    }

    bool complete(const xXIGetPropertyReply &value, xcb_atom_t type, int format,
                  std::uint32_t count) {
      return value.type == type && value.format == format &&
             value.bytes_after == 0 && value.num_items == count &&
             static_cast<std::uint64_t>(count) * (format / 8) <=
               static_cast<std::uint64_t>(value.length) * 4;
    }

    std::optional<std::vector<int>> pointer_devices(xcb_connection_t *connection) {
      xXIQueryDeviceReq header {};
      header.deviceid = XIAllDevices;
      auto result = query<xXIQueryDeviceReply>(connection, header, X_XIQueryDevice);
      if (!result) {
        return std::nullopt;
      }
      auto cursor = reinterpret_cast<const unsigned char *>(result.get() + 1);
      const auto end = cursor + static_cast<std::size_t>(result->length) * 4;
      std::vector<int> ids;
      for (unsigned int index = 0; index < result->num_devices; ++index) {
        if (static_cast<std::size_t>(end - cursor) < sizeof(xXIDeviceInfo)) {
          return std::nullopt;
        }
        xXIDeviceInfo info;
        std::memcpy(&info, cursor, sizeof(info));
        cursor += sizeof(info);
        const auto name_size = (static_cast<std::size_t>(info.name_len) + 3) & ~std::size_t(3);
        if (static_cast<std::size_t>(end - cursor) < name_size) {
          return std::nullopt;
        }
        cursor += name_size;
        for (unsigned int category = 0; category < info.num_classes; ++category) {
          if (static_cast<std::size_t>(end - cursor) < sizeof(xXIAnyInfo)) {
            return std::nullopt;
          }
          xXIAnyInfo item;
          std::memcpy(&item, cursor, sizeof(item));
          const auto size = static_cast<std::size_t>(item.length) * 4;
          if (size < sizeof(item) || size > static_cast<std::size_t>(end - cursor)) {
            return std::nullopt;
          }
          cursor += size;
        }
        if (info.enabled && (info.use == XISlavePointer || info.use == XIFloatingSlave)) {
          ids.push_back(info.deviceid);
        }
      }
      return ids;
    }
  }

  bool map_owned_device(const std::vector<std::string> &owned_nodes, Viewport viewport) {
    // Validate ownership shape before opening the display.
    if (owned_nodes.size() != 1 ||
        !owned_device(owned_nodes, {{2, owned_nodes.front()}})) {
      return false;
    }
    int screen_number = 0;
    std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> connection {
      xcb_connect(nullptr, &screen_number), &xcb_disconnect
    };
    auto *c = connection.get();
    if (!c || xcb_connection_has_error(c)) {
      return false;
    }
    auto screen = xcb_setup_roots_iterator(xcb_get_setup(c));
    for (int index = 0; index < screen_number && screen.rem; ++index) {
      xcb_screen_next(&screen);
    }
    if (!screen.rem) {
      return false;
    }
    Reply<xcb_get_geometry_reply_t> geometry {
      xcb_get_geometry_reply(c, xcb_get_geometry(c, screen.data->root), nullptr)
    };
    const auto transform = geometry ? matrix(viewport, geometry->width, geometry->height) : std::nullopt;
    if (!transform) {
      return false;
    }
    xXIQueryVersionReq version {};
    version.major_version = 2;
    version.minor_version = 0;
    auto supported = query<xXIQueryVersionReply>(c, version, X_XIQueryVersion);
    if (!supported || supported->major_version < 2) {
      return false;
    }
    const auto node_atom = atom(c, "Device Node");
    const auto matrix_atom = atom(c, "Coordinate Transformation Matrix");
    const auto float_atom = atom(c, "FLOAT");
    if (!node_atom || !matrix_atom || !float_atom) {
      return false;
    }
    const auto pointers = pointer_devices(c);
    if (!pointers) {
      return false;
    }
    std::vector<DeviceNode> devices;
    for (const auto id : *pointers) {
      auto node = property(c, id, node_atom);
      if (node && node->num_items > 0 && complete(*node, XCB_ATOM_STRING, 8, node->num_items)) {
        devices.push_back({id, {reinterpret_cast<const char *>(node.get() + 1), node->num_items}});
      }
    }
    const auto id = owned_device(owned_nodes, devices);
    if (!id) {
      return false;
    }
    auto previous = property(c, *id, matrix_atom);
    if (!previous || !complete(*previous, float_atom, 32, transform->size())) {
      return false;
    }
    if (std::memcmp(previous.get() + 1, transform->data(), sizeof(Matrix)) == 0) {
      return true;
    }
    // Re-check the node immediately before the write; a reused numeric XInput
    // ID must never be treated as proof that this is still the owned device.
    auto node = property(c, *id, node_atom);
    if (!node || !complete(*node, XCB_ATOM_STRING, 8, owned_nodes.front().size()) ||
        std::memcmp(node.get() + 1, owned_nodes.front().data(), owned_nodes.front().size()) != 0) {
      return false;
    }
    xXIChangePropertyReq change {};
    change.deviceid = *id;
    change.mode = XCB_PROP_MODE_REPLACE;
    change.format = 32;
    change.property = matrix_atom;
    change.type = float_atom;
    change.num_items = transform->size();
    auto copy = *transform;
    const auto sequence = request(c, &change, sizeof(change), X_XIChangeProperty, true,
                                  copy.data(), sizeof(copy));
    if (!sequence) {
      return false;
    }
    Reply<xcb_generic_error_t> error {xcb_request_check(c, {sequence})};
    if (error || xcb_connection_has_error(c)) {
      return false;
    }
    auto actual = property(c, *id, matrix_atom);
    return actual && complete(*actual, float_atom, 32, transform->size()) &&
           std::memcmp(actual.get() + 1, transform->data(), sizeof(Matrix)) == 0;
  }
}
