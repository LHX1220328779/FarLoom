// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace farloom::touch_input {
  struct Viewport {
    int x, y, width, height;
    bool operator==(const Viewport &other) const {
      return x == other.x && y == other.y && width == other.width && height == other.height;
    }
  };

  using Matrix = std::array<float, 9>;
  std::optional<Matrix> matrix(Viewport viewport, int root_width, int root_height);

  struct DeviceNode {
    int id;
    std::string path;
  };
  std::optional<int> owned_device(const std::vector<std::string> &owned_nodes,
                                  const std::vector<DeviceNode> &devices);

  // The nodes must come from the client's owned libevdev device handle.
  // Opens a private XCB connection; protocol errors are returned, never passed
  // to a process-wide Xlib error handler. No device names or shell commands.
  bool map_owned_device(const std::vector<std::string> &owned_nodes, Viewport viewport);

  class MappingCache {
  public:
    using Clock = std::chrono::steady_clock;

    // Revalidate at the first contact of a gesture, after a viewport change,
    // and after an unresolved device retry. Moves use the established map.
    template<class Cancel, class Apply>
    bool ensure(Viewport viewport, bool first_contact, Clock::time_point now,
                Cancel cancel, Apply apply) {
      const bool changed = !viewport_ || !(*viewport_ == viewport);
      if (!changed && ready_ && !first_contact) {
        return true;
      }
      if (!changed && !ready_ && now < retry_at_) {
        return false;
      }
      cancel();
      viewport_ = viewport;
      ready_ = false;
      retry_at_ = now + std::chrono::milliseconds(250);
      ready_ = apply();
      return ready_;
    }

    bool should_log(Clock::time_point now) {
      if (logged_ && now < log_at_) {
        return false;
      }
      logged_ = true;
      log_at_ = now + std::chrono::seconds(5);
      return true;
    }

  private:
    std::optional<Viewport> viewport_;
    bool ready_ = false;
    bool logged_ = false;
    Clock::time_point retry_at_ {};
    Clock::time_point log_at_ {};
  };
}
