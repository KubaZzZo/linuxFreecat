#pragma once
#include "io.hpp"
#include <maxminddb.h>
#include <mutex>
#include <sstream>

struct CoreLog {
  mutex guard;
  vector<string> lines;
  void append(string line) {
    if (line.empty() || !g_utf8_validate(line.c_str(), line.size(), nullptr)) return;
    auto lower = line;
    for (auto &c : lower) c = g_ascii_tolower(c);
    for (auto key : {"://", "token", "password", "secret", "authorization", "uuid",
                     "passwd", "cookie", "private-key", "bearer ", "subscription", "?"})
      if (lower.find(key) != string::npos) return;
    lock_guard<mutex> lock(guard);
    if (lines.size() == 100) lines.erase(lines.begin());
    lines.push_back(move(line));
  }
  vector<string> take() {
    lock_guard<mutex> lock(guard);
    vector<string> result;
    result.swap(lines);
    return result;
  }
  void drain(int fd) {
    char buf[4096];
    string line;
    while (true) {
      auto size = read(fd, buf, sizeof buf);
      if (size < 0 && errno == EINTR) continue;
      if (size <= 0) break;
      for (int i = 0; i < size; ++i) {
        if (buf[i] == '\n') {
          if (line.size() < 2048) append(line);
          line.clear();
        } else if (line.size() < 2048) line += buf[i];
      }
    }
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
  static ConnectionList fetch(const string &key) {
    return decode(parse(request(local + "/connections", "GET", "",
                                "Authorization: Bearer " + key).data).get());
  }
};
