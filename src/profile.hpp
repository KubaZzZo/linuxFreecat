#pragma once
#include "io.hpp"
#include <array>

// Name, port, SNI, UDP and certificate policy must all match.
using TrojanHosts = map<array<string, 5>, string>;

struct Options {
  int port = 7890;
  string mode = "rule";
  bool tun = false, lan = false;
  shared_ptr<const TrojanHosts> trojanHosts;
};
const string relayName = "WSL · Windows FreeCat (7892)";
struct Catalog {
  set<string> nodes, groups, providers;
  map<string, string> matched;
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
  auto raw = subscriptionBody(response, 8 << 20);
  yaml_parser_t parser{};
  yaml_parser_initialize(&parser);
  yaml_parser_set_input_string(&parser, (const unsigned char *)raw.data(), raw.size());
  yaml_document_t document{};
  if (!yaml_parser_load(&parser, &document)) {
    yaml_parser_delete(&parser);
    throw Error("订阅不是有效 YAML");
  }
  yaml_document_t extra{};
  bool single = yaml_parser_load(&parser, &extra) &&
                !yaml_document_get_root_node(&extra);
  yaml_document_delete(&extra);
  yaml_parser_delete(&parser);
  auto guard = unique_ptr<yaml_document_t, decltype(&yaml_document_delete)>(&document, yaml_document_delete);
  auto node = [&](int id) { return yaml_document_get_node(&document, id); };
  auto root = node(1);
  if (!single || !root || root->type != YAML_MAPPING_NODE)
    throw Error("订阅格式不正确");
  auto text = [](yaml_node_t *n) {
    if (!n || n->type != YAML_SCALAR_NODE || !n->data.scalar.value)
      return string();
    return g_utf8_validate((const char *)n->data.scalar.value, n->data.scalar.length, nullptr)
        ? string((const char *)n->data.scalar.value, n->data.scalar.length) : string();
  };
  auto required = [&](yaml_node_t *n) {
    auto v = text(n);
    if (v.find_first_not_of(" \t\r\n") == string::npos ||
        v.find('\0') != string::npos ||
        (n->data.scalar.style == YAML_PLAIN_SCALAR_STYLE &&
         (v == "null" || v == "Null" || v == "NULL" || v == "~" ||
          v == "true" || v == "false" || v.find_first_not_of("0123456789") == string::npos)))
      throw Error("订阅字段需要非空字符串");
    return v;
  };
  using Fields = map<string, yaml_node_t *>;
  auto fields = [&](yaml_node_t *m) {
    Fields result;
    if (!m || m->type != YAML_MAPPING_NODE)
      throw Error("订阅字段需要映射");
    for (auto p = m->data.mapping.pairs.start; p != m->data.mapping.pairs.top; ++p)
      if (!result.emplace(required(node(p->key)), node(p->value)).second)
        throw Error("订阅包含重复键");
    return result;
  };
  auto each = [&](yaml_node_t *seq, auto visit) {
    if (!seq) return;
    if (seq->type != YAML_SEQUENCE_NODE)
      throw Error("订阅字段需要列表");
    for (auto i = seq->data.sequence.items.start; i != seq->data.sequence.items.top; ++i)
      visit(node(*i));
  };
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
    if (!catalog.nodes.insert(required(f["name"])).second)
      throw Error("节点名称重复");
    auto type = required(f["type"]);
    if (type != "direct" && type != "reject" && type != "dns" &&
        type != "wireguard" && type != "ssh" && type != "relay") {
      required(f["server"]);
      auto port = text(f["port"]);
      if (port.empty() || port.size() > 5 ||
          port.find_first_not_of("0123456789") != string::npos ||
          stoi(port) < 1 || stoi(port) > 65535)
        throw Error("节点端口无效");
      if (type == "trojan" && (snapshot || o.trojanHosts)) {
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
  if (top["dns"] && !o.lan) {
    auto listen = fields(top["dns"])["listen"];
    if (listen && !text(listen).empty() &&
        text(listen).rfind("127.0.0.1:", 0) != 0 &&
        text(listen).rfind("[::1]:", 0) != 0 &&
        text(listen).rfind("localhost:", 0) != 0)
      throw Error("DNS 监听地址必须为本机地址");
  }
  if (expected) *expected = catalog;
  if (!relayGroup.empty() && !selected)
    throw Error("请先选择手动策略组");
  auto &n = node;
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
  prop(tun, "stack", "mixed"); prop(tun, "auto-route", "true"); prop(tun, "auto-detect-interface", "true");
  int seq = yaml_document_add_sequence(&document, (yaml_char_t *)YAML_SEQ_TAG, YAML_FLOW_SEQUENCE_STYLE);
  yaml_document_append_mapping_pair(&document, tun, keyNode("dns-hijack"), seq);
  yaml_document_append_sequence_item(&document, seq, stringNode("any:53"));
  if (o.tun) {
    int v6 = yaml_document_add_sequence(&document, (yaml_char_t *)YAML_SEQ_TAG, YAML_FLOW_SEQUENCE_STYLE);
    yaml_document_append_mapping_pair(&document, tun, keyNode("inet6-address"), v6);
    yaml_document_append_sequence_item(&document, v6, stringNode("fdfe:dcba:9876::1/126"));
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
  void set(int port) {
    if (!port) {
      if (active)
        restore();
      return;
    }
    if (active && currentPort == port)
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
    try {
      if (!kde.empty()) {
        for (string s : {"http", "https", "socks"})
          install("", s + "Proxy",
                  string(s == "socks" ? "socks" : "http") + "://127.0.0.1 " +
                      to_string(port));
        install("", "NoProxyFor",
                "localhost,127.0.0.0/8,::1,10.0.0.0/8,172.16.0.0/"
                "12,192.168.0.0/16");
        install("", "ProxyType", "1");
      } else {
        for (string s : {".http", ".https", ".socks"}) {
          install(s, "host", "'127.0.0.1'");
          install(s, "port", to_string(port));
        }
        install("", "ignore-hosts",
                "['localhost', '127.0.0.0/8', '::1', '10.0.0.0/8', "
                "'172.16.0.0/12', '192.168.0.0/16']");
        install("", "mode", "'manual'");
      }
      notify();
      active = true;
      currentPort = port;
    } catch (...) {
      restore();
      throw;
    }
  }
};
