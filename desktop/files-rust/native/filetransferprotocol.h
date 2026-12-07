#pragma once
#include "filetransfercore.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <map>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>

namespace farloom_files {
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
constexpr size_t request_limit = 1024 * 1024;
inline Json parse_request(const std::string &body) {
  return Json::parse(body, [](int depth, Json::parse_event_t, const Json &) {
    require(depth <= 40, "request_depth"); return true;
  });
}
inline std::string encode(const std::string &bytes) {
  std::string s(4 * ((bytes.size() + 2) / 3), '\0');
  if (!s.empty()) EVP_EncodeBlock(reinterpret_cast<unsigned char *>(s.data()),
      reinterpret_cast<const unsigned char *>(bytes.data()), int(bytes.size()));
  return s;
}
inline std::string decode(const std::string &s) {
  require(!s.empty() && s.size() <= 4 * ((chunk_limit + 2) / 3) && s.size() % 4 == 0, "invalid_chunk");
  std::string out(s.size() / 4 * 3, '\0');
  int n = EVP_DecodeBlock(reinterpret_cast<unsigned char *>(out.data()),
      reinterpret_cast<const unsigned char *>(s.data()), int(s.size()));
  require(n >= 0, "invalid_chunk");
  if (s.back() == '=') --n;
  if (s.size() > 1 && s[s.size() - 2] == '=') --n;
  require(n > 0 && size_t(n) <= chunk_limit, "invalid_chunk");
  out.resize(n); require(encode(out) == s, "invalid_chunk"); return out;
}
inline uint64_t number(const Json &v) {
  require(v.is_number_unsigned() || (v.is_number_integer() && v.get<int64_t>() >= 0), "invalid_number");
  return v.get<uint64_t>();
}
inline std::vector<Entry> manifest_from_json(const Json &items) {
  require(items.is_array() && items.size() <= entry_limit, "entry_limit");
  std::vector<Entry> out;
  for (const auto &i : items) {
    require(i.is_object() && i.size() == 3 && i.at("directory").is_boolean(), "invalid_manifest");
    out.push_back({i.at("path").get<std::string>(), i.at("directory").get<bool>(), number(i.at("size"))});
  }
  validate_manifest(out); return out;
}
inline Json manifest_json(const std::vector<Entry> &entries) {
  auto out = Json::array(); for (const auto &e : entries)
    out.push_back({{"path", e.path}, {"directory", e.directory}, {"size", e.size}});
  return out;
}

// Disk work holds only this module's mutex. The fence rechecks authorization
// and the concrete session at the final rename, with no disk scan/hash/fsync
// under the media/auth locks. Session invalidation is a bounded notification.
class Transfers {
  struct Grant {
    std::string generation, name;
    Fd destination;
    std::unique_ptr<Source> source;
  };
  struct Transfer {
    std::string generation, cert, policy;
    std::unique_ptr<Receiver> receiver;
    std::unique_ptr<Source> source;
    Clock::time_point touched = Clock::now();
  };
  std::mutex mutex;
  std::mutex invalidation_mutex;
  std::set<std::string> invalidated;
  bool invalidate_all = false;
  std::atomic_bool maintenance{false};
  std::map<std::string, Grant> grants;
  std::map<std::string, Transfer> transfers;
  void reap() {
    std::set<std::string> ended; bool all;
    { std::lock_guard lock(invalidation_mutex); ended.swap(invalidated); all = invalidate_all; invalidate_all = false; }
    for (auto i = grants.begin(); i != grants.end();)
      if (all || ended.count(i->second.generation)) i = grants.erase(i); else ++i;
    for (auto i = transfers.begin(); i != transfers.end();)
      if (all || ended.count(i->second.generation) || Clock::now() - i->second.touched > std::chrono::seconds(90)) i = transfers.erase(i); else ++i;
    { std::lock_guard lock(invalidation_mutex); maintenance = !transfers.empty() || !invalidated.empty() || invalidate_all; }
  }
public:
  void invalidate(const std::string &generation) {
    std::lock_guard lock(invalidation_mutex);
    if (invalidated.size() < 1024) invalidated.insert(generation); else invalidate_all = true;
    maintenance = true;
  }
  bool needs_maintenance() const { return maintenance.load(); }
  void expire() { std::lock_guard lock(mutex); reap(); }
  Json grant(const std::string &generation, const Json &input, const Receiver::Fence &fence) {
    std::lock_guard lock(mutex); reap();
    const auto op = input.at("op").get<std::string>();
    if (op == "revoke") { // All grants and in-flight transfers for this session.
      for (auto i = grants.begin(); i != grants.end();) if (i->second.generation == generation) i = grants.erase(i); else ++i;
      for (auto i = transfers.begin(); i != transfers.end();) if (i->second.generation == generation) i = transfers.erase(i); else ++i;
      return {{"ok", true}};
    }
    require(op == "grant" && grants.size() < 8, "grant_limit");
    Grant value; value.generation = generation;
    const auto path = input.at("path").get<std::string>();
    const auto direction = input.at("direction").get<std::string>();
    if (direction == "receive") value.destination = open_directory(path);
    else { require(direction == "send", "invalid_direction"); value.source = std::make_unique<Source>(path); }
    value.name = path.substr(path.rfind('/') + 1);
    const auto id = random_id(); fence([&] { grants.emplace(id, std::move(value)); });
    return {{"ok", true}, {"grant", id}};
  }
  Json request(const std::string &cert, const std::string &generation, const Json &input, const Receiver::Fence &fence) {
    std::lock_guard lock(mutex); reap();
    fence([] {});
    require(id_valid(generation), "session_required");
    const auto op = input.at("op").get<std::string>();
    if (op == "capabilities") {
      Digest peer; peer.add(cert);
      Json list = Json::array();
      for (auto &[id, grant] : grants) if (grant.generation == generation)
        list.push_back({{"id", id}, {"name", grant.name}, {"direction", grant.source ? "send" : "receive"}});
      fence([] {});
      return {{"ok", true}, {"version", 1}, {"generation", generation}, {"peer", peer.finish()}, {"grants", list},
              {"chunkBytes", chunk_limit}, {"maxEntries", entry_limit}, {"maxBytes", byte_limit}, {"maxPathBytes", path_limit}};
    }
    require(input.at("generation") == generation, "session_expired");
    if (op == "open") {
      require(transfers.size() < 4, "transfer_limit");
      const auto found = grants.find(input.at("grant").get<std::string>());
      require(found != grants.end() && found->second.generation == generation, "grant_expired");
      Transfer transfer; transfer.cert = cert; transfer.generation = generation;
      Json result{{"ok", true}};
      if (found->second.source) {
        transfer.source = found->second.source->restart();
        result["entries"] = manifest_json(transfer.source->entries);
      } else {
        transfer.policy = input.at("conflict").get<std::string>();
        require(transfer.policy == "skip" || transfer.policy == "rename", "invalid_conflict_policy");
        Fd root(::fcntl(found->second.destination.value, F_DUPFD_CLOEXEC, 0)); require(root.value >= 0, "open_failed");
        transfer.receiver = std::make_unique<Receiver>(std::move(root), manifest_from_json(input.at("entries")));
      }
      const auto id = random_id(); fence([&] { transfers.emplace(id, std::move(transfer)); }); maintenance = true; result["transfer"] = id; return result;
    }
    const auto id = input.at("transfer").get<std::string>();
    const auto i = transfers.find(id);
    require(i != transfers.end() && i->second.cert == cert && i->second.generation == generation, "transfer_expired");
    auto &transfer = i->second; transfer.touched = Clock::now();
    try {
      Json result{{"ok", true}};
      if (op == "cancel") {
        decltype(transfers)::node_type cancelled;
        fence([&] { cancelled = transfers.extract(i); });
        return result;
      }
      if (op == "write" && transfer.receiver) {
        transfer.receiver->write(number(input.at("index")), number(input.at("offset")), decode(input.at("data").get<std::string>()));
      } else if (op == "file" && transfer.receiver) {
        transfer.receiver->finish_file(number(input.at("index")), input.at("sha256").get<std::string>());
      } else if (op == "read" && transfer.source) {
        const auto block = transfer.source->read(number(input.at("index")), number(input.at("offset")));
        result["data"] = encode(block.bytes); result["eof"] = block.eof; result["sha256"] = block.sha256;
      } else if (op == "commit") {
        if (transfer.receiver) {
          const auto name = transfer.receiver->commit(transfer.policy, fence);
          result["name"] = name; result["skipped"] = name.empty();
        } else { require(transfer.source->complete(), "incomplete_transfer"); fence([] {}); }
        transfers.erase(i);
      } else throw Error("invalid_operation");
      if (op != "commit") fence([] {});
      return result;
    } catch (...) { transfers.erase(i); throw; } // A malformed block terminates this transfer and cleans its staging area.
  }
};
inline Transfers &transfers() { static Transfers value; return value; }

// One lazy disk worker and one queued request. The HTTPS event loop and media
// threads never do file I/O. Backpressure rejects additional authenticated work.
class Executor {
  std::mutex mutex;
  std::condition_variable ready;
  std::function<void()> pending;
  std::thread thread;
  bool stopped = false;
public:
  bool submit(std::function<void()> task) {
    std::lock_guard lock(mutex);
    if (stopped || pending) return false;
    pending = std::move(task);
    if (!thread.joinable()) thread = std::thread([this] {
      for (;;) {
        std::function<void()> work;
        { std::unique_lock lock(mutex); ready.wait(lock, [&] { return stopped || bool(pending); });
          if (stopped && !pending) return;
          work = std::move(pending); pending = {};
        }
        work();
      }
    });
    ready.notify_one(); return true;
  }
  void stop() {
    { std::lock_guard lock(mutex); stopped = true; pending = {}; }
    ready.notify_one(); if (thread.joinable()) thread.join();
  }
  ~Executor() { stop(); }
};
inline Executor &executor() { static Executor value; return value; }

template<class Server, class Peer, class Authorized>
void install_route(Server &server, Peer peer, Authorized authorized) {
  server.resource["^/farloom/files/v1$"]["POST"] = [peer, authorized](auto response, auto request) {
    response->close_connection_after_response = true;
    if (!executor().submit([peer, authorized, response, request] {
    Json result;
    try {
      require(request->query_string.empty() && request->content.size() <= request_limit, "request_limit");
      require(request->header.count("Content-Length") == 1 && request->header.count("Transfer-Encoding") == 0, "invalid_framing");
      const auto input = parse_request(request->content.string());
      const auto identity = peer(request); require(identity && !identity->certificate.empty(), "unauthorized");
      std::string generation;
      authorized(identity, [&](const std::string &active) { generation = active; });
      require(!generation.empty(), "session_required");
      result = transfers().request(identity->certificate, generation, input, [&](const auto &run) {
        authorized(identity, [&](const std::string &active) { require(active == generation, "session_expired"); run(); });
      });
      require(!result.is_null(), "session_required");
    } catch (const Error &e) { result = {{"ok", false}, {"error", e.what()}}; }
      catch (const std::exception &) { result = {{"ok", false}, {"error", "invalid_request"}}; }
    const auto body = result.dump();
    response->write(body, {{"Content-Type", "application/json"}, {"Cache-Control", "no-store"},
                           {"Content-Length", std::to_string(body.size())}, {"Connection", "close"}});
    })) {
      const std::string body = "{\"ok\":false,\"error\":\"transfer_busy\"}";
      response->write(body, {{"Content-Type", "application/json"}, {"Cache-Control", "no-store"},
                             {"Content-Length", std::to_string(body.size())}, {"Connection", "close"}});
    }
  };
}
} // namespace farloom_files
