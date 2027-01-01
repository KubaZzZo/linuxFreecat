#pragma once
#include "io.hpp"

const string relayName = "WSL · Windows FreeCat (7892)";
// Keep metadata entries in the original YAML so group references stay valid.
inline bool subscriptionNotice(const string &name) {
  for (auto prefix : {"剩余流量：", "剩余流量:", "距离下次重置剩余：",
                      "距离下次重置剩余:", "套餐到期：", "套餐到期:",
                      "🏠 网址：", "🪧 提示："})
    if (name.rfind(prefix, 0) == 0) return true;
  return false;
}

struct Overrides {
  struct Proxy {
    string name, type = "socks5", server;
    int port = 1080;
    string username, password, dialer;
  };
  struct Rule {
    string type = "DOMAIN-SUFFIX", value, target;
    bool dnsViaTarget = false;
    bool managed = false;
    string text() const { return type + "," + value + "," + target; }
    string dnsKey() const { return (type == "DOMAIN-SUFFIX" ? "+." : "") + value; }
  };
  vector<Proxy> proxies;
  vector<Rule> rules;
  struct Sync {
    string target;
    bool enabled = false;
    time_t checked = 0;
    set<string> excluded;
    bool due(time_t now) const {
      return enabled && !target.empty() && (!checked || checked > now || now - checked >= 86400);
    }
  } sync{};
  void addManual(Rule rule) {
    auto first = find_if(rules.begin(), rules.end(), [](const Rule &r) { return r.managed; });
    rules.insert(first, move(rule));
  }
  void detach(size_t index) {
    auto &rule = rules.at(index);
    if (rule.managed) sync.excluded.insert(rule.dnsKey());
    rule.managed = false;
  }
  bool empty() const { return proxies.empty() && rules.empty(); }

  static bool validHost(const string &s) {
    if (s.empty() || s.size() > 253 || s.front() == '.' || s.back() == '.' ||
        s.find("..") != string::npos) return false;
    return all_of(s.begin(), s.end(), [](unsigned char c) {
      return g_ascii_isalnum(c) || c == '-' || c == '.';
    });
  }
  void validate(const set<string> &nodes, const set<string> &groups) const {
    auto subscribed = [&](const string &name) { return nodes.count(name) || groups.count(name); };
    static const set<string> builtin{"DIRECT", "REJECT", "REJECT-DROP", "COMPATIBLE",
                                     "PASS", "PASS-RULE", "GLOBAL"};
    set<string> names;
    for (auto &p : proxies) {
      if (p.name.empty() || p.name.front() == ' ' || p.name.back() == ' ' ||
          p.name.find_first_of(",\r\n\t") != string::npos)
        throw Error("请填写节点名称，不能含逗号或首尾空格");
      if (p.name == relayName || subscriptionNotice(p.name)) throw Error("节点名称已保留 · " + p.name);
      if (subscribed(p.name)) throw Error("与订阅节点或策略组重名 · " + p.name);
      if (builtin.count(p.name) || !names.insert(p.name).second)
        throw Error("节点名已占用 · " + p.name);
      if (p.type != "socks5") throw Error("目前仅支持 SOCKS5 节点");
      if (!validHost(p.server) && !g_hostname_is_ip_address(p.server.c_str()))
        throw Error("服务器需填写 IP 地址或域名");
      if (p.port < 1 || p.port > 65535) throw Error("端口范围为 1–65535");
      if (p.username.size() > 255 || p.password.size() > 255 ||
          p.username.empty() != p.password.empty())
        throw Error("SOCKS5 用户名和密码需同时填写或留空，各限 255 字节");
      if (!p.dialer.empty() && (!subscribed(p.dialer) || subscriptionNotice(p.dialer)))
        throw Error("前置代理 dialer-proxy 不存在 · " + p.dialer);
    }
    set<string> dnsKeys;
    for (auto &r : rules) {
      if (r.type != "DOMAIN" && r.type != "DOMAIN-SUFFIX" && r.type != "DOMAIN-KEYWORD")
        throw Error("不支持的域名规则类型");
      if (r.value.empty() || r.value.find_first_of(", \t\r\n") != string::npos ||
          (r.type != "DOMAIN-KEYWORD" && !validHost(r.value)))
        throw Error("请填写单个域名或关键词，域名无需协议或通配符");
      if (r.target.find_first_of(",\r\n") != string::npos)
        throw Error("规则目标不能含逗号或换行");
      if (!names.count(r.target) && (!subscribed(r.target) || subscriptionNotice(r.target)))
        throw Error("规则目标不存在 · " + r.target);
      if (r.dnsViaTarget) {
        if (r.type == "DOMAIN-KEYWORD") throw Error("关键词规则不支持指定 DNS 出口");
        if (!names.count(r.target)) throw Error("DNS 出口请选择自定义节点");
        if (r.target.find_first_of("#&=%") != string::npos)
          throw Error("DNS 出口节点名不能含 #、&、= 或 %");
        auto key = r.dnsKey();
        for (auto &c : key) c = g_ascii_tolower(c);
        if (!dnsKeys.insert(key).second) throw Error("重复的 DNS 策略 · " + r.value);
      }
    }
  }

  Json json() const {
    auto result = own(json_object_new_object());
    auto nodes = json_object_new_array(), entries = json_object_new_array();
    json_object_object_add(result.get(), "proxies", nodes);
    json_object_object_add(result.get(), "rules", entries);
    auto add = [](J array, initializer_list<pair<const char *, string>> fields) {
      auto item = json_object_new_object();
      for (auto &[key, value] : fields)
        json_object_object_add(item, key, json_object_new_string(value.c_str()));
      json_object_array_add(array, item);
      return item;
    };
    for (auto &p : proxies) {
      auto item = add(nodes, {{"name", p.name}, {"type", p.type}, {"server", p.server},
                              {"username", p.username}, {"password", p.password}, {"dialer-proxy", p.dialer}});
      json_object_object_add(item, "port", json_object_new_int(p.port));
    }
    for (auto &r : rules) {
      auto item = add(entries, {{"type", r.type}, {"value", r.value}, {"target", r.target}});
      if (r.dnsViaTarget) json_object_object_add(item, "dns-via-target", json_object_new_boolean(true));
      if (r.managed) json_object_object_add(item, "openai-managed", json_object_new_boolean(true));
    }
    if (!sync.target.empty()) {
      auto info = json_object_new_object();
      json_object_object_add(result.get(), "openai-sync", info);
      json_object_object_add(info, "target", json_object_new_string(sync.target.c_str()));
      json_object_object_add(info, "enabled", json_object_new_boolean(sync.enabled));
      json_object_object_add(info, "checked", json_object_new_int64(sync.checked));
      auto excluded = json_object_new_array();
      for (const auto &key : sync.excluded) json_object_array_add(excluded, json_object_new_string(key.c_str()));
      json_object_object_add(info, "excluded", excluded);
    }
    return result;
  }
  static Overrides read(J root) {
    Overrides result;
    if (!root) return result;
    auto each = [&](const char *key, auto append) {
      auto items = field(root, key);
      if (!json_object_is_type(items, json_type_array)) throw Error("覆写列表格式无效");
      for (size_t i = 0; i < json_object_array_length(items); ++i) {
        auto item = json_object_array_get_idx(items, i);
        if (!json_object_is_type(item, json_type_object)) throw Error("覆写条目格式无效");
        append(item);
      }
    };
    each("proxies", [&](J p) {
      result.proxies.push_back({val(p, "name"), val(p, "type"), val(p, "server"),
        json_object_get_int(field(p, "port")), val(p, "username"), val(p, "password"), val(p, "dialer-proxy")});
    });
    each("rules", [&](J r) {
      auto dns = field(r, "dns-via-target");
      result.rules.push_back({val(r, "type"), val(r, "value"), val(r, "target"),
                              json_object_is_type(dns, json_type_boolean) && json_object_get_boolean(dns),
                              num(r, "openai-managed") == 1});
    });
    if (auto info = field(root, "openai-sync")) {
      result.sync.target = val(info, "target");
      result.sync.enabled = num(info, "enabled") == 1;
      result.sync.checked = num(info, "checked");
      auto excluded = field(info, "excluded");
      if (json_object_is_type(excluded, json_type_array))
        for (size_t i = 0; i < json_object_array_length(excluded); ++i)
          result.sync.excluded.insert(str(json_object_array_get_idx(excluded, i)));
    }
    return result;
  }
};
