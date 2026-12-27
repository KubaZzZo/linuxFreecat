#pragma once
#include "logs.hpp"
#include <deque>
#include <maxminddb.h>
#include <sstream>

struct CoreLog {
  mutex guard;
  static constexpr size_t capacity = 2048;
  deque<string> lines;
  size_t dropped = 0;
  void append(string line, LogArchive *archive = nullptr) {
    if (!safeLogLine(line)) {
      // Keep only a fixed error description if the message contains a private URL.
      const char *reason = nullptr;
      for (auto text : {"TLS handshake timeout", "TLS handshake failed", "no such host",
                        "i/o timeout", "connection refused", "connection reset",
                        "network is unreachable", "context deadline exceeded"})
        if (line.find(text) != string::npos) {
          reason = text;
          break;
        }
      if (!reason) return;
      line = reason;
    }
    lock_guard<mutex> lock(guard);
    if (archive) archive->append("内核", line);
    if (lines.size() == capacity) {
      lines.pop_front();
      ++dropped;
    }
    lines.push_back(move(line));
  }
  vector<string> take(size_t *lost = nullptr) {
    lock_guard<mutex> lock(guard);
    if (lost) *lost = dropped;
    dropped = 0;
    vector<string> result(make_move_iterator(lines.begin()), make_move_iterator(lines.end()));
    lines.clear();
    return result;
  }
  bool clear(LogArchive &archive) {
    lock_guard<mutex> lock(guard);
    lines.clear();
    dropped = 0;
    return archive.clear();
  }
  void drain(int fd, LogArchive &archive) {
    char buf[4096];
    string line;
    while (true) {
      auto size = read(fd, buf, sizeof buf);
      if (size < 0 && errno == EINTR) continue;
      if (size <= 0) break;
      for (int i = 0; i < size; ++i) {
        if (buf[i] == '\n') {
          append(move(line), &archive);
          line.clear();
        } else if (line.size() < 2048) line += buf[i];
      }
    }
    if (!line.empty()) append(line, &archive);
    close(fd);
  }
};

struct Regions {
  MMDB_s db{};
  bool loaded;
  explicit Regions(const fs::path &path) : loaded(MMDB_open(path.c_str(), MMDB_MODE_MMAP, &db) == MMDB_SUCCESS) {}
  ~Regions() { if (loaded) MMDB_close(&db); }
  Regions(const Regions &) = delete;
  string lookup(const string &ip) {
    if (!loaded || !g_hostname_is_ip_address(ip.c_str())) return {};
    int gai = 0, error = 0;
    auto hit = MMDB_lookup_string(&db, ip.c_str(), &gai, &error);
    if (gai || error || !hit.found_entry) return {};
    MMDB_entry_data_s data{};
    if (MMDB_get_value(&hit.entry, &data, nullptr) != MMDB_SUCCESS) return {};
    if (data.type == MMDB_DATA_TYPE_MAP &&
        MMDB_get_value(&hit.entry, &data, "country", "iso_code", nullptr) != MMDB_SUCCESS) return {};
    if (data.type == MMDB_DATA_TYPE_ARRAY &&
        MMDB_get_value(&hit.entry, &data, "0", nullptr) != MMDB_SUCCESS) return {};
    if (data.type != MMDB_DATA_TYPE_UTF8_STRING || data.data_size > 12) return {};
    return string(data.utf8_string, data.data_size);
  }
};

struct Connection {
  string id, target, network;
  vector<string> chain;
  int64_t up = 0, down = 0;

  string ip{};
  double upRate = -1, downRate = -1;
  bool used(const string &group, const string &member) const {
    for (size_t i = 1; i < chain.size(); ++i)
      if (chain[i] == group && chain[i - 1] == member) return true;
    return false;
  }
  static bool safeId(const string &s) {
    return !s.empty() && s.size() <= 128 &&
           all_of(s.begin(), s.end(), [](unsigned char c) { return g_ascii_isalnum(c) || c == '-'; });
  }
};

struct ConnectionList {
  vector<Connection> rows;
  double sampledAt = 0;
  long rss = 0;
  int64_t up = 0, down = 0;
  static ConnectionList decode(J root) {
    ConnectionList list;
    list.up = num(root, "uploadTotal");
    list.down = num(root, "downloadTotal");
    auto items = field(root, "connections");
    if (!items) return list;
    if (!json_object_is_type(items, json_type_array)) throw Error("连接列表格式无效");
    for (size_t i = 0; i < json_object_array_length(items); ++i) {
      auto item = json_object_array_get_idx(items, i);
      Connection row;
      row.id = val(item, "id");
      if (!Connection::safeId(row.id)) continue;
      auto meta = field(item, "metadata");
      if (json_object_is_type(meta, json_type_object)) {
        row.ip = val(meta, "destinationIP");
        row.network = val(meta, "network");
        row.target = val(meta, "host");
        if (row.target.empty()) row.target = val(meta, "destinationIP");
        if (row.target.find(':') != string::npos) row.target = "[" + row.target + "]";
        row.target += ":" + val(meta, "destinationPort");
      }
      row.up = num(item, "upload");
      row.down = num(item, "download");
      auto chains = field(item, "chains");
      if (json_object_is_type(chains, json_type_array))
        for (size_t j = 0; j < json_object_array_length(chains); ++j)
          row.chain.push_back(str(json_object_array_get_idx(chains, j)));
      list.rows.push_back(move(row));
    }
    return list;
  }
  static ConnectionList inspect(string key, int pid, fs::path path) {
    auto list = fetch(key);
    sort(list.rows.begin(), list.rows.end(),
         [](const auto &a, const auto &b) { return a.id < b.id; });
    ifstream status("/proc/" + to_string(pid) + "/status");
    string word;
    while (status >> word)
      if (word == "VmRSS:") { status >> list.rss; break; }
    Regions regions(path);
    for (auto &row : list.rows) {
      auto region = regions.lookup(row.ip);
      if (!region.empty()) row.target += " · " + region;
    }
    return list;
  }
  // Both snapshots come from inspect(), in connection ID order.
  void sampleRates(const ConnectionList &previous, double seconds) {
    auto prior = previous.rows.begin();
    for (auto &row : rows) {
      row.upRate = row.downRate = -1;
      if (seconds <= 0 || seconds > 6) continue;
      while (prior != previous.rows.end() && prior->id < row.id) ++prior;
      if (prior == previous.rows.end() || prior->id != row.id) continue;
      row.upRate = max(0., (double(row.up) - prior->up) / seconds);
      row.downRate = max(0., (double(row.down) - prior->down) / seconds);
    }
  }
  static ConnectionList fetch(const string &key) {
    auto response = request(local + "/connections", "GET", "", "Authorization: Bearer " + key);
    const double received = g_get_monotonic_time() / 1000000.;
    auto list = decode(parse(response.data).get());
    list.sampledAt = received;
    return list;
  }
};
