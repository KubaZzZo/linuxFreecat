#include "client.hpp"
#include <poll.h>

// Hold an authenticated HTTPS tunnel open while checking both the routing
// decision and the Linux socket. Do not print endpoint names or credentials.
void auditTunnel(Client &c, const Catalog &catalog, const string &group,
                 const map<string,string> &pinned) {
  auto node = c.groups.at(group).current;
  auto host = catalog.matched.at(node);
  istringstream id(catalog.endpoints.at(node));
  string protocol, server, port;
  getline(id, protocol, '\0');
  getline(id, server, '\0');
  getline(id, port, '\0');
  if (protocol != "trojan" || server != host) throw Error("endpoint");
  unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(), curl_easy_cleanup);
  auto h = handle.get();
  if (!h) throw Error("curl");
  string proxy = "http://127.0.0.1:" + to_string(c.options.port);
  curl_easy_setopt(h, CURLOPT_URL, "https://www.google.com/generate_204");
  curl_easy_setopt(h, CURLOPT_PROXY, proxy.c_str());
  curl_easy_setopt(h, CURLOPT_NOPROXY, "");
  curl_easy_setopt(h, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
  curl_easy_setopt(h, CURLOPT_TIMEOUT, 12L);
  curl_easy_setopt(h, CURLOPT_CONNECT_ONLY, 1L);
  if (curl_easy_perform(h) != CURLE_OK) throw Error("TLS");
  long localPort = 0;
  curl_easy_getinfo(h, CURLINFO_LOCAL_PORT, &localPort);
  auto connections = c.api("/connections");
  auto items = field(connections.get(), "connections");
  bool routed = false;
  if (items && json_object_is_type(items, json_type_array))
    for (size_t i = 0; i < json_object_array_length(items); ++i) {
      auto item = json_object_array_get_idx(items, i);
      auto meta = field(item, "metadata");
      auto chain = field(item, "chains");
      if (localPort && num(meta, "sourcePort") == localPort &&
          val(meta, "host") == "www.google.com" && chain &&
          json_object_is_type(chain, json_type_array) && json_object_array_length(chain) &&
          str(json_object_array_get_idx(chain, 0)) == node) {
        routed = true;
      }
    }
  if (!routed) throw Error("chain");
  cout << "已核对 HTTPS 连接源端口和 Mihomo 实际节点" << endl;
  // Compare against the exact address pinned before startup, not a second DNS lookup.
  auto ip = pinned.at(host);
  auto sockets = command({"ss", "-Hntp", "state", "established", "dst", ip + ":" + port});
  if (sockets.find("pid=" + to_string(c.pid) + ",") == string::npos) throw Error("socket");
  auto route = command({"ip", "-4", "route", "get", ip});
  auto device = route.find(" dev eth");
  if (device == string::npos) throw Error("route");
  cout << "Linux Mihomo 进程直连匹配入口 IP 和端口，出口 "
       << route.substr(device + 5, route.find(' ', device + 5) - device - 5) << endl;
  curl_socket_t fd = CURL_SOCKET_BAD;
  curl_easy_getinfo(h, CURLINFO_ACTIVESOCKET, &fd);
  string requestText = "GET /generate_204 HTTP/1.1\r\nHost: www.google.com\r\nConnection: close\r\n\r\n";
  string response;
  auto deadline = g_get_monotonic_time() + 10000000;
  while (response.find("\r\n") == string::npos && response.size() < 4096) {
    if (g_get_monotonic_time() >= deadline) throw Error("timeout");
    size_t n = 0;
    char buf[512];
    bool reading = requestText.empty();
    auto code = reading ? curl_easy_recv(h, buf, sizeof(buf), &n)
                        : curl_easy_send(h, requestText.data(), requestText.size(), &n);
    if (code == CURLE_AGAIN) {
      pollfd wait{fd, short(reading ? POLLIN : POLLOUT), 0};
      poll(&wait, 1, 200);
      continue;
    }
    if (code != CURLE_OK || !n) throw Error("HTTP");
    if (reading) response.append(buf, n);
    else requestText.erase(0, n);
  }
  if (response.rfind("HTTP/1.1 204 ", 0) != 0) throw Error("status");
  cout << "同一 TLS 连接 www.google.com 返回 HTTP 204" << endl;
}

int main(int argc, char **argv) {
  if (curl_global_init(CURL_GLOBAL_DEFAULT)) return 2;
  const bool offline = argc == 2 && string(argv[1]) == "--self-test";
  const bool cached = argc > 1 && string(argv[1]) == "--cached";
  const bool session = argc > 1 && string(argv[1]) == "--session";
  const bool strict = argc == 4 && string(argv[3]) == "--strict";
  const bool bundled = argc > 1 && string(argv[argc - 1 - strict]) == "--trust-bundled";
  const char *stage = "初始化";
  try {
    Client c;
    map<string,string> pinned;
    if (argc == 2 && string(argv[1]) == "--resume-verified") {
      stage = "独立进程恢复已验证线路";
      if (!c.resumedRoute || c.options.port != 17890) throw Error("cache");
      auto source = c.routeSource();
      c.connectProxy(false, false);
      if (c.routeSource() != source ||
          Client::checkExit(c.options.port, "https://www.google.com/generate_204") != "通过")
        throw Error("recheck");
      cout << "新进程恢复入口缓存并复测通过，www.google.com 返回 204" << endl;
      return 0;
    }
    c.options.mode = "global";
    c.options.port = 17890;
    // Keep the original-subscription control independent of the desktop default.
    if (!strict) c.options.net.values["dns-protection"] = "false";
    if (!bundled) c.setAutomatic(false);
    else if (!c.automatic()) throw Error("automatic routing is not enabled by default");
    if (offline) {
      // Local placeholder only. No requests to the account service or exit sites.
      c.apply(c.options, "proxies:\n  - {name: local-test, type: socks5, server: 127.0.0.1, port: 1}\nrules: ['MATCH,DIRECT']\n");
    } else if (cached || session) {
      stage = "读取和校验缓存订阅";
      string source((istreambuf_iterator<char>(cin)), istreambuf_iterator<char>());
      if (source.empty()) throw Error("empty");
      if (session) {
        stage = "通过已有会话获取实时订阅";
        c.jwt = val(parse(source).get(), "jwt");
        if (c.jwt.empty()) throw Error("missing token");
        source = c.prefetchSubscription().get().body.data;
        cout << "已通过 WSL 登录会话下载实时订阅" << endl;
      } else {
        cout << "使用 WSL 本地缓存订阅，跳过账号登录" << endl;
      }
      if (strict) {
        Catalog initial;
        runtimeYaml(source, c.options, c.secret, {}, &initial);
        set<string> servers;
        for (const auto &entry : initial.matched) servers.insert(entry.second);
        auto backup = c.options;
        backup.preferOriginal = false;
        runtimeYaml(source, backup, c.secret, {}, &initial);
        for (const auto &entry : initial.matched) servers.insert(entry.second);
        if (!c.fallbackFile.empty()) {
          runtimeYaml(source, c.fileFallback(backup), c.secret, {}, &initial);
          for (const auto &entry : initial.matched) servers.insert(entry.second);
        }
        // Pin host resolution only in this temporary test profile.
        source += "\nhosts:\n";
        for (const auto &server : servers) {
          if (server.empty() || server[0] == '-' || server.size() > 253 ||
              server.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != string::npos)
            throw Error("host");
          istringstream addresses(command({"getent", "ahostsv4", server}));
          string ip;
          if (!(addresses >> ip) || !g_hostname_is_ip_address(ip.c_str())) throw Error("DNS");
          pinned[server] = ip;
          source += "  '" + server + "': '" + ip + "'\n";
        }
        cout << "临时测试配置固定 " << servers.size() << " 个入口的系统 DNS 结果" << endl;
      }
      c.apply(c.options, source);
    } else {
      string email, password;
      if (!getline(cin, email) || !getline(cin, password) || email.empty() || password.empty())
        throw Error("empty input");
      stage = "获取自由猫网关";
      cout << stage << "…" << endl;
      c.discover();
      stage = "账号登录";
      c.login(email, password);
      cout << "登录成功" << endl;
      stage = "获取订阅、准备内核和校验配置";
      cout << stage << "…" << endl;
      c.refresh();
      cout << "订阅校验通过" << endl;
    }
    stage = "启动 Mihomo（检查 9090 和 17890 端口是否空闲）";
    c.start(true);
    c.list();
    stage = "确认全局模式及订阅节点";
    if (val(c.api("/configs").get(), "mode") != "global") throw Error("mode");
    Catalog catalog;
    runtimeYaml(readFile(c.raw), c.options, c.secret, {}, &catalog);
    if (bundled) {
      stage = "原始入口优先选线";
      cout << "匹配节点数 " << catalog.matched.size() << endl;
      if (catalog.matched.empty()) throw Error("no matches");
      c.connectProxy(false, false);
      runtimeYaml(readFile(c.raw), c.options, c.secret, {}, &catalog);
      cout << "实际使用" << (c.options.preferOriginal ? "订阅原始入口" :
          c.options.fallbackVersion.empty() ? "内置备用入口" : "指定 YAML 入口") << endl;
      if (!catalog.matched.count(c.groups.at("GLOBAL").current)) throw Error("unmatched");
      if (strict) {
        stage = "全局模式代理链核验";
        auditTunnel(c, catalog, "GLOBAL", pinned);
      }
    }
    // Sample distinct servers before trying other ports on the same server.
    vector<string> candidates, duplicates;
    set<string> seen;
    for (const auto &name : c.groups.at("GLOBAL").names) {
      if (!catalog.nodes.count(name)) continue;
      if (bundled && name != c.groups.at("GLOBAL").current) continue;
      auto id = catalog.endpoints[name];
      auto start = id.find('\0') + 1;
      auto host = id.substr(start, id.find('\0', start) - start);
      (seen.insert(host).second ? candidates : duplicates).push_back(name);
    }
    candidates.insert(candidates.end(), duplicates.begin(), duplicates.end());
    int tried = 0;
    for (const auto &name : candidates) {
      auto type = c.protocols.at(name);
      const set<string> allowed{"Trojan", "Shadowsocks", "ShadowsocksR", "Vmess",
                                "Vless", "Hysteria", "Hysteria2", "Tuic", "Socks5", "Http"};
      if (!allowed.count(type)) continue;
      c.select("GLOBAL", name, true);
      if (offline) {
        if (name != "local-test") throw Error("fixture");
        cout << "离线自检通过，已验证内核启动及节点切换，未测试账号或外网。" << endl;
        return 0;
      }
      stage = "代理出口检测";
      cout << "测试节点 " << ++tried << "（" << type << "）" << endl;
      c.coreLog->take();
      auto checks = Client::checkNetwork(c.options.port);
      bool google = checks.first == "通过", cloudflare = checks.second == "通过";
      cout << "Google " << (google ? "通过" : "失败") << "，Cloudflare "
           << (cloudflare ? "通过" : "失败") << endl;
      if (google || cloudflare) {
        if (val(c.api("/proxies/GLOBAL").get(), "now") != name) throw Error("changed");
        cout << "成功：通过自由猫订阅节点收到 HTTPS 204 响应。" << endl;
        if (bundled) {
          stage = "规则模式自动选线";
          c.changeMode("rule");
          c.connectProxy(false, false);
          runtimeYaml(readFile(c.raw), c.options, c.secret, {}, &catalog);
          auto group = c.routeGroup("rule", catalog.matched);
          auto selected = val(c.api("/proxies/" + escape(group)).get(), "now");
          if (!catalog.matched.count(selected)) throw Error("unmatched");
          if (strict) {
            stage = "规则模式代理链核验";
            auditTunnel(c, catalog, group, pinned);
          }
          auto rule = Client::checkNetwork(c.options.port);
          cout << "规则模式选线通过，Google " << (rule.first == "通过" ? "通过" : "失败")
               << "，Cloudflare " << (rule.second == "通过" ? "通过" : "失败") << endl;
          if (!Client::reachable(rule)) return 1;
          if (cached && !strict) {
            auto result = Client::checkExit(c.options.port, "https://www.google.com/generate_204");
            cout << "订阅原有 DNS 下 www.google.com " << (result == "通过" ? "通过" : "失败") << endl;
          }
          if (strict) {
            c.stop();
            stage = "停止内核后的反向对照";
            if (Client::checkExit(c.options.port, "https://www.google.com/generate_204") != "本地端口拒绝连接")
              throw Error("unexpected fallback");
            cout << "已停内核，测试端口拒绝连接，无直连回退" << endl;
          }
        }
        return 0;
      }
      set<string> reasons;
      for (const auto &line : c.coreLog->take()) {
        for (auto reason : {"i/o timeout", "connection refused", "no such host",
                            "TLS handshake timeout", "network is unreachable", "connection reset"})
          if (line.find(reason) != string::npos) reasons.insert(reason);
      }
      for (auto &reason : reasons) cout << "内核提示 " << reason << endl;
      if (tried == 6) break;
    }
    cerr << "未验证成功，已测试 " << tried << " 个支持的节点。" << endl;
  } catch (const HttpError &e) {
    cerr << stage << "失败，HTTP " << e.status << endl;
  } catch (const TransportError &e) {
    cerr << stage << "失败，curl 错误码 " << e.code << endl;
  } catch (const exception &e) {
    if (offline) cerr << e.what() << endl;
    // Client errors can include upstream response bodies or subscription URLs.
    cerr << stage << "失败。" << endl;
  }
  return 1;
}
