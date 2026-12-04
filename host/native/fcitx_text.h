// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace farloom::text_input {
  enum class Result {
    not_applicable,
    sent,
    refused,
  };

  struct Shortcut {
    std::vector<std::uint16_t> modifiers;
    std::uint16_t key = 0;
  };

  struct Config {
    bool fcitx4 = false;
    bool available = false;
    // A requested but unresolved Fcitx session must not emit a different
    // application's Unicode shortcut as a silent fallback.
    bool fallback_blocked = false;
    Shortcut shortcut;
    std::string reason;
  };

  using Submit = std::function<bool(std::uint16_t, bool)>;

  // Detection reads the current user's session and config; it never changes the IM.
  Config detect();
  bool parse_shortcut(std::string_view value, Shortcut &shortcut);
  bool decode_utf8(std::string_view text, std::vector<std::uint32_t> &codepoints);
  Result send(const Config &config, std::string_view text, const Submit &submit);
}
