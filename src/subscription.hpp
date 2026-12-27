#pragma once
#include "io.hpp"
#include <mutex>
#include <optional>

namespace subscription {
// This file can only select a source already authorized by the client.
// Never deserialize a hostname, subscription URL or credential from it.
struct VerifiedRoute {
  string scope, member, source;
  time_t checked = 0;
  bool valid(const string &expected, time_t now) const {
    return !expected.empty() && expected == scope && member.size() == 64 &&
           checked > 0 && checked <= now && now - checked < 900;
  }
  static VerifiedRoute load(const fs::path &path) {
    try {
      if (!fs::is_regular_file(path) || fs::file_size(path) > 1024) return {};
      auto j = parse(readFile(path));
      return {val(j.get(),"scope"), val(j.get(),"member"), val(j.get(),"source"),
              num(j.get(),"checked")};
    } catch (const exception &) { return {}; }
  }
  void write(const fs::path &path) const {
    save(path, object({{"scope",scope},{"member",member},{"source",source},
                       {"checked",to_string(checked)}}));
  }
};
struct Download {
  Json metadata;
  Response body;
  string gateway;
};

// The account token belongs to the gateway only. The subscription URL
// carries its own authorization and is never printed or persisted here.
template<class Send>
Response fetch(J data, const string &agent, const Send &send) {
  string url = val(data, "subscribe_url");
  if (url.empty()) throw Error("账号暂无可用订阅");
  if (!trusted(url)) throw Error("订阅需要 HTTPS 域名");
  try {
    return send(url, "GET", "", "", agent);
  } catch (const HttpError &e) {
    if (e.status == 567 || e.status == 403)
      throw Error("订阅地址拒绝访问（HTTP " + to_string(e.status) +
                  "），请联系服务商确认订阅权限和地址");
    if (e.status == 401) throw Error("订阅地址授权失效，请刷新订阅或联系服务商");
    throw;
  }
}

// Only public, anonymous configuration GETs are raced. Custom gateways
// retain their configured order, and login is never submitted in parallel.
template<class Get>
string discover(vector<string> hosts, const string &preferred, const string &failed,
                const string &lastFailure, Get get) {
  vector<string> candidates;
  set<string> seen;
  for (auto h : hosts) {
    if (!h.empty() && h.back() == '/') h.pop_back();
    if (h != failed && trusted(h, true) && seen.insert(h).second)
      candidates.push_back(h);
  }
  auto rank = [&](const string &h) { return h == lastFailure ? 2 : h == preferred ? 0 : 1; };
  stable_sort(candidates.begin(), candidates.end(), [&](const auto &a, const auto &b) {
    return rank(a) < rank(b);
  });
  for (size_t base = 0; base < candidates.size() && !quitting; base += 3) {
    atomic<gint64> deadline{G_MAXINT64};
    mutex guard;
    string winner;
    vector<future<void>> jobs;
    for (size_t i = base; i < min(base + 3, candidates.size()); ++i) {
      jobs.push_back(async(launch::async, [&, h = candidates[i]] {
        try {
          auto response = parse(get(h + "/api/v1/guest/comm/config", deadline).data);
          if (!json_object_is_type(field(response.get(), "data"), json_type_object)) return;
          lock_guard<mutex> lock(guard);
          if (winner.empty() || rank(h) < rank(winner)) {
            winner = h;
            auto grace = rank(h) > rank(candidates[base]) ? 100000 : 0;
            deadline.store(min(deadline.load(), g_get_monotonic_time() + grace));
          }
        } catch (const HttpError &e) {
          if (e.status == 401 || e.status == 403 || e.status == 429 || e.status == 567) {
            deadline = 0;
            throw;
          }
        } catch (const TransportError &e) {
          if (e.code != CURLE_ABORTED_BY_CALLBACK && e.code != CURLE_COULDNT_RESOLVE_HOST &&
              e.code != CURLE_COULDNT_CONNECT && e.code != CURLE_OPERATION_TIMEDOUT &&
              e.code != CURLE_RECV_ERROR && e.code != CURLE_SEND_ERROR && e.code != CURLE_GOT_NOTHING) {
            deadline = 0;
            throw;
          }
        } catch (const Error &) {} // malformed public response
      }));
    }
    for (auto &job : jobs) job.get();
    if (!winner.empty() && !quitting) return winner;
  }
  throw Error("未找到可用网关");
}
}
