#pragma once
#include "updates.hpp"
#include <sstream>
#include <array>

struct RouteHistory {
  using Targets = array<map<string, int>, 2>;
  struct Sample {
    time_t at;
    int ms;
    array<int, 2> target{-1, -1}; // Google, Cloudflare. -1 means no sample.
  };
  using Series = vector<Sample>;
  static constexpr size_t limit = 20;
  static constexpr time_t retention = 7 * 86400;
  map<string, string> ids;
  map<string, Series> records;

  // Persist only opaque identifiers, timestamps and measurements.
  void bind(const map<string, string> &endpoints) {
    ids.clear();
    for (auto &[name, endpoint] : endpoints)
      ids[name] = sha(name + '\0' + endpoint);
  }
  static bool valid(Sample s, time_t now) {
    return s.at <= now && s.at > now - retention &&
           (s.ms == -2 || (s.ms >= 0 && s.ms <= 60000));
  }
  static void append(Series &items, Sample sample) {
    if (items.size() == limit) items.erase(items.begin());
    items.push_back(sample);
  }
  Series recent(const string &name, time_t now, int target = -1) const {
    Series result;
    auto key = ids.find(name);
    if (key == ids.end()) return result;
    auto found = records.find(key->second);
    if (found != records.end())
      for (auto sample : found->second) {
        if (target >= 0) sample.ms = sample.target.at(target);
        if (valid(sample, now)) result.push_back(sample);
      }
    return result;
  }
  struct Stats {
    int score = -1, successes = 0, average = 0, jitter = 0;
  };
  static Stats summarize(const Series &items) {
    Stats result;
    if (items.empty()) return result;
    int total = 0, variation = 0, last = 0;
    for (auto sample : items) {
      if (sample.ms <= 0) continue;
      total += sample.ms;
      if (last) variation += abs(last - sample.ms);
      last = sample.ms;
      ++result.successes;
    }
    int ok = result.successes;
    if (!ok) {
      result.score = 0;
      return result;
    }
    result.average = total / ok;
    result.jitter = variation / max(1, ok - 1);
    // Half the latency weight comes from the latest success. A timeout
    // lowers reliability but is never treated as a fast (zero ms) reply.
    double latency = (result.average + last) / 2.0;
    result.score = int(0.5 + 50.0 * ok / items.size() +
                       35.0 / (1 + latency / 200) + 15.0 / (1 + result.jitter / 80.0));
    return result;
  }
  int predicted(const string &name, int ms, time_t now, int target = -1) const {
    auto samples = recent(name, now);
    append(samples, {now, ms});
    int overall = summarize(samples).score;
    if (target < 0) return overall;
    auto specific = recent(name, now, target);
    append(specific, {now, ms});
    int score = specific.size() == 1 ? overall : (overall + summarize(specific).score + 1) / 2;
    // A successful fallback can hide repeated primary failures in the aggregate.
    // Soften the penalty for sparse histories with one assumed success.
    auto other = recent(name, now, 1 - target);
    int failures = count_if(other.begin(), other.end(), [](Sample s) { return s.ms <= 0; });
    return max(0, score - 15 * failures / (int(other.size()) + 1));
  }
  void load(const fs::path &path, time_t now) {
    error_code ec;
    if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) > (1 << 20)) return;
    ifstream file(path);
    string line;
    while (getline(file, line)) {
      istringstream in(line);
      string id, extra;
      Sample s{};
      if (!(in >> id >> s.at >> s.ms) || id.size() != 64 ||
          id.find_first_not_of("0123456789abcdef") != string::npos || !valid(s, now)) continue;
      in >> ws;
      if (!in.eof() && (!(in >> s.target[0] >> s.target[1]) || (in >> extra))) continue;
      if (any_of(s.target.begin(), s.target.end(), [](int ms) { return ms < -2 || ms > 60000; })) continue;
      append(records[id], s);
    }
  }
  void record(const fs::path &path, const map<string, int> &results, time_t now,
              const Targets &targets = {}) {
    bool changed = false;
    for (auto &[name, ms] : results) {
      auto it = ids.find(name);
      if (it == ids.end() || !valid({now, ms}, now)) continue;
      Sample sample{now, ms};
      for (size_t i = 0; i < targets.size(); ++i)
        if (targets[i].count(name)) sample.target[i] = targets[i].at(name);
      append(records[it->second], sample);
      changed = true;
    }
    if (!changed) return;
    vector<pair<time_t, string>> order;
    for (auto &[id, items] : records) {
      items.erase(remove_if(items.begin(), items.end(),
          [now](Sample s) { return !valid(s, now); }), items.end());
      order.emplace_back(items.empty() ? 0 : items.back().at, id);
    }
    sort(order.rbegin(), order.rend());
    string output;
    for (size_t i = 0; i < order.size(); ++i) {
      auto &[at, id] = order[i];
      if (!at || i >= 512) {
        records.erase(id);
        continue;
      }
      for (auto s : records.at(id))
        output += id + " " + to_string(s.at) + " " + to_string(s.ms) + " " +
                  to_string(s.target[0]) + " " + to_string(s.target[1]) + "\n";
    }
    try { save(path, output); }
    catch (const exception &) { /* History is optional, keep the in-memory samples. */ }
  }
};
