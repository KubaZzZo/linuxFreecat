#pragma once
#include "overrides.hpp"
#include <sstream>

namespace openaiRules {
inline constexpr auto source = "https://raw.githubusercontent.com/MetaCubeX/meta-rules-dat/meta/geo/geosite/openai.list";
inline string lower(string s) {
  for (char &ch : s) ch = g_ascii_tolower(ch);
  return s;
}
inline bool within(const string &host, const string &root) {
  return host == root || (host.size() > root.size() &&
      host.compare(host.size()-root.size()-1, string::npos, "." + root) == 0);
}
// Only a dedicated namespace may supply suffixes. Shared services are
// limited to individual tenant hosts, never an entire provider domain.
inline bool dedicated(const string &host, bool suffix) {
  static const vector<string> roots = {
    "chatgpt.com", "openai.com", "oaistatic.com", "oaiusercontent.com", "oaistatsig.com",
    "openaimerge.com", "chat.com", "searchgpt.com", "chatgpt.site", "chatgptatlas.com",
    "sora.com", "openai.org", "openaifoundation.org", "crixet.com", "openai.fm",
    "chatgpt.livekit.cloud", "openai.com.cdn.cloudflare.net"};
  for (auto &root : roots) if (within(host, root)) return true;
  if (suffix) return false;
  static const set<string> tenants = {"o207216.ingest.sentry.io", "o207216.ingest.us.sentry.io",
    "o33249.ingest.sentry.io", "o33249.ingest.us.sentry.io", "openai.qualtrics.com",
    "openai-api.arkoselabs.com", "openaicom.imgix.net", "production-openaicom-storage.azureedge.net"};
  if (tenants.count(host)) return true;
  if (host.rfind("openai", 0) != 0 && host.rfind("chatgpt-", 0) != 0) return false;
  for (auto root : {"azureedge.net", "blob.core.windows.net", "azurefd.net", "webpubsub.azure.com"})
    if (within(host, root) && (host.find('.') == host.size() - strlen(root) - 1 ||
        (string(root) == "azurefd.net" && host.find(".z01.") == host.find('.')))) return true;
  return false;
}
struct Feed {
  set<string> keys;
  set<string> skipped;
  string filtered() const {
    string result;
    for (auto &key : skipped) {
      if (result.size() > 300) { result += "…"; break; }
      if (!result.empty()) result += "、";
      result += key;
    }
    return result;
  }
};
inline Feed decode(const string &body) {
  if (body.size() > 65536 || body.find('\0') != string::npos) throw Error("域名清单大小或格式异常");
  istringstream input(body);
  Feed result;
  string line;
  while (getline(input, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    line = lower(line);
    bool suffix = line.rfind("+.", 0) == 0;
    string host = suffix ? line.substr(2) : line;
    if (!Overrides::validHost(host) || host.find('.') == string::npos || g_hostname_is_ip_address(host.c_str()))
      throw Error("域名清单含无效条目");
    istringstream labels(host);
    string label;
    while (getline(labels, label, '.'))
      if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-')
        throw Error("域名清单含无效标签");
    if (!dedicated(host, suffix)) { result.skipped.insert(line); continue; }
    result.keys.insert(line);
    if (result.keys.size() > 256) throw Error("域名清单条目过多");
  }
  for (auto core : {"+.chatgpt.com", "+.openai.com", "+.oaistatic.com", "+.oaiusercontent.com"})
    if (!result.keys.count(core)) throw Error("域名清单缺少核心域名");
  return result;
}
inline size_t countManaged(const Overrides &o) {
  return count_if(o.rules.begin(), o.rules.end(), [](const auto &rule) { return rule.managed; });
}
inline bool merge(Overrides &o, const Feed &feed, const string &target, time_t now) {
  if (none_of(o.proxies.begin(), o.proxies.end(), [&](const auto &p) { return p.name == target; }))
    throw Error("请先选择有效的自定义节点");
  auto pending = feed.keys;
  for (auto &key : o.sync.excluded) pending.erase(key);
  auto manual = [&](const string &host, bool suffix) {
    return any_of(o.rules.begin(), o.rules.end(), [&](const auto &r) {
      return !r.managed && (r.type == "DOMAIN-SUFFIX" ? within(host, lower(r.value)) :
        r.type == "DOMAIN" ? !suffix && host == lower(r.value) : host.find(lower(r.value)) != string::npos);
    });
  };
  vector<Overrides::Rule> rules;
  size_t removed = 0, kept = 0;
  bool changed = false;
  for (auto rule : o.rules) {
    auto key = lower(rule.dnsKey());
    if (rule.managed) {
      if (!pending.erase(key) || manual(lower(rule.value), rule.type == "DOMAIN-SUFFIX")) { ++removed; continue; }
      ++kept;
      if (rule.target != target) changed = true;
      rule.target = target;
    } else if (rule.type != "DOMAIN-KEYWORD") {
      pending.erase(key);
    }
    rules.push_back(move(rule));
  }
  if (removed > 3 && removed > kept / 2) throw Error("清单一次移除过多域名，保留现有规则");
  for (const auto &key : pending) {
    bool suffix = key.rfind("+.", 0) == 0;
    auto host = suffix ? key.substr(2) : key;
    // A manual exception should not acquire a different DNS policy on refresh.
    if (manual(host, suffix)) continue;
    rules.push_back({suffix ? "DOMAIN-SUFFIX" : "DOMAIN", host, target, true, true});
    changed = true;
  }
  o.rules = move(rules);
  o.sync.target = target;
  o.sync.checked = now;
  return changed || removed;
}
} // namespace openaiRules
