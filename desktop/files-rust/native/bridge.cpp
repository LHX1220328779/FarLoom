// C ABI around the existing, Qt-free Sunshine files v1 implementation.
// Every exception is converted to a bounded code; no path or payload is logged.
#include "filetransferprotocol.h"
#include <cstdlib>
using namespace farloom_files;
using Check = int (*)(void *);
using Run = void (*)(void *);
using Fence = int (*)(void *, Run, void *);
struct Local {
  std::unique_ptr<Source> source;
  std::unique_ptr<Receiver> receiver;
};
static char *reply(const Json &result) {
  const auto text = result.dump();
  auto *out = static_cast<char *>(std::malloc(text.size() + 1));
  if (!out) return nullptr;
  std::memcpy(out, text.c_str(), text.size() + 1); return out;
}
template<class F> static char *guard(F work) noexcept {
  try { auto result = work(); result["ok"] = true; return reply(result); }
  catch (const Error &e) { try { return reply({{"ok", false}, {"error", e.what()}}); } catch (...) { return nullptr; } }
  catch (...) { try { return reply({{"ok", false}, {"error", "local_io_failed"}}); } catch (...) { return nullptr; } }
}
static Json input(const char *raw) {
  require(raw && std::strlen(raw) <= request_limit, "request_limit"); return parse_request(raw);
}
extern "C" {
void fl_files_free(char *p) noexcept { std::free(p); }
void fl_local_drop(Local *p) noexcept { delete p; }
char *fl_source_new(const char *path, Check check, void *context, Local **out) noexcept {
  *out = nullptr;
  return guard([&] {
    auto local = std::make_unique<Local>();
    local->source = std::make_unique<Source>(path, [=] { require(check(context) == 1, "cancelled"); });
    auto result = Json{{"entries", manifest_json(local->source->entries)}};
    *out = local.release(); return result;
  });
}
char *fl_receiver_new(const char *path, const char *manifest, Local **out) noexcept {
  *out = nullptr;
  return guard([&] {
    auto local = std::make_unique<Local>();
    local->receiver = std::make_unique<Receiver>(path, manifest_from_json(input(manifest)));
    *out = local.release(); return Json::object();
  });
}
char *fl_local_call(Local *local, const char *raw) noexcept {
  return guard([&] {
    require(local, "local_io_failed"); const auto body = input(raw); const auto op = body.at("op");
    if (op == "read" && local->source) {
      auto block = local->source->read(number(body.at("index")), number(body.at("offset")));
      return Json{{"data", encode(block.bytes)}, {"bytes", block.bytes.size()}, {"eof", block.eof}, {"sha256", block.sha256}};
    }
    require(bool(local->receiver), "invalid_operation");
    if (op == "write") local->receiver->write(number(body.at("index")), number(body.at("offset")), decode(body.at("data")));
    else if (op == "file") local->receiver->finish_file(number(body.at("index")), body.at("sha256"));
    else throw Error("invalid_operation");
    return Json::object();
  });
}
char *fl_local_commit(Local *local, const char *policy, Fence fence, void *context) noexcept {
  return guard([&] {
    require(local && local->receiver, "invalid_operation");
    auto name = local->receiver->commit(policy, [&](const std::function<void()> &run) {
      auto thunk = [](void *op) { (*static_cast<const std::function<void()> *>(op))(); };
      require(fence(context, thunk, const_cast<void *>(static_cast<const void *>(&run))) == 1, "cancelled");
    });
    return Json{{"name", name}, {"skipped", name.empty()}};
  });
}
#ifdef FARLOOM_FILES_TEST_SUPPORT
// This fixture calls the *same* native protocol/receiver as Sunshine. It is not
// a production listener or an authorization substitute and is only used in tests.
Transfers *fl_fixture_new() noexcept { try { return new Transfers(); } catch (...) { return nullptr; } }
void fl_fixture_drop(Transfers *server) noexcept { delete server; }
char *fl_fixture_call(Transfers *server, const char *cert, const char *generation, const char *raw, bool management) noexcept {
  return guard([&] {
    const auto body = input(raw); require(server && id_valid(generation), "session_expired");
    if (management) return server->grant(generation, body, [](const auto &run) { run(); });
    return server->request(cert, generation, body, [](const auto &run) { run(); });
  });
}
void fl_fixture_invalidate(Transfers *server, const char *generation) noexcept {
  if (server) { server->invalidate(generation); server->expire(); }
}
#endif
}
