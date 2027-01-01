#pragma once
#include "network.hpp"
#include "overrides.hpp"
#include <array>
#include <string_view>

// Name, port, SNI, UDP and certificate policy must all match.
using TrojanHosts = map<array<string, 5>, string>;

struct Options {
  int port = 7890;
  string mode = "rule";
  bool tun = false, lan = false;
  shared_ptr<const TrojanHosts> trojanHosts;
  bool preferOriginal = false;
  string fallbackVersion; // Digest of an explicitly supplied fallback YAML.
  string provider;
  Network net;
  shared_ptr<const Overrides> overrides;
};
struct Catalog {
  set<string> nodes, groups, providers;
  set<string> geo;
  map<string, string> endpoints;
  map<string, string> matched;
};
struct ProfileYaml {
  ProfileYaml(const ProfileYaml &) = delete;
  ProfileYaml &operator=(const ProfileYaml &) = delete;
  yaml_document_t document{};
  unique_ptr<yaml_document_t, decltype(&yaml_document_delete)> guard{nullptr, yaml_document_delete};
  yaml_node_t *root = nullptr;
  yaml_node_t *node(int id) { return yaml_document_get_node(&document, id); }

  explicit ProfileYaml(const string &response) {
    auto raw = subscriptionBody(response, 8 << 20);
    yaml_parser_t parser{};
    if (!yaml_parser_initialize(&parser)) throw Error("无法初始化 YAML 解析器");
    yaml_parser_set_input_string(&parser, (const unsigned char *)raw.data(), raw.size());
    if (!yaml_parser_load(&parser, &document)) {
      yaml_parser_delete(&parser);
      throw Error("订阅不是有效 YAML");
    }
    yaml_document_t extra{};
    bool single = yaml_parser_load(&parser, &extra) &&
                  !yaml_document_get_root_node(&extra);
    yaml_document_delete(&extra);
    yaml_parser_delete(&parser);
    guard.reset(&document);
    root = node(1);
    if (!single || !root || root->type != YAML_MAPPING_NODE)
      throw Error("订阅格式不正确");
  }
  static string text(yaml_node_t *n) {
    if (!n || n->type != YAML_SCALAR_NODE || !n->data.scalar.value)
      return string();
    return g_utf8_validate((const char *)n->data.scalar.value, n->data.scalar.length, nullptr)
        ? string((const char *)n->data.scalar.value, n->data.scalar.length) : string();
  }
  static string required(yaml_node_t *n) {
    auto v = text(n);
    if (v.find_first_not_of(" \t\r\n") == string::npos ||
        v.find('\0') != string::npos ||
        (n->data.scalar.style == YAML_PLAIN_SCALAR_STYLE &&
         (v == "null" || v == "Null" || v == "NULL" || v == "~" ||
          v == "true" || v == "false" || v.find_first_not_of("0123456789") == string::npos)))
      throw Error("订阅字段需要非空字符串");
    return v;
  }
  using Fields = map<string, yaml_node_t *>;
  Fields fields(yaml_node_t *m) {
    Fields result;
    if (!m || m->type != YAML_MAPPING_NODE)
      throw Error("订阅字段需要映射");
    for (auto p = m->data.mapping.pairs.start; p != m->data.mapping.pairs.top; ++p)
      if (!result.emplace(required(node(p->key)), node(p->value)).second)
        throw Error("订阅包含重复键");
    return result;
  }
  template<class Visit> void each(yaml_node_t *seq, Visit visit) {
    if (!seq) return;
    if (seq->type != YAML_SEQUENCE_NODE)
      throw Error("订阅字段需要列表");
    for (auto i = seq->data.sequence.items.start; i != seq->data.sequence.items.top; ++i)
      visit(node(*i));
  }

  // Inspect only sections that can reference Geo data. YAML aliases can
  // share nodes or form cycles, so visit each node at most once.
  set<string> geoFiles(Fields &top) {
    set<string> files;
    auto mode = text(top["geodata-mode"]);
    string ip = !g_ascii_strcasecmp(mode.c_str(), "true") ? "geoip.dat" : "geoip.metadb";
    vector<yaml_node_t *> pending;
    for (auto key : {"rules", "sub-rules", "rule-providers", "dns", "sniffer"})
      if (top[key]) pending.push_back(top[key]);
    set<yaml_node_t *> seen;
    while (!pending.empty()) {
      auto item = pending.back();
      pending.pop_back();
      if (!seen.insert(item).second) continue;
      if (item->type == YAML_MAPPING_NODE) {
        for (auto p = item->data.mapping.pairs.start; p != item->data.mapping.pairs.top; ++p) {
          pending.push_back(node(p->key));
          pending.push_back(node(p->value));
        }
      } else if (item->type == YAML_SEQUENCE_NODE) {
        each(item, [&](auto child) { pending.push_back(child); });
      } else {
        auto rule = text(item);
        rule.erase(remove_if(rule.begin(), rule.end(), [](unsigned char c) { return g_ascii_isspace(c); }), rule.end());
        for (char &c : rule) c = g_ascii_toupper(c);
        if (rule.rfind("GEOSITE:", 0) == 0) files.insert("geosite.dat");
        if (rule.rfind("GEOIP:", 0) == 0 && rule != "GEOIP:LAN") files.insert(ip);
        // Include nested AND/OR/NOT predicates and source-address rules.
        for (size_t pos = 0; pos < rule.size(); ++pos) {
          if (pos && rule[pos - 1] != '(') continue;
          auto type = string_view(rule).substr(pos);
          if (type.substr(0, 4) == "SRC-") type.remove_prefix(4);
          if (type.substr(0, 8) == "GEOSITE,") files.insert("geosite.dat");
          if (type.substr(0, 7) == "IP-ASN,") files.insert("GeoLite2-ASN.mmdb");
          if (type.substr(0, 6) == "GEOIP," && type.substr(6, 4) != "LAN," &&
              type.substr(6, 4) != "LAN)" && type != "GEOIP,LAN") files.insert(ip);
        }
      }
    }
    auto nonempty = [](yaml_node_t *v) {
      return v && v->type == YAML_SEQUENCE_NODE &&
             v->data.sequence.items.start != v->data.sequence.items.top;
    };
    if (top["dns"]) {
      auto dns = fields(top["dns"]);
      if (nonempty(dns["fallback"])) {
        // Mihomo enables the country filter by default with DNS fallback.
        auto filter = dns["fallback-filter"];
        auto f = filter && filter->type == YAML_MAPPING_NODE ? fields(filter) : Fields{};
        if (g_ascii_strcasecmp(text(f["geoip"]).c_str(), "false")) files.insert(ip);
        if (nonempty(f["geosite"])) files.insert("geosite.dat");
      }
    }
    return files;
  }

  Json inventory() {
    auto top = fields(root);
    auto result = own(json_object_new_object());
    auto count = [&](const char *key, size_t value) {
      json_object_object_add(result.get(), key, json_object_new_int64(value));
    };
    auto enabled = [](yaml_node_t *v) {
      return v && v->type == YAML_SCALAR_NODE &&
             v->data.scalar.style == YAML_PLAIN_SCALAR_STYLE &&
             !g_ascii_strcasecmp(text(v).c_str(), "true");
    };
    // Never copy arbitrary subscription strings into diagnostic output.
    static const set<string> protocols = {
      "direct", "reject", "dns", "ss", "ssr", "vmess", "vless", "trojan",
      "wireguard", "ssh", "http", "socks5", "hysteria", "hysteria2", "tuic",
      "snell", "anytls", "mieru", "sudoku", "masque", "trusttunnel"
    };
    map<string, int> types;
    set<string> sni;
    size_t proxies = 0, udp = 0, skip = 0, rules = 0, processes = 0;
    each(top["proxies"], [&](auto entry) {
      auto f = fields(entry);
      auto type = required(f["type"]);
      ++types[protocols.count(type) ? type : "other"];
      ++proxies;
      udp += enabled(f["udp"]);
      skip += enabled(f["skip-cert-verify"]);
      auto name = text(f["sni"]);
      if (!name.empty()) sni.insert(name);
    });
    each(top["rules"], [&](auto entry) {
      ++rules;
      processes += required(entry).rfind("PROCESS-NAME,", 0) == 0;
    });
    count("proxy_count", proxies);
    auto byType = json_object_new_object();
    json_object_object_add(result.get(), "proxy_types", byType);
    for (auto &[type, total] : types)
      json_object_object_add(byType, type.c_str(), json_object_new_int(total));
    count("udp_proxy_count", udp);
    count("skip_verify_count", skip);
    count("sni_variant_count", sni.size());
    count("rule_count", rules);
    count("process_rule_count", processes);
    auto listen = json_object_new_object();
    json_object_object_add(result.get(), "listen", listen);
    for (auto key : {"mixed-port", "port", "socks-port"}) {
      auto port = text(top[key]);
      if (top[key] && (port.empty() || port.size() > 5 ||
          port.find_first_not_of("0123456789") != string::npos || stoi(port) > 65535))
        throw Error("监听端口无效");
      json_object_object_add(listen, key, top[key] ? json_object_new_int(stoi(port)) : nullptr);
    }
    json_object_object_add(listen, "allow-lan", json_object_new_boolean(enabled(top["allow-lan"])));
    bool tun = top["tun"] && enabled(fields(top["tun"])["enable"]);
    json_object_object_add(result.get(), "tun_enabled", json_object_new_boolean(tun));
    return result;
  }

  string dump();
  string render(const Options &, const string &, const string &, Catalog *, TrojanHosts *);
};

string runtimeYaml(const string &response, const Options &o, const string &secret,
                   const string &relayGroup = {}, Catalog *expected = nullptr,
                   TrojanHosts *snapshot = nullptr) {
  if (o.port < 1024 || o.port > 65535 || o.port == 9090)
    throw Error("混合端口无效");
  if (o.mode != "rule" && o.mode != "global" && o.mode != "direct")
    throw Error("模式无效");
  if (!relayGroup.empty() && (o.port == 7892 || o.tun || o.lan || o.mode != "rule"))
    throw Error("本机转发需要规则模式、关闭 TUN 和局域网并避开 7892 端口");
  return ProfileYaml(response).render(o, secret, relayGroup, expected, snapshot);
}

string ProfileYaml::render(const Options &o, const string &secret, const string &relayGroup,
                           Catalog *expected, TrojanHosts *snapshot) {
  o.net.validate();
  Catalog catalog;
  auto top = fields(root);
  if (auto providers = top["proxy-providers"]; providers && !snapshot) {
    for (auto &[name, entry] : fields(providers)) {
      auto f = fields(entry);
      auto type = required(f["type"]);
      if (type == "http") required(f["url"]);
      else if (type == "file") required(f["path"]);
      else if (type == "inline" && f["payload"]) {
        each(f["payload"], [&](auto item) {
          auto proxy = fields(item);
          required(proxy["name"]);
          required(proxy["type"]);
        });
        if (f["payload"]->data.sequence.items.start == f["payload"]->data.sequence.items.top)
          throw Error("空节点提供者");
      } else throw Error("节点提供者类型无效");
      catalog.providers.insert(name);
    }
  }
  vector<pair<yaml_node_pair_t *, string>> replacements;
  each(top["proxies"], [&](auto entry) {
    auto f = fields(entry);
    auto name = required(f["name"]);
    if (!catalog.nodes.insert(name).second)
      throw Error("节点名称重复");
    auto type = required(f["type"]);
    auto identify = [&](const string &host) {
      if (expected && !host.empty())
        catalog.endpoints[name] = type + '\0' + host + '\0' + text(f["port"]) + '\0' + text(f["sni"]);
    };
    identify(text(f["server"]));
    if (type != "direct" && type != "reject" && type != "dns" &&
        type != "wireguard" && type != "ssh" && type != "relay") {
      required(f["server"]);
      auto port = text(f["port"]);
      if (port.empty() || port.size() > 5 ||
          port.find_first_not_of("0123456789") != string::npos ||
          stoi(port) < 1 || stoi(port) > 65535)
        throw Error("节点端口无效");
      if (type == "trojan" && (snapshot || o.trojanHosts) && !subscriptionNotice(name)) {
        if (!snapshot && o.preferOriginal) {
          catalog.matched.emplace(name, text(f["server"]));
          return;
        }
        auto udp = text(f["udp"]), skip = text(f["skip-cert-verify"]);
        if (text(f["sni"]).empty() || (udp != "true" && udp != "false") ||
            (skip != "true" && skip != "false"))
          return;
        array<string, 5> key{required(f["name"]), port, required(f["sni"]), udp, skip};
        if (snapshot) {
          auto host = required(f["server"]);
          if (host.size() > 253 || host.find('.') == string::npos ||
              !all_of(host.begin(), host.end(), [](unsigned char c) {
                return g_ascii_isalnum(c) || c == '-' || c == '.';
              }) || g_hostname_is_ip_address(host.c_str()))
            throw Error("快照中的节点域名无效");
          snapshot->emplace(key, host);
        } else {
          auto match = o.trojanHosts->find(key);
          if (match == o.trojanHosts->end()) return;
          catalog.matched.emplace(key[0], match->second);
          identify(match->second);
          if (match->second != text(f["server"]))
            for (auto p = entry->data.mapping.pairs.start; p != entry->data.mapping.pairs.top; ++p)
              if (text(node(p->key)) == "server")
                replacements.emplace_back(p, match->second);
        }
      }
    }
  });
  if (snapshot) {
    if (snapshot->empty()) throw Error("快照没有可匹配的 Trojan 节点");
    return {};
  }
  if (catalog.nodes.empty() && catalog.providers.empty())
    throw Error("订阅没有节点或提供者");
  bool selected = false;
  each(top["proxy-groups"], [&](auto entry) {
    auto f = fields(entry);
    auto name = required(f["name"]);
    if (catalog.nodes.count(name) || !catalog.groups.insert(name).second)
      throw Error("策略组名称重复");
    auto type = required(f["type"]);
    if (name == relayGroup && type == "select") selected = true;
    each(f["proxies"], required);
    each(f["use"], [&](auto item) {
      if (!catalog.providers.count(required(item)))
        throw Error("策略组引用未知提供者");
    });
  });
  each(top["rules"], required);
  for (auto key : {"sniffer", "dns", "rule-providers"})
    if (top[key]) fields(top[key]);
  // Only compute Geo dependencies for DNS fields retained in the runtime.
  if (o.net.protectDns() && top["dns"]) {
    auto &entries = top["dns"]->data.mapping.pairs;
    const set<string> upstreamKeys = {
      "enable", "default-nameserver", "nameserver", "nameserver-policy",
      "proxy-server-nameserver", "proxy-server-nameserver-policy",
      "direct-nameserver", "direct-nameserver-follow-policy", "respect-rules",
      "fallback", "fallback-filter", "fallback-lazy-query", "<<"
    };
    entries.top = remove_if(entries.start, entries.top, [&](const auto &pair) {
      return upstreamKeys.count(text(node(pair.key)));
    });
  }
  if (expected) catalog.geo = geoFiles(top);
  bool interceptDns = o.tun;
  if (top["dns"]) {
    auto dns = fields(top["dns"]);
    auto listen = text(dns["listen"]);
    if (!o.lan && !listen.empty()) {
      auto colon = listen.rfind(':');
      auto host = listen.substr(0, colon);
      if (colon == string::npos || (host != "127.0.0.1" && host != "[::1]" && host != "localhost"))
        throw Error("DNS 监听地址必须为本机地址");
      auto port = listen.substr(colon + 1);
      if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != string::npos ||
          stoi(port) > 65535 || stoi(port) == o.port || stoi(port) == 9090)
        throw Error("DNS 监听端口无效或与代理、控制器端口冲突");
    }
    if (dns["enable"] && !g_ascii_strcasecmp(text(dns["enable"]).c_str(), "false"))
      interceptDns = false;
  }
  if (!o.provider.empty() && !catalog.providers.insert("FreeCat-local").second)
    throw Error("订阅已占用 FreeCat-local");
  if (o.overrides) {
    o.overrides->validate(catalog.nodes, catalog.groups);
    for (const auto &p : o.overrides->proxies) {
      catalog.nodes.insert(p.name);
      catalog.endpoints[p.name] = p.type + '\0' + p.server + '\0' + to_string(p.port) + '\0';
    }
  }
  if (expected) *expected = catalog;
  if (!relayGroup.empty() && !selected)
    throw Error("请先选择手动策略组");
  auto n = [&](int id) { return node(id); };
  auto stringNode = [&](const string &v, yaml_scalar_style_t style = YAML_SINGLE_QUOTED_SCALAR_STYLE) {
    return yaml_document_add_scalar(&document, (yaml_char_t *)YAML_STR_TAG, (yaml_char_t *)v.data(), v.size(), style);
  };
  auto keyNode = [&](const string &v) { return stringNode(v, YAML_PLAIN_SCALAR_STYLE); };
  auto prop = [&](int id, const string &key, const string &val) {
    yaml_document_append_mapping_pair(&document, id, keyNode(key), stringNode(val, key == "secret" ? YAML_SINGLE_QUOTED_SCALAR_STYLE : YAML_PLAIN_SCALAR_STYLE));
  };
  auto object = [&](const string &key) {
    int id = yaml_document_add_mapping(&document, (yaml_char_t *)YAML_MAP_TAG, YAML_BLOCK_MAPPING_STYLE);
    yaml_document_append_mapping_pair(&document, 1, keyNode(key), id);
    return id;
  };
  auto value = [&](int id, const string &key) {
    auto m = n(id);
    if (!m || m->type != YAML_MAPPING_NODE) return 0;
    for (auto p = m->data.mapping.pairs.start; p != m->data.mapping.pairs.top; ++p)
      if (text(n(p->key)) == key) return p->value;
    return 0;
  };
  // Drop client-owned listeners and controller endpoints only.
  const set<string> managed = {
    "port", "socks-port", "redir-port", "tproxy-port", "mixed-port",
    "bind-address", "allow-lan", "listeners", "tunnels", "ss-config",
    "vmess-config", "external-controller", "external-controller-tls",
    "external-controller-unix", "external-controller-pipe", "secret",
    "mode", "tun"
  };
  auto &pairs = root->data.mapping.pairs;
  pairs.top = remove_if(pairs.start, pairs.top, [&](const auto &pair) {
    return managed.count(text(node(pair.key)));
  });
  if (secret.empty()) throw Error("控制器密钥为空");
  // Replace only the mapping value. A scalar alias may also be used by SNI.
  for (auto &[pair, host] : replacements) {
    int id = stringNode(host);
    if (!id) throw Error("无法生成节点域名");
    pair->value = id;
  }
  if (!o.lan) prop(1, "bind-address", "127.0.0.1");
  prop(1, "mixed-port", to_string(o.port));
  prop(1, "allow-lan", o.lan ? "true" : "false");
  prop(1, "external-controller", "127.0.0.1:9090");
  prop(1, "secret", secret);
  prop(1, "mode", o.mode);
  int tun = object("tun"); prop(tun, "enable", o.tun ? "true" : "false");
  prop(tun, "stack", o.net.get("stack", "mixed")); prop(tun, "auto-route", "true"); prop(tun, "auto-detect-interface", o.net.get("interface-name").empty() ? "true" : "false");
  auto sequence = [&](int parent, const string &key, vector<string> values) {
    int seq = yaml_document_add_sequence(&document, (yaml_char_t *)YAML_SEQ_TAG, YAML_FLOW_SEQUENCE_STYLE);
    yaml_document_append_mapping_pair(&document, parent, keyNode(key), seq);
    for (auto &item : values) yaml_document_append_sequence_item(&document, seq, stringNode(item));
  };
  if (!o.provider.empty()) {
    int providers = value(1, "proxy-providers");
    if (!providers) providers = object("proxy-providers");
    int file = yaml_document_add_mapping(&document, (yaml_char_t *)YAML_MAP_TAG, YAML_BLOCK_MAPPING_STYLE);
    yaml_document_append_mapping_pair(&document, providers, keyNode("FreeCat-local"), file);
    prop(file, "type", "file");
    prop(file, "path", "./local-" + o.provider + ".yaml");
    auto groups = n(value(1, "proxy-groups"));
    bool added = false;
    if (groups && groups->type == YAML_SEQUENCE_NODE) {
      auto items = groups->data.sequence.items;
      for (auto i = items.start; i != items.top; ++i) {
        if (text(n(value(*i, "type"))) != "select") continue;
        int use = value(*i, "use");
        if (use) yaml_document_append_sequence_item(&document, use, stringNode("FreeCat-local"));
        else sequence(*i, "use", {"FreeCat-local"});
        added = true;
      }
    }
    if (!added) throw Error("本地提供者需要手动选择策略组");
  }
  auto removeKey = [&](int parent, string key) {
    auto &items = n(parent)->data.mapping.pairs;
    items.top = remove_if(items.start, items.top, [&](auto pair) { return text(n(pair.key)) == key; });
  };
  auto replace = [&](int parent, string key, string setting) {
    removeKey(parent, key);
    prop(parent, key, setting);
  };
  if (o.overrides && !o.overrides->empty()) {
    // Replace the top-level sequence only. Its old contents can be aliased
    // elsewhere in the subscription. Keep node IDs across libyaml allocations.
    auto extend = [&](const string &key, const vector<int> &extra, bool prepend) {
      if (extra.empty()) return;
      int old = value(1, key);
      int seq = yaml_document_add_sequence(&document, (yaml_char_t *)YAML_SEQ_TAG, YAML_BLOCK_SEQUENCE_STYLE);
      if (prepend) for (int id : extra) yaml_document_append_sequence_item(&document, seq, id);
      if (old) {
        auto items = n(old)->data.sequence.items;
        for (auto i = items.start; i != items.top; ++i) yaml_document_append_sequence_item(&document, seq, *i);
      }
      if (!prepend) for (int id : extra) yaml_document_append_sequence_item(&document, seq, id);
      removeKey(1, key);
      yaml_document_append_mapping_pair(&document, 1, keyNode(key), seq);
    };
    vector<int> proxies, rules;
    for (const auto &p : o.overrides->proxies) {
      int id = yaml_document_add_mapping(&document, (yaml_char_t *)YAML_MAP_TAG, YAML_BLOCK_MAPPING_STYLE);
      auto put = [&](const string &key, const string &v) {
        if (!v.empty()) yaml_document_append_mapping_pair(&document, id, keyNode(key), stringNode(v));
      };
      put("name", p.name);
      put("type", p.type);
      put("server", p.server);
      prop(id, "port", to_string(p.port));
      // Without UDP support Mihomo would send QUIC to a later rule.
      prop(id, "udp", "true");
      put("username", p.username);
      put("password", p.password);
      put("dialer-proxy", p.dialer);
      proxies.push_back(id);
    }
    for (const auto &r : o.overrides->rules) rules.push_back(stringNode(r.text()));
    extend("proxies", proxies, false);
    extend("rules", rules, true);
    // A subscription group used as a dialer must never select its own exit.
    if (auto groups = n(value(1, "proxy-groups")); groups && !proxies.empty()) {
      string exclude;
      for (const auto &p : o.overrides->proxies) {
        auto escaped = g_regex_escape_string(p.name.c_str(), -1);
        if (!exclude.empty()) exclude += '|';
        for (auto c : string(escaped)) {
          if (c == '`') exclude += "\\x60";
          else exclude += c;
        }
        g_free(escaped);
      }
      auto items = groups->data.sequence.items;
      for (auto i = items.start; i != items.top; ++i) {
        auto enabled = [&](const char *key) {
          return !g_ascii_strcasecmp(text(n(value(*i, key))).c_str(), "true");
        };
        if (!enabled("include-all") && !enabled("include-all-proxies")) continue;
        auto filter = text(n(value(*i, "exclude-filter")));
        if (!filter.empty()) filter += '`';
        filter += "^(?:" + exclude + ")$";
        removeKey(*i, "exclude-filter");
        yaml_document_append_mapping_pair(&document, *i, keyNode("exclude-filter"), stringNode(filter));
      }
    }
  }
  for (auto key : {"tcp-concurrent", "unified-delay", "ipv6", "find-process-mode"})
    if (!o.net.get(key).empty()) replace(1, key, o.net.get(key));
  if (auto iface = o.net.get("interface-name"); !iface.empty()) {
    removeKey(1, "interface-name");
    yaml_document_append_mapping_pair(&document, 1, keyNode("interface-name"), stringNode(iface));
  }
  if (auto enabled = o.net.get("sniffer"); !enabled.empty()) {
    int id = value(1, "sniffer");
    replace(id ? id : object("sniffer"), "enable", enabled);
  }
  if (!o.net.get("route-address").empty())
    sequence(tun, "route-address", o.net.list("route-address"));
  if (o.net.protectDns()) {
    int dns = value(1, "dns");
    if (!dns) dns = object("dns");
    prop(dns, "enable", "true");
    prop(dns, "respect-rules", "true");
    if (auto mode = o.net.get("dns-mode"); !mode.empty()) replace(dns, "enhanced-mode", mode);
    // Resolving the proxy itself must work before the proxy is available.
    const vector<string> bootstrap{"https://223.5.5.5/dns-query", "https://223.6.6.6/dns-query"};
    sequence(dns, "default-nameserver", bootstrap);
    sequence(dns, "proxy-server-nameserver", bootstrap);
    auto upstream = o.net.list("nameserver");
    if (upstream.empty()) upstream = {"https://1.1.1.1/dns-query", "https://8.8.8.8/dns-query"};
    sequence(dns, "nameserver", upstream);
    // Pin only opted-in DNS queries to their SOCKS5 exit. Keep bootstrap
    // resolution independent so the dialer can connect without a DNS loop.
    int policy = 0;
    if (o.overrides) for (const auto &rule : o.overrides->rules) {
      if (!rule.dnsViaTarget) continue;
      if (!policy) {
        policy = yaml_document_add_mapping(&document, (yaml_char_t *)YAML_MAP_TAG, YAML_BLOCK_MAPPING_STYLE);
        yaml_document_append_mapping_pair(&document, dns, keyNode("nameserver-policy"), policy);
      }
      auto pinned = upstream;
      for (auto &url : pinned) url += "#" + rule.target;
      sequence(policy, rule.dnsKey(), pinned);
    }
    if (o.tun) prop(tun, "strict-route", "true");
  } else if (!o.net.get("dns-mode").empty() || !o.net.get("nameserver").empty()) {
    int dns = value(1, "dns");
    if (!dns) dns = object("dns");
    replace(dns, "enable", "true");
    if (auto mode = o.net.get("dns-mode"); !mode.empty()) replace(dns, "enhanced-mode", mode);
    if (!o.net.get("nameserver").empty()) {
      removeKey(dns, "nameserver");
      sequence(dns, "nameserver", o.net.list("nameserver"));
    } else if (!value(dns, "nameserver")) sequence(dns, "nameserver", {"system"});
    interceptDns = o.tun;
  }
  if (interceptDns) {
    int dns = value(1, "dns");
    if (!dns) dns = object("dns");
    if (!value(dns, "enable")) prop(dns, "enable", "true");
    if (!value(dns, "nameserver")) sequence(dns, "nameserver", {"system"});
    sequence(tun, "dns-hijack", {"any:53", "tcp://any:53"});
  }
  if (value(1, "dns") && !o.net.get("ipv6").empty())
    replace(value(1, "dns"), "ipv6", o.net.get("ipv6"));
  if (o.tun && o.net.get("ipv6") != "false") {
    sequence(tun, "inet6-address", {"fdfe:dcba:9876::1/126"});
  }
  if (!relayGroup.empty()) {
    int p = value(1, "proxies"), g = value(1, "proxy-groups");
    int selected = 0;
    for (auto i = n(g)->data.sequence.items.start; i != n(g)->data.sequence.items.top; ++i) {
      if (text(n(value(*i, "name")) ) == relayGroup && text(n(value(*i, "type"))) == "select")
        selected = value(*i, "proxies");
    }
    if (!p || !selected) throw Error("请先选择手动策略组");
    int relay = yaml_document_add_mapping(&document, (yaml_char_t *)YAML_MAP_TAG, YAML_BLOCK_MAPPING_STYLE);
    prop(relay, "name", relayName); prop(relay, "type", "http"); prop(relay, "server", "127.0.0.1"); prop(relay, "port", "7892");
    yaml_document_append_sequence_item(&document, p, relay);
    yaml_document_append_sequence_item(&document, selected, stringNode(relayName));
  }
  return dump();
}

string ProfileYaml::dump() {
  string out;
  yaml_emitter_t emitter{};
  yaml_emitter_initialize(&emitter); yaml_emitter_set_unicode(&emitter, 1);
  yaml_emitter_set_output(&emitter, [](void *v, unsigned char *b, size_t n) { static_cast<string *>(v)->append((const char *)b, n); return 1; }, &out);
  bool ok = yaml_emitter_dump(&emitter, guard.release()) && yaml_emitter_close(&emitter);
  yaml_emitter_delete(&emitter);
  if (!ok) throw Error("无法生成内核配置");
  return out;
}

shared_ptr<const TrojanHosts> snapshotHosts(const string &source) {
  auto hosts = make_shared<TrojanHosts>();
  runtimeYaml(source, Options{}, {}, {}, nullptr, hosts.get());
  return hosts;
}

struct Desktop {
  bool active = false;
  int currentPort = 0;
  struct Setting {
    string schema, key, before, applied;
  };
  vector<Setting> changes;
  string kde;
  const string absent = "__freecat_missing_proxy_key__";
  function<string(vector<string>)> execute = command;
  vector<string> args(const Setting &s, bool write) const {
    if (kde.empty())
      return {"gsettings", write ? "set" : "get",
              "org.gnome.system.proxy" + s.schema, s.key};
    return {(write ? "kwriteconfig" : "kreadconfig") + kde,
            "--file",
            "kioslaverc",
            "--group",
            "Proxy Settings",
            "--key",
            s.key};
  }
  string read(const Setting &s) {
    auto a = args(s, false);
    if (!kde.empty())
      a.insert(a.end(), {"--default", absent});
    auto v = execute(a);
    if (!v.empty() && v.back() == '\n')
      v.pop_back();
    return v;
  }
  void write(const Setting &s, const string &v) {
    auto a = args(s, true);
    if (!kde.empty() && v == absent)
      a.push_back("--delete");
    else {
      if (!kde.empty())
        a.push_back("--");
      a.push_back(v);
    }
    execute(a);
  }
  void notify() {
    if (!kde.empty() && !findBin("dbus-send").empty())
      execute({"dbus-send", "--session", "--type=signal", "/KIO/Scheduler",
               "org.kde.KIO.Scheduler.reparseSlaveConfiguration", "string:"});
  }
  void restore() {
    // Release only values still owned by this session. Retry failed keys on
    // exit.
    for (auto it = changes.begin(); it != changes.end();) {
      try {
        if (read(*it) == it->applied)
          write(*it, it->before);
        it = changes.erase(it);
      } catch (const Error &) {
        ++it;
      }
    }
    active = !changes.empty();
    currentPort = 0;
    notify();
    if (active)
      throw Error("部分系统代理设置恢复失败，请检查桌面设置");
  }
  vector<string> currentBypass;
  void set(int port, vector<string> bypass = {}) {
    if (!port) {
      if (active)
        restore();
      return;
    }
    if (active && currentPort == port && bypass == currentBypass)
      return;
    if (active) {
      for (auto &s : changes)
        if (read(s) != s.applied) {
          restore();
          throw Error("系统代理已被修改，已停止接管");
        }
      restore();
    }
    auto desktop = g_getenv("XDG_CURRENT_DESKTOP");
    kde = desktop && string(desktop).find("KDE") != string::npos
              ? (findBin("kwriteconfig6").empty() ? "5" : "6")
              : "";
    auto install = [&](string schema, string key, string value) {
      Setting s{schema, key, "", value};
      s.before = read(s);
      if (s.before == value)
        return;
      write(s, value);
      changes.push_back(s);
    };
    string kdeExtra, gnomeExtra;
    for (auto &item : bypass) {
      kdeExtra += "," + item;
      gnomeExtra += ", '" + item + "'";
    }
    try {
      if (!kde.empty()) {
        for (string s : {"http", "https", "socks"})
          install("", s + "Proxy",
                  string(s == "socks" ? "socks" : "http") + "://127.0.0.1 " +
                      to_string(port));
        install("", "NoProxyFor",
                "localhost,127.0.0.0/8,::1,10.0.0.0/8,172.16.0.0/"
                "12,192.168.0.0/16" + kdeExtra);
        install("", "ProxyType", "1");
      } else {
        for (string s : {".http", ".https", ".socks"}) {
          install(s, "host", "'127.0.0.1'");
          install(s, "port", to_string(port));
        }
        install("", "ignore-hosts",
                "['localhost', '127.0.0.0/8', '::1', '10.0.0.0/8', "
                "'172.16.0.0/12', '192.168.0.0/16'" + gnomeExtra + "]");
        install("", "mode", "'manual'");
      }
      notify();
      active = true;
      currentPort = port;
      currentBypass = move(bypass);
    } catch (...) {
      restore();
      throw;
    }
  }
};
