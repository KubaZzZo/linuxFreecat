#pragma once
#include "io.hpp"
#include <array>
#include <sstream>

struct Network {
  struct Field { string key, title, hint; vector<string> values; };
  static const vector<Field> &schema() {
    static const vector<string> toggle{"true", "false"};
    static const vector<Field> fields{
      {"tcp-concurrent", "TCP 并发", "", toggle},
      {"unified-delay", "统一延迟", "", toggle},
      {"ipv6", "IPv6", "同步控制 DNS 与 TUN IPv6", toggle},
      {"sniffer", "流量嗅探", "", toggle},
      {"find-process-mode", "进程匹配", "", {"strict", "always", "off"}},
      {"stack", "TUN 协议栈", "默认 mixed", {"mixed", "system", "gvisor"}},
      {"dns-protection", "DNS 防泄漏", "默认使用加密 DNS，接管系统查询需开启 TUN", toggle},
      {"dns-mode", "DNS 模式", "指定后启用 DNS", {"fake-ip", "redir-host"}},
      {"nameserver", "DNS 服务器", "保护开启时仅允许 HTTPS，多个地址用英文逗号分隔", {}},
      {"route-address", "TUN 路由", "CIDR 列表，如 0.0.0.0/0,::/0", {}},
      {"interface-name", "出站网卡", "如 eth0", {}},
      {"bypass", "追加代理绕过", "如 *.example.org,192.0.2.0/24", {}},
      {"url0", "主测速地址", "HTTPS，返回 204，默认 Google", {}},
      {"url1", "备用测速地址", "HTTPS，返回 204，默认 Cloudflare", {}}
    };
    return fields;
  }
  map<string, string> values;
  string get(string key, string fallback = "") const {
    auto it = values.find(key);
    return it == values.end() ? fallback : it->second;
  }
  string url(int i) const {
    return i ? get("url1", "https://cp.cloudflare.com/generate_204")
             : get("url0", "https://www.gstatic.com/generate_204");
  }
  vector<string> list(string key) const {
    vector<string> result;
    istringstream input(get(key));
    string item;
    while (getline(input, item, ',')) {
      g_strstrip(item.data());
      item.resize(strlen(item.c_str()));
      if (item.empty()) throw Error("列表不能包含空项");
      result.push_back(item);
    }
    return result;
  }
  bool protectDns() const {
    return get("dns-protection") != "false";
  }
  void validate() const {
    for (auto &f : schema()) {
      auto s = get(f.key);
      if (s.empty()) continue;
      auto fail = [&] { throw Error(f.title + "格式不正确"); };
      if (s.size() > 2048 || s.back() == ',' || s.find('\0') != string::npos) fail();
      if (!f.values.empty()) {
        if (find(f.values.begin(), f.values.end(), s) == f.values.end()) fail();
      } else if (f.key == "interface-name") {
        if (s.size() > 15 || s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != string::npos) fail();
      } else if (f.key == "url0" || f.key == "url1") {
        if (!trusted(s) || s.find('?') != string::npos) fail();
      } else for (auto &item : list(f.key)) {
        if (f.key == "nameserver") {
          if (protectDns() && (item == "system" || g_hostname_is_ip_address(item.c_str())))
            throw Error("DNS 防泄漏需要 HTTPS 地址，请清空 DNS 服务器以使用默认加密上游");
          if (item != "system" && !g_hostname_is_ip_address(item.c_str()) &&
              !(trusted(item) && item.find('?') == string::npos)) fail();
        } else if (f.key == "route-address" || item.find('/') != string::npos) {
          auto mask = g_inet_address_mask_new_from_string(item.c_str(), nullptr);
          if (!mask) fail();
          g_object_unref(mask);
          if (item.find('/') == string::npos) fail();
          if (f.key == "route-address" && get("ipv6") == "false" && item.find(':') != string::npos)
            throw Error("关闭 IPv6 后请移除 IPv6 路由");
        } else if (!g_hostname_is_ip_address(item.c_str())) {
          auto host = item.substr(item.rfind("*.", 0) == 0 ? 2 : 0);
          if (host.empty() || !all_of(host.begin(), host.end(), [](unsigned char c) {
            return g_ascii_isalnum(c) || c == '-' || c == '.';
          })) fail();
        }
      }
    }
  }
};
