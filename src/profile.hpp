#pragma once
#include "io.hpp"

struct Options {
  int port = 7890;
  string mode = "rule";
  bool tun = false, lan = false;
};
string runtimeYaml(const string &raw, const Options &o, const string &secret) {
  if (o.port < 1024 || o.port > 65535 || o.port == 9090)
    throw Error("混合端口无效");
  if (o.mode != "rule" && o.mode != "global" && o.mode != "direct")
    throw Error("模式无效");
  yaml_parser_t p;
  yaml_parser_initialize(&p);
  yaml_parser_set_input_string(&p, (const unsigned char *)raw.data(),
                               raw.size());
  yaml_document_t doc;
  bool valid = yaml_parser_load(&p, &doc);
  yaml_parser_delete(&p);
  if (!valid)
    throw Error("订阅不是有效 YAML");
  auto guard = unique_ptr<yaml_document_t, decltype(&yaml_document_delete)>(
      &doc, yaml_document_delete);
  auto node = [&](int i) { return yaml_document_get_node(&doc, i); };
  auto root = node(1);
  if (!root || root->type != YAML_MAPPING_NODE)
    throw Error("订阅格式不正确");
  set<string> allowed = {"proxies",        "proxy-groups",    "rules",
                         "rule-providers", "proxy-providers", "dns",
                         "hosts",          "sniffer",         "geodata-mode",
                         "ipv6",           "sub-rules"};
  bool proxies = false;
  auto &pairs = root->data.mapping.pairs;
  pairs.top = remove_if(pairs.start, pairs.top, [&](yaml_node_pair_t pair) {
    auto k = node(pair.key);
    if (k->type != YAML_SCALAR_NODE)
      return true;
    string name = (char *)k->data.scalar.value;
    auto v = node(pair.value);
    if (name == "proxies")
      proxies = v->type == YAML_SEQUENCE_NODE &&
                v->data.sequence.items.top > v->data.sequence.items.start;
    if (name == "dns" && v->type == YAML_MAPPING_NODE) {
      auto &dns = v->data.mapping.pairs;
      dns.top = remove_if(dns.start, dns.top, [&](auto item) {
        auto key = node(item.key);
        return key->type == YAML_SCALAR_NODE &&
               string((char *)key->data.scalar.value) == "listen";
      });
    }
    return !allowed.count(name);
  });
  if (!proxies)
    throw Error("订阅没有可用节点，已保留旧配置");
  auto scalar = [&](string s) {
    return yaml_document_add_scalar(&doc, nullptr, (yaml_char_t *)s.data(),
                                    s.size(), YAML_PLAIN_SCALAR_STYLE);
  };
  auto put = [&](int id, string name, string value) {
    yaml_document_append_mapping_pair(&doc, id, scalar(name), scalar(value));
  };
  put(1, "mixed-port", to_string(o.port));
  put(1, "allow-lan", o.lan ? "true" : "false");
  put(1, "external-controller", "127.0.0.1:9090");
  put(1, "secret", secret);
  put(1, "mode", o.mode);
  int tun = yaml_document_add_mapping(&doc, nullptr, YAML_BLOCK_MAPPING_STYLE);
  yaml_document_append_mapping_pair(&doc, 1, scalar("tun"), tun);
  put(tun, "enable", o.tun ? "true" : "false");
  put(tun, "stack", "mixed");
  put(tun, "auto-route", "true");
  put(tun, "auto-detect-interface", "true");
  int seq = yaml_document_add_sequence(&doc, nullptr, YAML_FLOW_SEQUENCE_STYLE);
  yaml_document_append_sequence_item(&doc, seq, scalar("any:53"));
  yaml_document_append_mapping_pair(&doc, tun, scalar("dns-hijack"), seq);
  string out;
  yaml_emitter_t emitter;
  yaml_emitter_initialize(&emitter);
  yaml_emitter_set_unicode(&emitter, 1);
  yaml_emitter_set_output(
      &emitter,
      [](void *v, unsigned char *b, size_t n) {
        static_cast<string *>(v)->append((char *)b, n);
        return 1;
      },
      &out);
  valid = yaml_emitter_dump(&emitter, guard.release()) &&
          yaml_emitter_close(&emitter);
  yaml_emitter_delete(&emitter);
  if (!valid)
    throw Error("无法生成内核配置");
  return out;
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
