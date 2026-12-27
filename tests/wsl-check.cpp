#include "client.hpp"

int main(int argc, char **argv) {
  if (curl_global_init(CURL_GLOBAL_DEFAULT)) return 2;
  const bool offline = argc == 2 && string(argv[1]) == "--self-test";
  const bool cached = argc > 1 && string(argv[1]) == "--cached";
  const bool bundled = argc > 1 && string(argv[argc - 1]) == "--trust-bundled";
  const char *stage = "初始化";
  try {
    Client c;
    c.options.mode = "global";
    c.options.port = 17890;
    // Keep the original-subscription control independent of the desktop default.
    if (!bundled) c.setAutomatic(false);
    else if (!c.automatic()) throw Error("automatic routing is not enabled by default");
    if (offline) {
      // Local placeholder only. No requests to the account service or exit sites.
      c.apply(c.options, "proxies:\n  - {name: local-test, type: socks5, server: 127.0.0.1, port: 1}\nrules: ['MATCH,DIRECT']\n");
    } else if (cached) {
      stage = "读取和校验缓存订阅";
      cout << "使用 WSL 本地缓存订阅，跳过账号登录" << endl;
      string source((istreambuf_iterator<char>(cin)), istreambuf_iterator<char>());
      if (source.empty()) throw Error("empty");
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
      stage = "内置入口自动选线";
      cout << "匹配节点数 " << catalog.matched.size() << endl;
      if (catalog.matched.empty()) throw Error("no matches");
      c.connectProxy(false, false);
      if (!catalog.matched.count(c.groups.at("GLOBAL").current)) throw Error("unmatched");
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
          auto group = c.routeGroup("rule", catalog.matched);
          auto selected = val(c.api("/proxies/" + escape(group)).get(), "now");
          if (!catalog.matched.count(selected)) throw Error("unmatched");
          auto rule = Client::checkNetwork(c.options.port);
          cout << "规则模式选线通过，Google " << (rule.first == "通过" ? "通过" : "失败")
               << "，Cloudflare " << (rule.second == "通过" ? "通过" : "失败") << endl;
          if (!Client::reachable(rule)) return 1;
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
