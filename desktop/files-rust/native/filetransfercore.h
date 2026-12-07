#pragma once
// Shared by the workbench and the native host maintenance patch. No UI, media,
// shell execution or network ownership lives here. Linux paths are opened from
// pinned directory descriptors, never by concatenating an untrusted path.
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace farloom_files {
constexpr size_t chunk_limit = 65536, entry_limit = 4096, path_limit = 1024;
constexpr uint64_t byte_limit = uint64_t(16) * 1024 * 1024 * 1024;
struct Error : std::runtime_error { using std::runtime_error::runtime_error; };
inline void require(bool yes, const char *why) { if (!yes) throw Error(why); }
struct Fd {
  int value = -1;
  explicit Fd(int fd = -1) : value(fd) {}
  ~Fd() { if (value >= 0) ::close(value); }
  Fd(const Fd &) = delete;
  Fd &operator=(const Fd &) = delete;
  Fd(Fd &&other) noexcept : value(other.value) { other.value = -1; }
  Fd &operator=(Fd &&other) noexcept { std::swap(value, other.value); return *this; }
};
inline std::string random_id() {
  std::array<unsigned char, 16> b{};
  require(RAND_bytes(b.data(), b.size()) == 1, "random_failed");
  static const char hex[] = "0123456789abcdef";
  std::string s; for (auto v : b) { s += hex[v >> 4]; s += hex[v & 15]; } return s;
}
inline bool id_valid(const std::string &s) {
  return s.size() == 32 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
inline std::vector<std::string> components(const std::string &s) {
  require(!s.empty() && s.size() <= path_limit && s[0] != '/' &&
          s.find('\0') == std::string::npos && s.find('\\') == std::string::npos, "invalid_path");
  std::vector<std::string> out;
  size_t start = 0;
  do {
    auto end = s.find('/', start);
    auto part = s.substr(start, end == std::string::npos ? end : end - start);
    require(!part.empty() && part != "." && part != ".." && part.size() <= 255 &&
            part.find(':') == std::string::npos, "invalid_path");
    for (unsigned char c : part) require(c >= 32 && c != 127, "invalid_path");
    out.push_back(part);
    require(out.size() <= 32, "path_too_deep");
    if (end == std::string::npos) break;
    start = end + 1;
  } while (true);
  return out;
}
inline Fd open_directory(const std::string &path) {
  require(path.size() > 1 && path[0] == '/', "choose_directory");
  Fd fd(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  for (const auto &part : components(path.substr(1))) {
    Fd next(::openat(fd.value, part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    require(next.value >= 0, "directory_denied_or_link"); fd = std::move(next);
  }
  return fd;
}
inline Fd descend(int root, const std::vector<std::string> &parts, size_t count) {
  Fd fd(::fcntl(root, F_DUPFD_CLOEXEC, 0)); require(fd.value >= 0, "open_failed");
  for (size_t i = 0; i < count; ++i) {
    Fd next(::openat(fd.value, parts[i].c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    require(next.value >= 0, "directory_denied_or_link"); fd = std::move(next);
  }
  return fd;
}
struct Digest {
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), EVP_MD_CTX_free};
  Digest() { require(ctx && EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) == 1, "digest_failed"); }
  void add(const std::string &s) { require(EVP_DigestUpdate(ctx.get(), s.data(), s.size()) == 1, "digest_failed"); }
  std::string finish() {
    std::array<unsigned char, 32> bytes{}; unsigned n = 0;
    require(EVP_DigestFinal_ex(ctx.get(), bytes.data(), &n) == 1 && n == 32, "digest_failed");
    const char *hex = "0123456789abcdef"; std::string s;
    for (auto b : bytes) { s += hex[b >> 4]; s += hex[b & 15]; } return s;
  }
};
struct Entry { std::string path; bool directory = false; uint64_t size = 0; };
inline uint64_t validate_manifest(const std::vector<Entry> &entries) {
  require(!entries.empty() && entries.size() <= entry_limit, "entry_limit");
  std::set<std::string> names, dirs; uint64_t total = 0; size_t path_bytes = 0;
  const auto top = components(entries.front().path);
  require(top.size() == 1, "invalid_manifest_root");
  for (const auto &e : entries) {
    auto parts = components(e.path);
    path_bytes += e.path.size(); require(path_bytes <= 512 * 1024, "manifest_limit");
    require(parts.front() == top.front() && names.insert(e.path).second, "duplicate_or_cross_root");
    if (parts.size() > 1) require(dirs.count(e.path.substr(0, e.path.rfind('/'))), "missing_parent");
    require(e.size <= byte_limit && total <= byte_limit - e.size && (!e.directory || e.size == 0), "byte_limit");
    total += e.size; if (e.directory) dirs.insert(e.path);
  }
  return total;
}
inline struct stat stat_fd(int fd) { struct stat s{}; require(::fstat(fd, &s) == 0, "stat_failed"); return s; }
inline bool same_file(const struct stat &a, const struct stat &b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
    a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
    a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}
inline void erase_tree_bounded(int parent, const std::string &name, size_t &remaining, unsigned depth) noexcept {
  if (!remaining || depth > 34) return;
  --remaining;
  Fd fd(::openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (fd.value >= 0) {
    DIR *dir = ::fdopendir(::dup(fd.value));
    if (dir) { while (auto *ent = ::readdir(dir)) {
      const std::string child = ent->d_name;
      if (child != "." && child != "..") erase_tree_bounded(fd.value, child, remaining, depth + 1);
      if (!remaining) break;
    } ::closedir(dir); }
    ::unlinkat(parent, name.c_str(), AT_REMOVEDIR);
  } else ::unlinkat(parent, name.c_str(), 0);
}
inline void erase_tree(int parent, const std::string &name) noexcept {
  size_t remaining = entry_limit + 64; erase_tree_bounded(parent, name, remaining, 0);
}
inline void cleanup_orphans(int root) {
  // Only inspect the explicitly selected destination. A held flock proves an
  // active owner; an exact private marker identifies our abandoned staging.
  Fd scan(::openat(root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  DIR *dir = ::fdopendir(scan.value); if (!dir) return; scan.value = -1;
  for (size_t count = 0; count < entry_limit; ++count) {
    auto *entry = ::readdir(dir); if (!entry) break;
    const std::string name = entry->d_name;
    if (name.size() != 50 || name.compare(0, 18, ".farloom-transfer-") != 0 || !id_valid(name.substr(18))) continue;
    Fd stage(::openat(root, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (stage.value < 0) continue;
    struct stat s{};
    if (::fstat(stage.value, &s) || s.st_uid != ::geteuid() || (s.st_mode & 0777) != 0700) continue;
    Fd owner(::openat(stage.value, ".owner", O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    if (owner.value < 0 || ::fstat(owner.value, &s) || !S_ISREG(s.st_mode) || s.st_uid != ::geteuid() ||
        s.st_nlink != 1 || s.st_size != 17 || ::flock(owner.value, LOCK_EX | LOCK_NB)) continue;
    char magic[17]{};
    if (::read(owner.value, magic, sizeof(magic)) == 17 && std::string(magic, 17) == "farloom-files-v1\n\0") erase_tree(root, name);
  }
  ::closedir(dir);
}

class Source {
  Fd parent, file;
  std::vector<struct stat> identities;
  std::unique_ptr<Digest> hash;
  size_t next = 0; uint64_t offset = 0;
  size_t metadata_bytes = 0;
  std::function<void()> checkpoint;
  void walk(int directory, const std::string &name, const std::string &relative) {
    if (checkpoint) checkpoint();
    components(relative); require(entries.size() < entry_limit, "entry_limit");
    metadata_bytes += relative.size(); require(metadata_bytes <= 512 * 1024, "manifest_limit");
    struct stat s{}; require(::fstatat(directory, name.c_str(), &s, AT_SYMLINK_NOFOLLOW) == 0, "source_denied");
    require(S_ISDIR(s.st_mode) || S_ISREG(s.st_mode), "source_link_or_special");
    require(s.st_size >= 0, "invalid_size");
    entries.push_back({relative, S_ISDIR(s.st_mode), S_ISDIR(s.st_mode) ? 0 : uint64_t(s.st_size)});
    identities.push_back(s);
    if (!S_ISDIR(s.st_mode)) return;
    Fd child(::openat(directory, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    require(child.value >= 0, "source_denied");
    const auto opened = stat_fd(child.value);
    require(opened.st_dev == s.st_dev && opened.st_ino == s.st_ino, "source_changed");
    DIR *raw = ::fdopendir(::dup(child.value)); require(raw, "source_denied");
    auto close_directory = [](DIR *directory) { ::closedir(directory); };
    std::unique_ptr<DIR, decltype(close_directory)> dir(raw, close_directory);
    for (;;) {
      errno = 0; auto *ent = ::readdir(dir.get());
      if (!ent) { require(errno == 0, "enumeration_failed"); break; }
      std::string item = ent->d_name;
      if (item == "." || item == "..") continue;
      walk(child.value, item, relative + "/" + item);
    }
  }
  void skip_dirs() { while (next < entries.size() && entries[next].directory) ++next; }
  Source() = default;
public:
  std::vector<Entry> entries;
  explicit Source(const std::string &selection, std::function<void()> check = {}) : checkpoint(std::move(check)) {
    require(selection.size() > 1 && selection[0] == '/', "choose_source");
    auto slash = selection.rfind('/');
    require(slash > 0, "source_root_denied");
    parent = open_directory(selection.substr(0, slash));
    walk(parent.value, selection.substr(slash + 1), selection.substr(slash + 1));
    validate_manifest(entries); skip_dirs(); checkpoint = {};
  }
  struct Block { std::string bytes, sha256; bool eof = false; };
  Block read(size_t index, uint64_t position) {
    require(index == next && next < entries.size() && position == offset, "block_order");
    if (file.value < 0) {
      const auto parts = components(entries[next].path);
      auto dir = descend(parent.value, parts, parts.size() - 1);
      file = Fd(::openat(dir.value, parts.back().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
      require(file.value >= 0 && S_ISREG(stat_fd(file.value).st_mode) && same_file(identities[next], stat_fd(file.value)), "source_changed_or_denied");
      hash = std::make_unique<Digest>();
    }
    Block block; block.bytes.resize(size_t(std::min<uint64_t>(chunk_limit, entries[next].size - offset)));
    size_t read = 0;
    while (read < block.bytes.size()) {
      auto n = ::read(file.value, block.bytes.data() + read, block.bytes.size() - read);
      if (n < 0 && errno == EINTR) continue;
      require(n > 0, "source_truncated"); read += size_t(n);
    }
    hash->add(block.bytes); offset += block.bytes.size();
    if (offset == entries[next].size) {
      require(same_file(identities[next], stat_fd(file.value)), "source_changed");
      block.sha256 = hash->finish(); block.eof = true;
      file = Fd(); hash.reset(); offset = 0; ++next; skip_dirs();
    }
    return block;
  }
  bool complete() const { return next == entries.size(); }
  std::unique_ptr<Source> restart() const {
    auto copy = std::unique_ptr<Source>(new Source());
    copy->parent = Fd(::fcntl(parent.value, F_DUPFD_CLOEXEC, 0));
    require(copy->parent.value >= 0, "open_failed");
    copy->entries = entries; copy->identities = identities; copy->skip_dirs(); return copy;
  }
};

class Receiver {
  Fd root, stage, payload, owner, file;
  std::string temporary, pending;
  std::unique_ptr<Digest> hash;
  size_t next = 0; uint64_t offset = 0;
  bool finished = false;
  void check_stage() const {
    struct stat current{};
    require(::fstatat(root.value, temporary.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISDIR(current.st_mode) && current.st_ino == stat_fd(stage.value).st_ino &&
            current.st_dev == stat_fd(stage.value).st_dev, "destination_changed");
    require(::fstatat(stage.value, "payload", &current, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISDIR(current.st_mode) && current.st_ino == stat_fd(payload.value).st_ino &&
            current.st_dev == stat_fd(payload.value).st_dev, "destination_changed");
    if (file.value >= 0) {
      require(::fstatat(stage.value, pending.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 &&
              S_ISREG(current.st_mode) && current.st_ino == stat_fd(file.value).st_ino &&
              current.st_dev == stat_fd(file.value).st_dev, "destination_changed");
    }
  }
  void prepare() {
    while (next < entries.size() && entries[next].directory) {
      auto p = components(entries[next].path); auto dir = descend(payload.value, p, p.size() - 1);
      require(::mkdirat(dir.value, p.back().c_str(), 0700) == 0, "create_directory_failed"); ++next;
    }
    if (next == entries.size()) return;
    pending = ".part-" + random_id();
    file = Fd(::openat(stage.value, pending.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    require(file.value >= 0, "create_file_failed"); hash = std::make_unique<Digest>();
  }
public:
  std::vector<Entry> entries;
  Receiver(const std::string &destination, std::vector<Entry> manifest) : Receiver(open_directory(destination), std::move(manifest)) {}
  Receiver(Fd destination, std::vector<Entry> manifest) : root(std::move(destination)), entries(std::move(manifest)) {
    validate_manifest(entries);
    // This owner cleans only its own staging; unrelated abandoned transfers are preserved.
    temporary = ".farloom-transfer-" + random_id();
    require(::mkdirat(root.value, temporary.c_str(), 0700) == 0, "create_stage_failed");
    try {
      stage = Fd(::openat(root.value, temporary.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
      require(stage.value >= 0, "create_stage_failed");
      owner = Fd(::openat(stage.value, ".owner", O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
      require(owner.value >= 0 && ::flock(owner.value, LOCK_EX | LOCK_NB) == 0 &&
              ::write(owner.value, "farloom-files-v1\n", 17) == 17, "create_stage_failed");
      require(::mkdirat(stage.value, "payload", 0700) == 0, "create_stage_failed");
      payload = Fd(::openat(stage.value, "payload", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
      require(payload.value >= 0, "create_stage_failed"); prepare();
    } catch (...) { erase_tree(root.value, temporary); throw; }
  }
  ~Receiver() {
    struct stat current{}, expected{};
    if (!temporary.empty() && ::fstatat(root.value, temporary.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 &&
        ::fstat(stage.value, &expected) == 0 && current.st_ino == expected.st_ino && current.st_dev == expected.st_dev)
      erase_tree(root.value, temporary);
  }
  void write(size_t index, uint64_t position, const std::string &bytes) {
    check_stage();
    require(!finished && index == next && next < entries.size() && position == offset &&
            !bytes.empty() && bytes.size() <= chunk_limit && bytes.size() <= entries[next].size - offset, "block_order_or_length");
    size_t written = 0;
    while (written < bytes.size()) {
      auto n = ::write(file.value, bytes.data() + written, bytes.size() - written);
      if (n < 0 && errno == EINTR) continue;
      require(n > 0, "write_failed"); written += size_t(n);
    }
    hash->add(bytes); offset += bytes.size();
  }
  void finish_file(size_t index, const std::string &digest) {
    check_stage();
    require(!finished && next == index && next < entries.size() && offset == entries[next].size, "incomplete_file");
    require(digest.size() == 64 && hash->finish() == digest, "digest_mismatch");
    require(::fsync(file.value) == 0, "sync_failed");
    auto p = components(entries[next].path); auto dir = descend(payload.value, p, p.size() - 1);
    require(::syscall(SYS_renameat2, stage.value, pending.c_str(), dir.value, p.back().c_str(), 1) == 0, "commit_file_failed");
    file = Fd(); pending.clear(); hash.reset(); offset = 0; ++next; prepare();
  }
  using Fence = std::function<void(const std::function<void()> &)>;
  std::string commit(const std::string &conflict, const Fence &fence = [](const auto &run) { run(); }) {
    require(!finished && next == entries.size(), "incomplete_transfer");
    require(conflict == "rename" || conflict == "skip", "invalid_conflict_policy");
    check_stage();
    require(::fsync(stage.value) == 0, "sync_failed");
    std::string name = entries.front().path;
    for (int attempt = 0; attempt < 1000; ++attempt) {
      auto candidate = attempt ? name + " (" + std::to_string(attempt) + ")" : name;
      require(candidate.size() <= 255, "conflict_name_too_long");
      int result = -1, failure = 0;
      fence([&] { result = int(::syscall(SYS_renameat2, payload.value, name.c_str(), root.value, candidate.c_str(), 1)); failure = errno; });
      if (result == 0) {
        // A successful rename is the commit point. Never report cancellation or
        // delete the user's completed item after this point.
        finished = true; erase_tree(root.value, temporary); temporary.clear();
        ::fsync(root.value); return candidate;
      }
      require(failure == EEXIST || failure == ENOTEMPTY, "commit_failed");
      if (conflict == "skip") { finished = true; erase_tree(root.value, temporary); temporary.clear(); return {}; }
    }
    throw Error("too_many_conflicts");
  }
};
} // namespace farloom_files
