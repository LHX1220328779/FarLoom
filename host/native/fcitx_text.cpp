// SPDX-License-Identifier: GPL-3.0-or-later
#include "fcitx_text.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <thread>
#include <gio/gio.h>

namespace farloom::text_input {
  namespace {
    std::string trim(std::string value) {
      const auto first = value.find_first_not_of(" \t\r\n");
      if (first == std::string::npos) return {};
      return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
    }

    std::optional<std::string> setting(const std::filesystem::path &path,
                                      std::string_view section, std::string_view name) {
      std::ifstream stream(path);
      std::string line, current;
      std::optional<std::string> result;
      // Fcitx config files are small; don't read unbounded data on the input thread.
      for (unsigned lines = 0; lines < 4096 && std::getline(stream, line); ++lines) {
        if (line.size() > 4096) return std::nullopt;
        line = trim(line);
        if (line.empty() || line.front() == '#' || line.front() == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
          current = line.substr(1, line.size() - 2);
          continue;
        }
        const auto equals = line.find('=');
        if (current == section && equals != std::string::npos &&
            trim(line.substr(0, equals)) == name) result = trim(line.substr(equals + 1));
      }
      return result;
    }

    bool session_requests_fcitx() {
      for (const char *name : {"GTK_IM_MODULE", "QT_IM_MODULE"}) {
        const auto value = std::getenv(name);
        if (value && std::string_view(value) == "fcitx") return true;
      }
      const auto value = std::getenv("XMODIFIERS");
      return value && std::string_view(value).find("@im=fcitx") != std::string_view::npos;
    }

    std::string error_detail(const GError *error) {
      if (!error) return "no error detail";
      // Error domain/code are useful without logging session addresses or text.
      return std::string(g_quark_to_string(error->domain)) + ":" + std::to_string(error->code);
    }

    struct Service {
      unsigned pid = 0;
      bool missing = false;
      std::string error;
    };

    Service service_pid(GDBusConnection *bus, const char *name) {
      Service result;
      GError *error = nullptr;
      auto reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
          "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetConnectionUnixProcessID",
          g_variant_new("(s)", name), G_VARIANT_TYPE("(u)"),
          G_DBUS_CALL_FLAGS_NO_AUTO_START, 300, nullptr, &error);
      if (reply) {
        g_variant_get(reply, "(u)", &result.pid);
        g_variant_unref(reply);
      } else {
        result.missing = g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER);
        result.error = error_detail(error);
      }
      if (error) g_error_free(error);
      return result;
    }

    bool unicode_loaded(unsigned pid, std::string &reason) {
      std::ifstream stream("/proc/" + std::to_string(pid) + "/maps");
      if (!stream) {
        reason = "Fcitx 4 module mappings are unreadable";
        return false;
      }
      std::string line;
      while (std::getline(stream, line)) {
        if (line.find("/fcitx-unicode.so") != std::string::npos) return true;
      }
      reason = "Fcitx 4 Unicode module is not loaded";
      return false;
    }
  }

  bool parse_shortcut(std::string_view value, Shortcut &shortcut) {
    shortcut = {};
    std::string spec = trim(std::string(value));
    // A Fcitx Hotkey option can contain two alternatives separated by whitespace.
    spec.resize(spec.find_first_of(" \t") == std::string::npos ? spec.size() : spec.find_first_of(" \t"));
    std::istringstream parts(spec);
    std::string token;
    while (std::getline(parts, token, '_')) {
      std::uint16_t modifier = 0;
      if (token == "CTRL") modifier = 0xA2;
      else if (token == "ALT") modifier = 0xA4;
      else if (token == "SHIFT") modifier = 0xA0;
      else if (token == "SUPER") modifier = 0x5B;
      if (modifier) {
        if (shortcut.key || std::find(shortcut.modifiers.begin(), shortcut.modifiers.end(), modifier) != shortcut.modifiers.end()) return false;
        shortcut.modifiers.push_back(modifier);
      } else {
        if (shortcut.key || token.size() != 1 ||
            !((token[0] >= 'A' && token[0] <= 'Z') || (token[0] >= '0' && token[0] <= '9'))) return false;
        shortcut.key = static_cast<std::uint16_t>(token[0]);
      }
    }
    return shortcut.key != 0 && !shortcut.modifiers.empty();
  }

  Config detect() {
    Config config;
    if (!session_requests_fcitx()) {
      config.reason = "Session does not request Fcitx";
      return config;
    }
    config.fallback_blocked = true;
    GError *error = nullptr;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
    if (!bus) {
      config.reason = "Fcitx requested but session D-Bus connection failed (" + error_detail(error) + ")";
      if (error) g_error_free(error);
      return config;
    }
    const auto fcitx4 = service_pid(bus, "org.fcitx.Fcitx");
    if (!fcitx4.pid) {
      // Absence of the v4 name does not by itself establish that this is v5.
      // Only a running v5 service permits retaining the original v5 behavior.
      if (fcitx4.missing) {
        const auto fcitx5 = service_pid(bus, "org.fcitx.Fcitx5");
        if (fcitx5.pid) {
          config.fallback_blocked = false;
          config.reason = "Fcitx 5 detected; retaining the libvirtualhid text backend";
        } else {
          config.reason = "Fcitx requested but no running Fcitx service was confirmed (" + fcitx5.error + ")";
        }
      } else {
        config.reason = "Fcitx 4 process query failed (" + fcitx4.error + ")";
      }
      g_object_unref(bus);
      return config;
    }
    g_object_unref(bus);
    config.fcitx4 = true;
    if (!unicode_loaded(fcitx4.pid, config.reason)) return config;
    std::filesystem::path config_root;
    if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) config_root = xdg;
    else if (const char *user = std::getenv("HOME"); user && *user) config_root = std::filesystem::path(user) / ".config";
    if (config_root.empty()) {
      config.reason = "Fcitx config directory is unavailable";
      return config;
    }
    const auto addon = config_root / "fcitx/addon/fcitx-unicode.conf";
    if (const auto enabled = setting(addon, "Addon", "Enabled");
        enabled && (*enabled == "False" || *enabled == "false" || *enabled == "0")) {
      config.reason = "Fcitx 4 Unicode module is disabled";
      return config;
    }
    std::string hotkey = "CTRL_ALT_SHIFT_U";
    if (const auto custom = setting(config_root / "fcitx/conf/fcitx-unicode.config", "Unicode", "Key")) hotkey = *custom;
    if (!parse_shortcut(hotkey, config.shortcut)) {
      config.reason = "Fcitx Unicode shortcut is disabled or unsupported";
      return config;
    }
    config.available = true;
    config.reason = "Fcitx 4 Unicode module and shortcut confirmed";
    return config;
  }

  bool decode_utf8(std::string_view text, std::vector<std::uint32_t> &codepoints) {
    codepoints.clear();
    if (text.size() > 16384) return false;
    for (std::size_t i = 0; i < text.size();) {
      const auto lead = static_cast<unsigned char>(text[i++]);
      std::uint32_t cp;
      unsigned trailing;
      if (lead < 0x80) { cp = lead; trailing = 0; }
      else if (lead >= 0xC2 && lead <= 0xDF) { cp = lead & 0x1F; trailing = 1; }
      else if (lead >= 0xE0 && lead <= 0xEF) { cp = lead & 0x0F; trailing = 2; }
      else if (lead >= 0xF0 && lead <= 0xF4) { cp = lead & 7; trailing = 3; }
      else return false;
      if (text.size() - i < trailing) return false;
      for (unsigned j = 0; j < trailing; ++j) {
        const auto byte = static_cast<unsigned char>(text[i++]);
        if ((byte & 0xC0) != 0x80) return false;
        cp = (cp << 6) | (byte & 0x3F);
      }
      const std::array<std::uint32_t, 4> minimum {0, 0x80, 0x800, 0x10000};
      if (cp < minimum[trailing] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) ||
          cp == 0 || (cp < 0x20 && cp != '\n' && cp != '\r' && cp != '\t') || cp == 0x7F) return false;
      codepoints.push_back(cp);
    }
    return true;
  }

  Result send(const Config &config, std::string_view text, const Submit &submit) {
    if (!config.fcitx4) return config.fallback_blocked ? Result::refused : Result::not_applicable;
    if (!config.available) return Result::refused;
    std::vector<std::uint32_t> codepoints;
    if (!decode_utf8(text, codepoints)) return Result::refused;
    const auto tap = [&submit](std::uint16_t key) {
      if (!submit(key, true)) { submit(key, false); return false; }
      if (submit(key, false)) return true;
      submit(key, false);  // One bounded cleanup attempt after an output failure.
      return false;
    };
    for (const auto cp : codepoints) {
      if (cp == '\n' || cp == '\r' || cp == '\t') {
        if (!tap(cp == '\t' ? 0x09 : 0x0D)) return Result::refused;
        continue;
      }
      std::vector<std::uint16_t> held;
      bool ok = true;
      for (const auto modifier : config.shortcut.modifiers) {
        held.push_back(modifier);
        if (!submit(modifier, true)) { ok = false; break; }
      }
      if (ok) ok = tap(config.shortcut.key);
      for (auto it = held.rbegin(); it != held.rend(); ++it) {
        if (!submit(*it, false)) { submit(*it, false); ok = false; }
      }
      if (!ok) return Result::refused;
      // Fcitx 4 searches decimal when no prefix is present. Explicit 0x plus
      // four or more digits selects the exact Unicode scalar as first candidate.
      char query[16];
      std::snprintf(query, sizeof(query), "0x%04x", static_cast<unsigned>(cp));
      for (const char ch : std::string_view(query)) {
        const auto key = static_cast<std::uint16_t>(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch);
        if (!tap(key)) return Result::refused;
      }
      if (!tap(0x0D)) return Result::refused;
      // Fcitx commits asynchronously to Chromium's input context. Starting the
      // next Unicode search in the same burst can replace the previous commit.
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return Result::sent;
  }
}
