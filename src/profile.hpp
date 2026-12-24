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
  void set(int port) {
    string desktop =
        g_getenv("XDG_CURRENT_DESKTOP") ? g_getenv("XDG_CURRENT_DESKTOP") : "";
    string ignore =
        "localhost,127.0.0.0/8,::1,10.0.0.0/8,172.16.0.0/12,192.168.0.0/16";
    if (desktop.find("KDE") != string::npos) {
      auto bin =
          findBin("kwriteconfig6").empty() ? "kwriteconfig5" : "kwriteconfig6";
      auto write = [&](string k, string v) {
        command({bin, "--file", "kioslaverc", "--group", "Proxy Settings",
                 "--key", k, v});
      };
      if (port) {
        for (string s : {"http", "https", "socks"})
          write(s + "Proxy", string(s == "socks" ? "socks" : "http") +
                                 "://127.0.0.1 " + to_string(port));
        write("NoProxyFor", ignore);
      }
      write("ProxyType", port ? "1" : "0");
      active = port;
      if (!findBin("dbus-send").empty())
        command({"dbus-send", "--session", "--type=signal", "/KIO/Scheduler",
                 "org.kde.KIO.Scheduler.reparseSlaveConfiguration", "string:"});
    } else {
      auto write = [](string s, string key, string v) {
        command({"gsettings", "set", "org.gnome.system.proxy" + s, key, v});
      };
      if (port) {
        for (string s : {".http", ".https", ".socks"}) {
          write(s, "host", "127.0.0.1");
          write(s, "port", to_string(port));
        }
        write("", "ignore-hosts",
              "['localhost','127.0.0.0/8','::1','10.0.0.0/8','172.16.0.0/"
              "12','192.168.0.0/16']");
      }
      write("", "mode", port ? "manual" : "none");
      active = port;
    }
  }
};
