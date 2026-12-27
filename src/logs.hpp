#pragma once
#include "io.hpp"
#include <memory>
#include <mutex>

string dateText(time_t t, const char *fmt) {
  tm dt{};
  char buf[80] = {};
  if (localtime_r(&t, &dt))
    strftime(buf, sizeof buf, fmt, &dt);
  return buf;
}

bool safeLogLine(const string &line) {
  if (line.empty() || line.size() >= 2048 || !g_utf8_validate(line.data(), line.size(), nullptr))
    return false;
  auto lower = line;
  size_t word = 0;
  for (auto &c : lower) {
    c = g_ascii_tolower(c);
    if (g_ascii_iscntrl(c) && c != '\t') return false;
    // Unlabelled API keys, access tokens and UUIDs can appear in error messages.
    if (g_ascii_isalnum(c) || c == '-' || c == '_') {
      if (++word >= 32) return false;
    } else word = 0;
  }
  for (auto key : {"://", "token", "password", "secret", "authorization", "uuid", "passwd",
                   "cookie", "private-key", "bearer ", "subscription", "?", "@", "jwt",
                   "api-key", "api_key", "apikey", "auth=", "credential", "private_key"})
    if (lower.find(key) != string::npos) return false;
  return true;
}

class LogArchive {
  mutex guard;
  fs::path current, older;

  static bool writeAll(int fd, const string &text) {
    size_t done = 0;
    while (done < text.size()) {
      auto n = write(fd, text.data() + done, text.size() - done);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) return false;
      done += n;
    }
    return true;
  }
  static bool regular(int fd, struct stat &info) {
    return fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
           info.st_uid == geteuid() && info.st_nlink == 1;
  }
  bool writeEntry(const string &entry) {
    constexpr int flags = O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    int fd = open(current.c_str(), flags, 0600);
    if (fd < 0) return false;
    struct stat info{};
    if (!regular(fd, info) || ((info.st_mode & 0777) != 0600 && fchmod(fd, 0600))) {
      close(fd);
      return false;
    }
    if (info.st_size > limit - static_cast<off_t>(entry.size())) {
      if (close(fd) || rename(current.c_str(), older.c_str())) return false;
      fd = open(current.c_str(), flags | O_EXCL, 0600);
      if (fd < 0) return false;
    }
    bool ok = writeAll(fd, entry);
    return close(fd) == 0 && ok;
  }
  static bool readPart(const fs::path &file, string &text) {
    int fd = open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT;
    struct stat info{};
    bool ok = regular(fd, info) && info.st_size <= limit;
    char buf[8192];
    while (ok && info.st_size > 0) {
      auto n = read(fd, buf, min<off_t>(sizeof buf, info.st_size));
      if (n < 0 && errno == EINTR) continue;
      ok = n > 0;
      if (ok) {
        text.append(buf, n);
        info.st_size -= n;
      }
    }
    close(fd);
    return ok;
  }

public:
  static constexpr off_t limit = 1 << 20;
  atomic<bool> writeFailed = false;
  explicit LogArchive(const fs::path &data)
      : current(data / "freecat.log"), older(data / "freecat.log.1") {}

  bool append(const string &level, const string &message) {
    if (!safeLogLine(message) || !safeLogLine(level)) return false;
    lock_guard<mutex> lock(guard);
    auto entry = dateText(time(nullptr), "%Y-%m-%d %H:%M:%S") + "  " + level + "  " + message + "\n";
    bool ok = writeEntry(entry);
    if (!ok) writeFailed = true;
    return ok;
  }
  bool clear() {
    lock_guard<mutex> lock(guard);
    bool ok = true;
    for (auto &path : {current, older})
      if (unlink(path.c_str()) && errno != ENOENT) ok = false;
    return ok;
  }
  void exportTo(const fs::path &path) {
    string text;
    {
      lock_guard<mutex> lock(guard);
      if (!readPart(older, text) || !readPart(current, text)) throw Error("读取历史日志失败");
    }
    if (text.empty()) throw Error("暂无可导出的日志");
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) throw Error(errno == EEXIST ? "文件已存在，请使用新文件名" : "创建日志文件失败");
    bool ok = writeAll(fd, text);
    if (close(fd) || !ok) {
      unlink(path.c_str());
      throw Error("导出日志失败");
    }
  }
};
