#include "client.hpp"
#include "exit-probe.hpp"
#include <cassert>
#include <utility>
Overrides exampleOverrides() {
  Overrides result;
  result.proxies.push_back({"示例出口", "socks5", "192.0.2.51", 1080,
                            "0012", "a'bc: #42", "Test"});
  for (auto domain : {"example.com", "example.net", "static.example.test", "assets.example.test"})
    result.rules.push_back({"DOMAIN-SUFFIX", domain, "示例出口"});
  return result;
}

const string openaiCore = "+.chatgpt.com\n+.openai.com\n+.oaistatic.com\n+.oaiusercontent.com\n";
void checkOpenAI() {
  using namespace openaiRules;
  auto feed = decode(openaiCore + "# comment\r\n+.OPENAI.COM\r\n+.sora.com\nopenai.qualtrics.com\n"
    "+.host.livekit.cloud\n+.turn.livekit.cloud\nbrowser-intake-datadoghq.com\n+.evilopenai.com\n"
    "+.openai.com.example.net\n+.azureedge.net\nproduction-openaicom-storage.azureedge.net\n");
  assert(feed.keys.size() == 7 && feed.skipped.size() == 6 && feed.filtered().find("host.livekit.cloud") != string::npos);
  for (string bad : {string(), string("+.openai.com\n"), openaiCore + "MATCH,DIRECT\n",
      openaiCore + "1.2.3.4\n", openaiCore + "-.openai.com\n", openaiCore + string(65536, 'a')}) {
    try { decode(bad); assert(false); } catch (const Error &) {}
  }
  auto draft = exampleOverrides();
  draft.rules = {{"DOMAIN-SUFFIX", "OpenAI.COM", "Test"}, {"DOMAIN", "manual.example", "Test"}};
  assert(!draft.sync.due(100));
  draft.sync.enabled = true;
  assert(merge(draft, feed, "示例出口", 100));
  assert(countManaged(draft) == 6 && draft.rules.size() == 8 && draft.rules[0].target == "Test");
  for (auto &rule : draft.rules) if (rule.managed) assert(rule.dnsViaTarget && rule.target == "示例出口");
  draft.validate({"Local"}, {"Test"});
  assert(!draft.sync.due(86499) && draft.sync.due(86500));
  assert(!merge(draft, feed, "示例出口", 110));
  {
    auto exceptions = draft;
    exceptions.addManual({"DOMAIN", "api.chatgpt.com", "Test"});
    exceptions.addManual({"DOMAIN", "chatgpt.com", "Test"});
    assert(!merge(exceptions, feed, "示例出口", 115));
    assert(exceptions.rules[2].value == "api.chatgpt.com" && exceptions.rules[3].value == "chatgpt.com");
    assert(exceptions.rules[4].dnsKey() == "+.chatgpt.com" && exceptions.rules[4].managed);
    exceptions.proxies.push_back({"新出口", "socks5", "192.0.2.54", 1080, {}, {}, {}});
    assert(merge(exceptions, feed, "新出口", 120));
    assert(exceptions.rules[2].target == "Test" && exceptions.rules[4].target == "新出口");
  }
  auto key = draft.rules.back().dnsKey();
  draft.detach(draft.rules.size()-1);
  draft.rules.pop_back();
  draft = Overrides::read(parse(str(draft.json().get())).get());
  assert(draft.sync.enabled && draft.sync.excluded.count(key) && draft.sync.checked == 110);
  assert(!merge(draft, feed, "示例出口", 120) && countManaged(draft) == 5);
  assert(merge(draft, decode(openaiCore), "示例出口", 130) && countManaged(draft) == 3);
  draft.detach(2);
  draft.rules[2].value = "edited.example";
  assert(!merge(draft, decode(openaiCore), "示例出口", 140) && countManaged(draft) == 2);
  for (int i=0; i<6; ++i) draft.rules.push_back({"DOMAIN", to_string(i)+".openai.com", "示例出口", true, true});
  auto before = str(draft.json().get());
  for (auto target : {"示例出口", "Missing"}) {
    try { merge(draft, decode(openaiCore), target, 200); assert(false); } catch (const Error &) {}
    assert(str(draft.json().get()) == before);
  }
}
void checkOverrides(const string &source) {
  auto draft = exampleOverrides();
  draft.rules.push_back({"DOMAIN", "example.org", "Local"});
  draft.rules.push_back({"DOMAIN-KEYWORD", "example", "Test"});
  auto decoded = Overrides::read(parse(str(draft.json().get())).get());
  Options options;
  options.tun = true;
  options.overrides = make_shared<Overrides>(decoded);
  Catalog catalog;
  ProfileYaml merged(runtimeYaml(source, options, "test", {}, &catalog));
  assert(catalog.nodes.size() == 2 && catalog.nodes.count("示例出口") && catalog.matched.empty());
  auto top = merged.fields(merged.root);
  assert(merged.text(merged.fields(top["tun"])["enable"]) == "true");
  vector<string> names, rules, expected;
  merged.each(top["proxies"], [&](auto item) {
    auto fields = merged.fields(item);
    names.push_back(merged.text(fields["name"]));
    if (names.back() == "Local") return;
    assert(merged.text(fields["type"]) == "socks5" && merged.text(fields["server"]) == "192.0.2.51");
    assert(merged.text(fields["port"]) == "1080" && merged.text(fields["dialer-proxy"]) == "Test");
    assert(merged.text(fields["username"]) == "0012" && merged.text(fields["password"]) == "a'bc: #42");
  });
  assert(names == vector<string>({"Local", "示例出口"}));
  merged.each(top["rules"], [&](auto r) { rules.push_back(merged.text(r)); });
  for (auto &r : draft.rules) expected.push_back(r.text());
  expected.push_back("MATCH,Test");
  assert(rules == expected);
  assert(!merged.fields(top["dns"]).count("nameserver-policy"));
  {
    auto pinned = draft;
    for (auto &rule : pinned.rules) rule.dnsViaTarget = rule.target == "示例出口";
    auto restored = Overrides::read(parse(str(pinned.json().get())).get());
    assert(restored.rules.front().dnsViaTarget && !restored.rules.back().dnsViaTarget);
    options.overrides = make_shared<Overrides>(restored);
    ProfileYaml result(runtimeYaml(source, options, "test"));
    auto dns = result.fields(result.fields(result.root)["dns"]);
    auto policy = result.fields(dns["nameserver-policy"]);
    assert(policy.size() == 4);
    auto servers = [&](auto node) {
      vector<string> items;
      result.each(node, [&](auto item) { items.push_back(result.text(item)); });
      return items;
    };
    auto defaults = servers(dns["nameserver"]);
    assert(defaults == vector<string>({"https://1.1.1.1/dns-query", "https://8.8.8.8/dns-query"}));
    for (auto &url : defaults) url += "#示例出口";
    for (const auto &rule : pinned.rules)
      if (rule.dnsViaTarget) assert(servers(policy.at("+." + rule.value)) == defaults);
    options.overrides.reset();
    assert(runtimeYaml(source, options, "test").find("nameserver-policy") == string::npos);
  }
  auto reject = [&](auto change, string reason) {
    auto invalid = draft;
    change(invalid);
    options.overrides = make_shared<Overrides>(invalid);
    try { runtimeYaml(source, options, "test"); assert(false); }
    catch (const Error &e) { assert(string(e.what()).find(reason) != string::npos); }
  };
  for (auto name : {"Local", "Test"}) reject([&](auto &d) { d.proxies[0].name = name; }, "重名");
  reject([](auto &d) { d.proxies.push_back(d.proxies.front()); }, "占用");
  reject([](auto &d) { d.proxies.front().dialer = "gone"; }, "dialer-proxy");
  reject([](auto &d) { d.rules.front().target = "gone"; }, "目标不存在");
  reject([](auto &d) { d.rules.front().value = "a,b"; }, "域名");
  reject([](auto &d) { d.rules.back().dnsViaTarget = true; }, "关键词");
  reject([](auto &d) { d.rules[4].dnsViaTarget = true; }, "自定义节点");
  reject([](auto &d) {
    d.rules[0].dnsViaTarget = true;
    d.rules.push_back({"DOMAIN-SUFFIX", "EXAMPLE.COM", "示例出口", true});
  }, "重复的 DNS");
  draft.proxies.front().dialer.clear();
  draft.rules.resize(1);
  options.overrides = make_shared<Overrides>(draft);
  auto provider = runtimeYaml("proxy-providers: {P: {type: file, path: ./a.yaml}}", options, "test");
  assert(provider.find("dialer-proxy") == string::npos && provider.find("DOMAIN-SUFFIX,example.com") != string::npos);
  options.overrides = make_shared<Overrides>();
  auto empty = runtimeYaml(source, options, "test");
  options.overrides.reset();
  assert(empty == runtimeYaml(source, options, "test"));
}
void checkExitProbe() {
  using namespace exitProbe;
  assert(trace("x=1\nip=192.0.2.7\r\n") == "192.0.2.7");
  assert(trace("ip=192.0.2.0/24").empty() && trace("ip=unknown").empty());
  assert(trace("ip=2001:db8::1") == "2001:db8::1");
  assert(dnsUrl() == "https://cloudflare-dns.com/dns-query?dns=AAABAAABAAAAAAAABndob2FtaQpjbG91ZGZsYXJlAAAQAAM");
  auto reply = [](string ip) {
    string wire("\0\0\x81\x80\0\1\0\1\0\0\0\0", 12);
    wire += question + string("\xc0\x0c\0\020\0\3\0\0\0\0\0", 11);
    return wire + char(ip.size()+1) + char(ip.size()) + ip;
  };
  auto good = reply("192.0.2.7");
  assert(dnsAddress(good) == "192.0.2.7");
  for (size_t i = 0; i < good.size(); ++i) assert(dnsAddress(good.substr(0,i)).empty());
  assert(dnsAddress(reply("192.0.2.0/24")).empty());
  good[3] = 3;
  assert(dnsAddress(good).empty());
  Result r;
  assert(!r.same() && !r.complete());
  r.web = "192.0.2.7";
  assert(!r.complete());
  r.dns = "192.0.2.8";
  assert(r.complete() && !r.same());
  r.dns = r.web;
  assert(r.same());
  auto all = parse(R"({"group":{"all":["auto"],"now":"auto"},"auto":{"all":["node"],"now":"node"},"node":{"type":"Trojan"},"loop":{"all":[],"now":"loop"}})");
  assert(resolveHop(all.get(), "group") == "node" && resolveHop(all.get(), "").empty());
  for (auto invalid : {"missing", "loop", "DIRECT"}) {
    try { resolveHop(all.get(), invalid); assert(false); } catch (const Error &) {}
  }
  auto profile = R"(proxies:
  - {name: node, type: http, server: example.org, port: 8080}
  - {name: spare, type: http, server: unused.invalid, port: 8080}
  - {name: exit, type: socks5, server: 192.0.2.7, port: 1080, dialer-proxy: group}
secret: private-controller
rules: ['MATCH,DIRECT']
)";
  auto config = bootstrapYaml(profile, "exit", 23456, "probe:test", "node");
  for (auto key : {"unused.invalid", "private-controller", "MATCH,DIRECT"}) assert(config.find(key) == string::npos);
  ProfileYaml isolated(config);
  int count = 0;
  isolated.each(isolated.fields(isolated.root)["proxies"], [&](auto item) {
    auto f = isolated.fields(item);
    assert(isolated.text(f["name"]) == (count ? "GeoNode" : "ProbeHop"));
    if (count++) assert(isolated.text(f["dialer-proxy"]) == "ProbeHop");
  });
  assert(count == 2);
  for (auto hop : {"", "missing"}) {
    try { bootstrapYaml(profile, "exit", 23456, "probe:test", hop); assert(false); } catch (const Error &) {}
  }
}
void checkDesktopRollback() {
  Desktop desktop;
  map<string, string> values;
  auto original = g_getenv("XDG_CURRENT_DESKTOP");
  string saved = original ? original : "";
  setenv("XDG_CURRENT_DESKTOP", "KDE", 1);
  values["httpProxy"] = "http://prior.example 8888";
  values["ProxyType"] = "2";
  auto before = values;
  bool fail = true;
  desktop.execute = [&](vector<string> args) -> string {
    if (args[0] == "dbus-send")
      return {};
    auto key = args.at(6);
    if (args[0].find("kreadconfig") == 0)
      return (values.count(key) ? values[key] : args.back()) + "\n";
    if (fail && key == "socksProxy")
      throw Error("write failed");
    if (args.back() == "--delete")
      values.erase(key);
    else
      values[key] = args.back();
    return {};
  };
  try {
    desktop.set(7890);
    assert(false);
  } catch (const Error &) {
  }
  assert(!desktop.active && values == before);
  fail = false;
  desktop.set(7890);
  desktop.set(7891);
  assert(values.at("httpProxy") == "http://127.0.0.1 7891");
  values["socksProxy"] = "socks://edited.example 9876";
  desktop.set(0);
  before["socksProxy"] = values.at("socksProxy");
  assert(before == values &&
         before.at("socksProxy") == "socks://edited.example 9876");
  if (original)
    setenv("XDG_CURRENT_DESKTOP", saved.c_str(), 1);
  else
    unsetenv("XDG_CURRENT_DESKTOP");
}
int main(int argc, char **argv) {
  checkDesktopRollback();
  checkExitProbe();
  {
    CoreLog queue;
    size_t lost = 0;
    for (size_t i = 0; i < CoreLog::capacity; ++i) queue.append(to_string(i));
    queue.append("Authorization: filtered");
    auto batch = queue.take(&lost);
    assert(!lost && batch.size() == CoreLog::capacity && batch.front() == "0" &&
           batch.back() == to_string(CoreLog::capacity - 1));
    for (size_t i = 0; i < CoreLog::capacity + 13; ++i) queue.append(to_string(i));
    batch = queue.take(&lost);
    assert(lost == 13 && batch.size() == CoreLog::capacity && batch.front() == "13");
    assert(queue.take(&lost).empty() && !lost);
  }
  {
    char folder[] = "/tmp/freecat-log-test-XXXXXX";
    if (!mkdtemp(folder)) throw Error("Could not create log fixture");
    fs::path dir(folder), current = dir / "freecat.log", older = dir / "freecat.log.1";
    auto exported = dir / "export.log";
    LogArchive archive(dir);
    CoreLog queue;
    for (auto msg : {"PaSsWoRd: private", "https://example.invalid", "name@example.invalid",
                     "Authorization: private", "foo\nforged", "cookie=private"})
      assert(!archive.append("INFO", msg));
    assert(!fs::exists(current));
    int pipes[2];
    if (pipe(pipes)) throw Error("Could not create log pipe");
    string data = "GET https://private.invalid: TLS handshake timeout\ntoken=private\nconnection reset";
    assert(write(pipes[1], data.data(), data.size()) == ssize_t(data.size()));
    close(pipes[1]);
    queue.drain(pipes[0], archive);
    assert(archive.append("WARN", "Google timeout"));
    auto first = readFile(current);
    assert(first.find("内核  TLS handshake timeout") != string::npos &&
           first.find("connection reset") != string::npos && first.find("private") == string::npos);
    first.resize(LogArchive::limit, '\n');
    save(current, first);
    assert(archive.append("INFO", "after rotation"));
    assert(fs::file_size(older) == LogArchive::limit);
    LogArchive(dir).exportTo(exported);
    assert(readFile(exported) == readFile(older) + readFile(current));
    for (auto &path : {current, older, exported})
      assert(fs::status(path).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
    try { archive.exportTo(exported); assert(false); } catch (const Error &) {}
    assert(queue.clear(archive) && queue.take().empty());
    assert(!fs::exists(current) && !fs::exists(older));
    fs::create_symlink(exported, current);
    assert(!archive.append("WARN", "should fail") && archive.writeFailed);
    assert(readFile(exported).find("should fail") == string::npos);
    assert(archive.clear());
    fs::remove_all(dir);
  }
  umask(0077);
  curl_global_init(CURL_GLOBAL_DEFAULT);
  if (argc == 2 && string(argv[1]) == "--route-speed") {
    Group group{"DIRECT", {"a-slow", "b-first", "c-fast"}, true};
    map<string, string> hosts{{"a-slow","one"}, {"b-first","two"}, {"c-fast","three"}};
    Client::Measurements results;
    auto start = chrono::steady_clock::now();
    auto best = Client::bestRoute(group, hosts, Client::routeProbe("local-test"), results, true);
    assert(!results.count("a-slow"));
    auto elapsed = chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - start);
    assert(best == "c-fast" && results.at("b-first") == 90 && results.at(best) == 40);
    cout << elapsed.count() << endl;
    return 0;
  }
  assert(!trusted("https://127.0.0.1") && !trusted("http://bad.example") &&
         trusted("https://good.example"));
  assert(val(parse(object({{"email", "a\"b"}})).get(), "email") == "a\"b");
  string sample = R"(proxies:
 - {name: Local, type: direct}
proxy-groups:
 - {name: Test, type: select, proxies: [Local, DIRECT]}
rules: ["MATCH,Test"]
allow-lan: true
external-controller: 0.0.0.0:4444
)";
  checkOverrides(sample);
  checkOpenAI();
  auto geoFor = [](const string &body) {
    Catalog catalog;
    Options legacy;
    legacy.net.values["dns-protection"] = "false";
    runtimeYaml("proxies: [{name: Local, type: direct}]\n" + body, legacy, "test", {}, &catalog);
    return catalog.geo;
  };
  assert(geoFor("rules: ['GEOIP,LAN,DIRECT','MATCH,DIRECT']").empty());
  assert(geoFor("rules: ['geoip , CN , DIRECT']").count("geoip.metadb"));
  assert(geoFor("geodata-mode: True\nrules: ['SRC-GEOIP,CN,DIRECT']") == set<string>{"geoip.dat"});
  assert(geoFor("rules: ['AND,((IP-ASN,123),(GEOSITE,cn)),DIRECT']") ==
         set<string>({"GeoLite2-ASN.mmdb", "geosite.dat"}));
  assert(geoFor("dns: {nameserver-policy: {'geosite:cn': system}}").count("geosite.dat"));
  assert(geoFor("dns: {fallback: [system]}").count("geoip.metadb"));
  assert(geoFor("dns: {fallback: [system], fallback-filter: {geoip: false}}").empty());
  assert(geoFor("rule-providers: {a: {type: inline, payload: ['IP-ASN,123']}}")
             .count("GeoLite2-ASN.mmdb"));
  assert(Client::notice(R"({"version":"3.1.0"})", "3.1.0").empty());
  assert(
      Client::notice(
          R"({"version":"3.1.0","body":"common","platforms":{"linux":{"version":"4.0"}}})",
          "3.1.0") == "上游版本变化 · 4.0\ncommon\n");
  ResumeDetector resume;
  NetworkChange network;
  network.signal(10);
  network.signal(12);
  assert(!network.poll(13) && network.poll(15) && !network.poll(16));
  SwitchGuard guard;
  guard.switched("old", 10);
  assert(guard.penalty("old", 129) == 15 && !guard.penalty("old", 130));
  assert(!guard.penalty("other", 11));
  assert(!Connection::safeId("../all") && !Connection::safeId(""));
  {
    ConnectionList old, fresh;
    old.rows = {{"a", "", "", {}, 8, 16}, {"c", "", "", {}, 32, 64},
                {"d", "", "", {}, 20, 40}};
    fresh.rows = {{"b", "", "", {}, 20, 40}, {"c", "", "", {}, 16, 128},
                  {"d", "", "", {}, 100, 40}};
    fresh.sampleRates(old, 2);
    assert(fresh.rows[0].upRate < 0 && fresh.rows[0].downRate < 0);
    assert(fresh.rows[1].upRate == 0 && fresh.rows[1].downRate == 32);
    assert(fresh.rows[2].upRate == 40 && fresh.rows[2].downRate == 0);
    for (double gap : {0., -1., 6.1}) {
      fresh.sampleRates(old, gap);
      assert(fresh.rows[2].upRate < 0 && fresh.rows[2].downRate < 0);
    }
  }
  assert(!resume.sample(4000, 3000));
  assert(!resume.sample(6000, 5000));
  assert(resume.sample(15000, 5100));
  assert(!resume.sample(15100, 5200));
  {
    RouteWatch health;
    health.track("A", 3, 100);
    assert(health.next == 160 && !health.confirming);
    assert(!health.result(false, 160) && health.confirming && health.next == 163);
    health.track("A", 3, 161);
    assert(health.next == 163);
    assert(!health.result(true, 170) && !health.confirming && health.next == 230);
    assert(!health.result(false, 230));
    assert(health.result(false, 240) && !health.confirming && health.next == 300);
    assert(!health.result(false, 300));
    health.track("B", 3, 301);
    assert(!health.confirming && health.next == 361);
    assert(!health.result(false, 361));
    health.track("B", 4, 362);
    assert(!health.confirming && health.next == 422);
    Reconnect retry{true, false};
    for (int interval : {3, 10, 30, 60, 60}) {
      retry.retry(100);
      assert(retry.pending() && retry.next == 100 + interval);
    }
    retry = {};
    assert(!retry.pending());
  }
  assert(Services::fromConfig(parse(R"({"Customer":"file:///tmp/x"})").get())
             .customer.empty());
  assert(
      Client::notice(
          R"({"version":"3.2","body":"changed","download_url":"https://example.com"})",
          "3.1.0") == "上游版本变化 · 3.2\nchanged\nhttps://example.com");
  assert(sha("abc") ==
         "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  int attempts = 0;
  {
    atomic<int> calls{0};
    promise<void> started;
    auto ready = started.get_future().share();
    auto found = subscription::discover(
        {"https://a.invalid", "https://b.invalid/", "https://b.invalid",
         "https://failed.invalid", "http://untrusted.invalid"},
        "https://b.invalid", "https://failed.invalid", "",
        [&](string url, const atomic<gint64> &) {
          ++calls;
          if (url == "https://b.invalid/api/v1/guest/comm/config")
            assert(ready.wait_for(2s) == future_status::ready);
          else {
            assert(url == "https://a.invalid/api/v1/guest/comm/config");
            started.set_value();
          }
          return Response{R"({"data":{}})"};
        });
    assert(found == "https://b.invalid" && calls == 2);
    try {
      subscription::discover({"https://deny.invalid", "https://ok.invalid"}, "", "", "",
        [](string url, const atomic<gint64> &) {
          if (url.find("deny") != string::npos) throw HttpError(403);
          return Response{R"({"data":{}})"};
        });
      assert(false);
    } catch (const HttpError &e) { assert(e.status == 403); }
  }
  {
    assert(snapshotHosts(bundledEndpoints)->size() == 121);
    for (auto label : {"剩余", "到期", "网址", "提示"})
      assert(string(bundledEndpoints).find(label) == string::npos);
    assert(string(bundledEndpoints).find("password") == string::npos);
    Group g{"a", {"DIRECT", "unmatched", "a", "b", "c", "d"}, true};
    map<string, string> hosts{{"a","one"}, {"b","one"}, {"c","two"}, {"d","two"}};
    Client::Measurements result;
    auto healthy = [](const string &name, int) { return name == "a" ? 98 : 35; };
    for (auto name : {"剩余流量：20 GB", "距离下次重置剩余：1 天", "套餐到期：明天",
                      "🏠 网址：【example.org】", "🪧 提示：请选择"})
      assert(subscriptionNotice(name));
    assert(!subscriptionNotice("香港-剩余流量优化"));
    {
      Group cold{"a", {"剩余流量：20 GB", "a", "b", "c"}, true};
      map<string,string> shared{{"剩余流量：20 GB","gw"},{"a","gw"},{"b","gw"},{"c","gw"}};
      auto speed = [](const string &name, int) { return name == "c" ? 20 : 90; };
      assert(Client::bestRoute(cold, shared, speed, result, false, 0, nullptr, nullptr, true) == "c");
      assert(result.size() == 3 && !result.count("剩余流量：20 GB"));
      assert(Client::bestRoute(cold, shared, speed, result, false) == "a");
    }
    {
      Group many;
      map<string,string> separate;
      for (int i = 0; i < 10; ++i) {
        auto n = to_string(i);
        many.names.push_back(n);
        separate[n] = n;
      }
      auto ninth = [](const string &name, int) { return name == "8" ? 33 : 0; };
      try {
        Client::bestRoute(many, separate, ninth, result, true);
        assert(false);
      } catch (const Client::NoRoute &) {}
      assert(result.size() == 3);
      assert(Client::bestRoute(many, separate, ninth, result, true, 2) == "8");
    }
    assert(Client::bestRoute(g, hosts, healthy, result, false) == "a");
    assert(result.size() == 1);
    result.clear();
    assert(Client::bestRoute(g, hosts, healthy, result, true) == "c");
    SwitchGuard recent;
    recent.switched("c", g_get_monotonic_time() / G_USEC_PER_SEC);
    RouteHistory cold;
    assert(Client::bestRoute(g, hosts, healthy, result, true, 0, &cold, &recent) == "a");
    assert(Client::bestRoute(g, hosts, [](const string &name, int) {return name == "c" ? 89 : 0;},
                             result, true, 0, &cold, &recent) == "c");
    assert(result.size() == 2 && result.count("a") && result.count("c"));
    RouteHistory history;
    history.bind(hosts);
    auto now = time(nullptr);
    for (int ms : {0, -2, 900, 30, 0}) {
      RouteHistory::append(history.records[history.ids.at("c")], {now, ms});
    }
    for (int ms : {100, 95, 97})
      RouteHistory::append(history.records[history.ids.at("a")], {now, ms});
    assert(Client::bestRoute(g, hosts, healthy, result, true, 0, &history) == "a");
    assert(Client::bestRoute(g, hosts, [](const string &n, int) { return n == "a" ? 0 : 85; },
                             result, true, 0, &history) == "c");
    assert(history.recent("a", now).size() == 3);
    assert(history.recent("a", now + RouteHistory::retention).empty());
    RouteHistory byTarget;
    byTarget.bind(hosts);
    for (int i = 0; i < 3; ++i) {
      RouteHistory::append(byTarget.records[byTarget.ids.at("a")], {now, 95, {95, 100}});
      RouteHistory::append(byTarget.records[byTarget.ids.at("c")], {now, 90, {90, 0}});
    }
    assert(Client::bestRoute({"a", {"a", "c"}, true}, hosts, [](const string &name, int) {
      return name == "a" ? 95 : 90;
    }, result, false, 0, &byTarget, nullptr, true) == "a");
    assert(RouteHistory::summarize({}).score == -1);
    assert(RouteHistory::summarize({{now, 0}, {now, -2}}).score == 0);
    auto stats = RouteHistory::summarize({{now, 80}, {now, 0}, {now, 120}});
    assert(stats.average == 100 && stats.jitter == 40 && stats.successes == 2);
    result.clear();
    auto fallback = [](const string &n, int wave) { return wave && n == "d" ? 64 : 0; };
    assert(Client::bestRoute(g, hosts, fallback, result, false) == "d");
    assert(result.size() == 4 && result.at("d") == 64);
    // An even-sized bucket must eventually try every node on both URLs.
    for (int count : {1, 2, 3, 4, 19, 28, 47}) {
      Group many{"DIRECT", {}, true};
      map<string, string> sharedHost;
      for (int i = 0; i < count; ++i) {
        many.names.push_back(to_string(i));
        sharedHost[to_string(i)] = "shared";
      }
      set<pair<string, int>> seen;
      for (int i = 0; i < count; ++i) {
        try {
          Client::bestRoute(many, sharedHost, [&](const string &name, int round) {
            seen.emplace(name, round);
            return 0;
          }, result, true, i);
          assert(false);
        } catch (const Error &) {}
      }
      assert(seen.size() == size_t(2 * count));
    }
    {
      Group many;
      map<string, string> shared;
      for (int i = 0; i < 12; ++i) {
        many.names.push_back(to_string(i));
        shared[to_string(i)] = to_string(i / 2);
      }
      set<pair<string, int>> seen;
      for (int attempt = 0; attempt < 4; ++attempt) {
        try {
          Client::bestRoute(many, shared, [](const string &, int) { return 0; }, result, true, attempt);
          assert(false);
        } catch (const Client::NoRoute &) {}
        for (int target : {0, 1})
          for (auto &[name, ms] : result.targets[target]) seen.emplace(name, target);
      }
      assert(seen.size() == 24);
    }
    int calls = 0;
    assert(Client::bestRoute({"a", {"a"}, true}, hosts,
        [&](const string &, int round) { ++calls; return round ? 23 : 0; },
        result, false) == "a");
    assert(calls == 2 && result.at("a") == 23);
    auto secondOnly = [](const string &name, int round) {
      return name == "b" && round == 1 ? 40 : 0;
    };
    assert(Client::bestRoute({"a", {"a", "b"}, true}, hosts,
                             secondOnly, result, false) == "b");
    for (auto candidates : {hosts, map<string, string>{}}) {
      result.clear();
      try {
        Client::bestRoute(g, candidates, [](const string &, int) { return 0; }, result, false);
        assert(false);
      } catch (const Error &) {}
      assert(g.current == "a" && !result.count("DIRECT") && !result.count("unmatched"));
    }
  }
  auto delays = Client::probeDelay("A/B", {}, [&](string path) {
    assert(path.find("A%2FB") != string::npos);
    if (++attempts == 1) {
      assert(path.find("gstatic") != string::npos);
      throw HttpError(504);
    }
    assert(path.find("cloudflare") != string::npos);
    return parse(R"({"delay":89})");
  });
  assert(attempts == 3 && delays.at("A/B") == 89);
  assert(delays.targets[0].at("A/B") == 0 && delays.targets[1].at("A/B") == 89);
  auto measure = [](vector<int> samples) {
    size_t index = 0;
    auto results = Client::probeDelay("node", {}, [&](string path) {
      assert(path.find("gstatic") != string::npos);
      int ms = samples.at(index++);
      if (!ms) throw HttpError(504);
      return parse(R"({"delay":)" + to_string(ms) + "}");
    });
    assert(index == samples.size() && results.targets[1].empty());
    assert(results.at("node") == results.targets[0].at("node"));
    return results.at("node");
  };
  assert(measure({100, 105}) == 103);
  assert(measure({850, 92, 95}) == 95);
  assert(measure({4, 170, 180}) == 170);
  assert(measure({145, 410, 0}) == 278);
  assert(measure({185, 0}) == 185);
  {
    map<string, string> providers{{"ProviderNode", "Provider"}};
    int calls = 0;
    auto result = Client::probeDelay("ProviderNode", {}, [&](string path) {
      ++calls;
      assert(path.find("/providers/proxies/Provider/ProviderNode/healthcheck") == 0);
      bool primary = path.find("gstatic") != string::npos;
      return parse(primary ? R"({"delay":41,"__freecat_alive":false})"
                           : R"({"delay":73,"__freecat_alive":true})");
    }, {}, nullptr, &providers);
    assert(calls == 3 && result.at("ProviderNode") == 73 &&
           result.targets[0].at("ProviderNode") == 0 &&
           result.targets[1].at("ProviderNode") == 73);
  }
  {
    int calls = 0;
    auto result = Client::probeDelay("node", {}, [&](string) {
      if (++calls == 1) return parse(R"({"delay":42})");
      throw TransportError(CURLE_OPERATION_TIMEDOUT);
    });
    assert(calls == 2 && result.at("node") == 42);
  }
  assert(Client::latestLatency(parse(R"({"history":[{}]})").get()).delay == -1);
  assert(Client::latestLatency(parse(R"({"history":[{"delay":4294967301}]})").get()).delay == -1);
  auto zero = Client::probeDelay("node", {}, [](string path) {
    return parse(path.find("gstatic") != string::npos ? R"({"delay":0})" : R"({"delay":64})");
  });
  assert(zero.at("node") == 64 && zero.targets[0].at("node") == 0);
  attempts = 0;
  auto timeout = Client::probeDelay(
      "node", {}, [&](string) -> Json { ++attempts; throw HttpError(504); });
  assert(attempts == 2 && timeout.at("node") == 0);
  atomic<int> active = 0, requests = 0;
  auto recovered = Client::probeDelay("", {"a", "b", "c", "d"}, [&](string path) {
    ++requests;
    auto concurrent = ++active;
    assert(concurrent <= 3);
    this_thread::sleep_for(2ms);
    --active;
    assert(path.find("/proxies/") == 0 && path.find("&expected=204") != string::npos);
    int budget = stoi(path.substr(path.find("timeout=") + 8));
    assert(budget > 0 && budget <= 6000);
    bool primary = path.find("gstatic") != string::npos;
    if (path.find("/a/") != string::npos && primary) throw HttpError(504);
    if (path.find("/b/") != string::npos && !primary) throw HttpError(503);
    if (path.find("/d/") != string::npos) throw HttpError(504);
    if (path.find("/c/") != string::npos && primary) return parse(R"({"delay":215})");
    return parse(primary ? R"({"delay":45})" : R"({"delay":80})");
  });
  assert(requests == 12 && recovered.at("a") == 80 && recovered.at("b") == 45);
  assert(recovered.at("c") == 215 && recovered.targets[1].at("c") == 80 && recovered.at("d") == 0);
  assert(recovered.targets[1].at("b") == -2 && recovered.targets[0].at("a") == 0);
  assert(recovered.report(0, {}).second.find("Google · 成功 2 / 4") != string::npos);
  assert(recovered.report(1, {}).second.find("(503) 1") != string::npos);
  atomic<gint64> cancelled = 0;
  assert(Client::probeDelay("", {"a"}, [](string) -> Json { throw Error("cancelled"); },
                            {}, &cancelled).empty());
  atomic<gint64> deadline = G_MAXINT64;
  attempts = 0;
  Client::probeDelay("", {"a"}, [&](string) {
    ++attempts;
    deadline = 0;
    return parse(R"({"delay":90})");
  }, {}, &deadline);
  assert(attempts == 1);
  try {
    Client::probeDelay("node", {},
                       [](string) -> Json { throw HttpError(401); });
    assert(false);
  } catch (HttpError &e) {
    assert(e.status == 401);
  }
  Options o;
  o.port = 18791;
  auto yaml = runtimeYaml(sample, o, "abc");
  assert(yaml.find(relayName) == string::npos);
  auto forwarded = runtimeYaml(sample, o, "abc", "Test");
  assert(yaml.find("keep-alive-interval: 30") == string::npos);
  assert(yaml.find("sniffer:\n  enable: false") == string::npos);
  assert(yaml.find("QUICGoDisableECN: true") == string::npos);
  assert(yaml.find("inet6-address") == string::npos);
  auto tunOptions = o;
  tunOptions.tun = true;
  auto tunYaml = runtimeYaml(sample, tunOptions, "abc");
  assert(tunYaml.find("inet6-address: ['fdfe:dcba:9876::1/126']") != string::npos);
  assert(tunYaml.find("dns-hijack: ['any:53', 'tcp://any:53']") != string::npos);
  assert(tunYaml.find("strict-route: true") != string::npos);
  auto ipv4Only = tunOptions;
  ipv4Only.net.values["ipv6"] = "false";
  auto v4Yaml = runtimeYaml("ipv6: true\ndns: {ipv6: true, fallback-filter: {geosite: [gfw]}}\n" + sample, ipv4Only, "abc");
  assert(v4Yaml.find("ipv6: true") == string::npos && v4Yaml.find("inet6-address") == string::npos);
  assert(v4Yaml.find("fallback-filter:") == string::npos);
  assert(v4Yaml.find("  ipv6: false") != string::npos && v4Yaml.find("\nipv6: false") != string::npos);
  assert(yaml.find("dns-hijack") == string::npos && yaml.find("https://1.1.1.1/dns-query") != string::npos);
  const string unsafeDns = R"(dns:
  enable: false
  enhanced-mode: fake-ip
  nameserver: [system]
  fallback: [192.0.2.53]
  respect-rules: false
  default-nameserver: [192.0.2.53]
  direct-nameserver: [system]
  proxy-server-nameserver: [192.0.2.53]
  nameserver-policy: {'geosite:cn': system}
  proxy-server-nameserver-policy: {'+.invalid': system}
)";
  Catalog protectedCatalog;
  auto guarded = runtimeYaml(unsafeDns + sample, tunOptions, "abc", {}, &protectedCatalog);
  assert(protectedCatalog.geo.empty());
  for (auto key : {"192.0.2.53", "system", "nameserver-policy", "fallback:", "direct-nameserver"})
    assert(guarded.find(key) == string::npos);
  for (auto key : {"dns-hijack:", "respect-rules: true", "enhanced-mode: fake-ip",
                   "proxy-server-nameserver: ['https://223.5.5.5/dns-query'"})
    assert(guarded.find(key) != string::npos);
  auto repeated = runtimeYaml(guarded, tunOptions, "abc");
  assert(repeated.find("system") == string::npos && repeated.find("dns-hijack:") != string::npos);
  for (auto plain : {"system", "192.0.2.53", "https://dns.example/query,::1"}) {
    auto bad = o;
    bad.net.values["nameserver"] = plain;
    try { runtimeYaml(sample, bad, "abc"); assert(false); } catch (const Error &) {}
  }
  auto legacy = o;
  legacy.net.values["dns-protection"] = "false";
  assert(runtimeYaml(sample, legacy, "abc").find("nameserver:") == string::npos);
  legacy.tun = true;
  auto noDns = runtimeYaml(unsafeDns + sample, legacy, "abc");
  assert(noDns.find("dns-hijack") == string::npos && noDns.find("192.0.2.53") != string::npos);
  legacy.tun = false;
  for (string address : {"127.0.0.1:9090", "[::1]:18791", "localhost:65536", "127.0.0.1:bad"}) {
    try {
      runtimeYaml("dns: {listen: '" + address + "'}\n" + sample, o, "abc");
      assert(false);
    } catch (const Error &) {}
  }
  const string profile = R"(dns:
  listen: 127.0.0.1:1053
  default-nameserver: [https://resolver.invalid/dns-query]
  proxy-server-nameserver: [https://first.invalid/dns-query, https://second.invalid/dns-query]
  respect-rules: true
proxies:
  - {name: Test, type: trojan, server: example.invalid, port: 443, password: dummy, sni: test.invalid, skip-cert-verify: true, udp: false}
)";
  auto kept = runtimeYaml(profile, o, "abc");
  {
    auto mapped = o;
    string snapshot = "proxy-providers: null\nproxies:\n"
      "  - {name: Test, type: trojan, server: alternate.invalid, port: 443, "
      "password: redacted, sni: test.invalid, skip-cert-verify: true, udp: false}\n";
    mapped.trojanHosts = snapshotHosts(snapshot);
    auto originalFirst = mapped;
    originalFirst.preferOriginal = true;
    Catalog originalCatalog;
    assert(runtimeYaml(profile, originalFirst, "abc", {}, &originalCatalog) == kept);
    assert(originalCatalog.matched.at("Test") == "example.invalid");
    auto changedName = profile;
    changedName.replace(changedName.find("name: Test"), 10, "name: NewNode");
    runtimeYaml(changedName, originalFirst, "abc", {}, &originalCatalog);
    assert(originalCatalog.matched.at("NewNode") == "example.invalid");
    runtimeYaml(changedName, mapped, "abc", {}, &originalCatalog);
    assert(originalCatalog.matched.empty());
    auto result = runtimeYaml(profile, mapped, "abc");
    assert(result.find("alternate.invalid") != string::npos &&
           result.find("example.invalid") == string::npos &&
           result.find("redacted") == string::npos &&
           result.find("password: dummy") != string::npos);
    assert(runtimeYaml(profile, o, "abc") == kept);
    for (string field : {"name: Test", "port: 443", "sni: test.invalid",
                         "skip-cert-verify: true", "udp: false", "type: trojan"}) {
      auto changed = profile;
      changed.replace(changed.find(field), field.size(),
                      field.substr(0, field.find(':') + 2) +
                      (field == "port: 443" ? "8443" : field == "udp: false" ? "true" :
                       field == "skip-cert-verify: true" ? "false" : "different"));
      assert(runtimeYaml(changed, mapped, "abc") == runtimeYaml(changed, o, "abc"));
    }
    try {
      snapshotHosts(snapshot + snapshot.substr(snapshot.find("  -")));
      assert(false);
    } catch (const Error &) {}
  }
  kept = runtimeYaml(profile, legacy, "abc");
  for (auto item : {"listen: 127.0.0.1:1053", "respect-rules: true",
                    "https://resolver.invalid/dns-query",
                    "sni: test.invalid", "skip-cert-verify: true", "udp: false"})
    assert(kept.find(item) != string::npos);
  assert(kept.find("use-system-hosts") == string::npos);
  const string special = "香港 🇭🇰: #1 / [A] & '猫'";
  string unicode = "proxies: [{name: \"" + special +
      "\", type: trojan, server: example.invalid, port: 443, password: '00123', udp: false}]\r\n";
  Catalog parsed;
  auto generated = runtimeYaml(subscriptionBody(" \r\n\xef\xbb\xbf" + unicode, 8192), o, "abc");
  runtimeYaml(generated, o, "abc", {}, &parsed);
  assert(parsed.nodes == set<string>{special});
  assert(generated.find("'00123'") != string::npos);
  runtimeYaml("proxy-providers: {P: {type: file, path: ./a.yaml}}\n"
              "proxy-groups: [{name: Test, type: select, use: [P]}]", o, "abc");
  for (string bad : {"proxies: []", "rules: []", "proxy-providers: []",
                     "proxy-providers: {X: {type: http, url: []}}",
                     "proxy-groups: {}", "---\nfoo: bar"}) {
    try {
      runtimeYaml(sample + bad, o, "abc");
      assert(false);
    } catch (const Error &) {}
  }
  auto second = kept.find("https://second.invalid/dns-query");
  assert(second != string::npos && kept.find("https://first.invalid/dns-query") < second);
  auto custom = runtimeYaml("keep-alive-interval: 45\nsniffer: {enable: true}\n"
                            "dns: {use-system-hosts: false}\n" + sample, o, "abc");
  assert(custom.find("use-system-hosts: false") != string::npos &&
         custom.find("use-system-hosts: true") == string::npos);
  assert(custom.find("keep-alive-interval: 45") != string::npos &&
         custom.find("keep-alive-interval: 30") == string::npos);
  assert(custom.find("sniffer: {enable: true}") != string::npos);
  for (const string key : {"tcp-concurrent", "unified-delay"}) {
    for (const auto *config : {&yaml, &forwarded})
      assert(config->find(key + ": true") == string::npos);
    auto disabled = runtimeYaml(key + ": false\n" + sample, o, "abc");
    assert(disabled.find(key + ": false") != string::npos);
    assert(disabled.find(key + ": true") == string::npos);
  }
  assert(forwarded.find(relayName) != string::npos &&
         forwarded.find("port: 7892") != string::npos);
  for (int i = 0; i < 4; i++) {
    Options invalid = o;
    if (i == 0)
      invalid.port = 7892;
    if (i == 1)
      invalid.tun = true;
    if (i == 2)
      invalid.lan = true;
    if (i == 3)
      invalid.mode = "global";
    try {
      runtimeYaml(sample, invalid, "abc", "Test");
      assert(false);
    } catch (const Error &) {
    }
  }
  assert(yaml.find("0.0.0.0") == string::npos &&
         yaml.find("allow-lan: false") != string::npos);
  try {
    runtimeYaml("<html>", o, "abc");
    assert(false);
  } catch (Error &) {
  }
  {
    string source = R"(proxies:
  - {name: Local, type: direct}
  - {name: '剩余流量：1G', type: http, server: ignored, port: 80}
  - {name: &alias 'A,B', type: http, server: example.org, port: 80, username: *alias}
  - {name: chained, type: http, server: ignored, port: 80, dialer-proxy: Local}
rules: ['GEOSITE,cn,DIRECT']
dns: {enable: true}
)";
    auto rendered = runtimeYaml(source, o, "private-controller");
    assert(bootstrapNodes(rendered) == vector<string>{"A,B"});
    auto temp = bootstrapYaml(rendered, "A,B", 23456, "geo:test");
    ProfileYaml parsed(temp);
    auto top = parsed.fields(parsed.root);
    for (auto key : {"dns", "external-controller", "tun", "secret", "proxy-groups"})
      assert(!top.count(key));
    assert(temp.find("ignored") == string::npos && temp.find("GEOSITE") == string::npos);
    assert(parsed.text(top["port"]) == "23456" && parsed.text(top["allow-lan"]) == "false");
    int seen = 0;
    parsed.each(top["proxies"], [&](auto entry) {
      auto fields = parsed.fields(entry);
      assert(parsed.text(fields["name"]) == "GeoNode" && parsed.text(fields["username"]) == "A,B");
      ++seen;
    });
    assert(seen == 1);
    GeoRoutes routes;
    string mixed = "proxies: [{name: A, type: trojan, server: a.test, port: 443},"
                   "{name: B, type: trojan, server: b.test, port: 443},"
                   "{name: C, type: trojan, server: old.test, port: 443}]";
    addGeoRoutes(routes, mixed, 5);
    mixed.replace(mixed.find("old.test"), 8, "c.test");
    map<string, string> original{{"A", "a.test"}, {"B", "b.test"}, {"C", "c.test"}};
    addGeoRoutes(routes, mixed, 2, &original);
    assert(routes.size() == 4 && routes.back().node == "C" && routes.back().host == "c.test");
  }
  cout << "Unit checks passed" << endl;
  if (argc > 1) {
    if (!getenv("FREECAT_TEST_HOME"))
      return 2;
    auto dir = fs::canonical(getenv("FREECAT_TEST_HOME"));
    if (dir != fs::canonical(g_get_user_data_dir()) ||
        dir != fs::canonical(g_get_user_config_dir()))
      return 2;
    auto data = dir / "freecat-linux";
    fs::create_directories(data);
    if (fs::exists(data / "settings.json") || fs::exists(data / "auth.json"))
      return 2;
    if (argc == 2 && string(argv[1]) == "--openai") {
      Client c;
      c.apply(c.options, sample);
      c.configureOverrides(exampleOverrides());
      c.enableOpenAI(true, "示例出口");
      c.applyOpenAI(openaiCore, "示例出口", 123);
      auto runtime = readFile(c.run);
      assert(runtime.find("DOMAIN-SUFFIX,openai.com,示例出口") != string::npos);
      assert(runtime.find("+.openai.com") != string::npos);
      auto stamp = fs::last_write_time(c.run);
      c.applyOpenAI(openaiCore, "示例出口", 234);
      assert(fs::last_write_time(c.run) == stamp && c.savedOverrides().sync.checked == 234);
      auto settings = readFile(c.cfg / "settings.json");
      try { c.applyOpenAI("broken", "示例出口", 345); assert(false); } catch (const Error &) {}
      assert(readFile(c.cfg / "settings.json") == settings && readFile(c.run) == runtime);
      c.enableOpenAI(false, {});
      assert(!c.savedOverrides().sync.enabled && openaiRules::countManaged(c.savedOverrides()) == 4);
      assert(readFile(c.run) == runtime);
      c.configureOverrides({});
      c.apply(c.options, "proxies: [{name: 'space ', type: direct}]\nrules: ['MATCH,DIRECT']\n");
      auto baseline = readFile(c.run);
      try {
        c.configureOverrides({{}, {{"DOMAIN", "example.org", "space "}}}, Client::OverrideChange::Sync);
        assert(false);
      } catch (const Error &e) { assert(string(e.what()).find("Mihomo -t") != string::npos); }
      assert(c.savedOverrides().empty() && readFile(c.run) == baseline && c.overrideWarning.empty());
      cout << "OpenAI sync checks passed" << endl;
      return 0;
    }
    bool backup = argc == 2 && string(argv[1]) == "--geo-backup";
    bool bootstrap = backup || (argc == 2 && string(argv[1]) == "--geo-bootstrap");
    bool onlineGeo = bootstrap || (argc == 2 && string(argv[1]) == "--geo-online");
    if (onlineGeo || (argc == 3 && string(argv[1]) == "--geo")) {
      fs::path mirror = onlineGeo ? "" : argv[2];
      Client c;
      for (auto &[remote, local] : geoNames) assert(!fs::exists(data / local));
      c.apply(o, sample);
      for (auto &[remote, local] : geoNames) assert(!fs::exists(data / local));
      auto get = [&](string url) {
        assert(url.rfind(geoUrl, 0) == 0);
        auto name = url.substr(geoUrl.size());
        assert(name.find('/') == string::npos);
        return readFile(mirror / name);
      };
      string profile = "proxies: [{name: Local, type: direct}]\n"
                       "rules: ['GEOSITE,cn,DIRECT','IP-ASN,13335,DIRECT','GEOIP,CN,DIRECT','MATCH,DIRECT']";
      if (bootstrap)
        profile = "proxies: [{name: Offline, type: http, server: 127.0.0.1, port: 18081},"
                  "{name: Mirror, type: http, server: 127.0.0.1, port: 18082}]\n" +
                  profile.substr(profile.find("rules:"));
      if (backup) {
        string node = "proxies: [{name: Test, type: trojan, port: 18083, sni: github.com, "
                      "password: fixture, udp: true, skip-cert-verify: false, server: ";
        profile = node + "127.0.0.2}]\n" + profile.substr(profile.find("rules:"));
        c.fallbackFile = dir / "backup.yaml";
        save(c.fallbackFile, node + "backup.test}]");
        o = c.options;
        o.preferOriginal = true;
        o.trojanHosts = snapshotHosts(bundledEndpoints);
      }
      Catalog catalog;
      runtimeYaml(profile, o, c.secret, {}, &catalog);
      auto &needed = catalog.geo;
      assert(needed.size() == 3 && !needed.count("geoip.dat"));
      if (!onlineGeo) prepareGeo(data, needed, get);
      c.apply(o, profile);
      assert(!fs::exists(data / "GeoIP.dat"));
      for (auto &name : needed) assert(fs::file_size(data / geoNames.at(name)) > 1024);
      c.startSession();
      assert(c.pid && c.api("/version"));
      c.stop();
      profile = "geodata-mode: true\n" + profile;
      runtimeYaml(profile, o, c.secret, {}, &catalog);
      if (!onlineGeo) prepareGeo(data, catalog.geo, get);
      if (backup) {
        // A remembered endpoint is now offline and the override is unreadable.
        // Only the original server in the raw profile can fetch GeoIP.dat.
        profile.replace(profile.find("127.0.0.2"), 9, "backup.test");
        save(c.raw, profile);
        save(c.fallbackFile, "proxies: [{name: Test, type: trojan, port: 18083, sni: github.com, "
                             "udp: true, skip-cert-verify: false, server: offline.test}]");
        o = c.fileFallback(o);
        fs::remove(c.fallbackFile);
        fs::create_symlink(c.fallbackFile, c.fallbackFile);
        c.apply(o);
      } else {
        c.apply(o, profile);
      }
      assert(!c.missingGeo());
      if (bootstrap) {
        for (auto &entry : fs::directory_iterator(data))
          assert(entry.path().filename().string().rfind(".geo-", 0) != 0);
        assert(!c.pid && waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD);
      }
      if (!onlineGeo)
        for (auto &[remote, local] : geoNames)
          assert(readFile(data / local) == readFile(mirror / remote));
      c.startSession();
      assert(c.pid && c.api("/version"));
      c.stop();
      cout << (onlineGeo ? "Geo download" : "Geo mirror")
           << ", cache and both Mihomo GeoIP modes passed" << endl;
      return 0;
    }
    if (argc == 2 && string(argv[1]) == "--test-tun") {
      auto parent = getenv("FREECAT_PARENT_NET");
      if (!parent || fs::read_symlink("/proc/self/ns/net") == parent) return 2;
      Client c;
      auto source = "hosts: {check.invalid: 192.0.2.55}\n" + sample;
      c.apply(o, source);
      c.configureOverrides(exampleOverrides());
      c.start(true);
      c.setTun(true, false);
      assert(c.options.tun && !c.preferTun);
      assert(c.protocols.count("示例出口") && c.overrideWarning.empty());
      cout << "TUN READY" << endl;
      string line;
      getline(cin, line);
      c.setTun(false);
      assert(!c.options.tun && readFile(c.raw) == source);
      assert(c.protocols.count("示例出口") && c.overrideWarning.empty());
      assert(readFile(c.run).find("dns-hijack") == string::npos);
      c.stop();
      return line == "done" ? 0 : 1;
    }
    if (argc == 3 && string(argv[1]) == "--local-route") {
      {
        Client first;
        Options localOptions;
        localOptions.port = stoi(argv[2]);
        first.apply(localOptions, readFile(dir / "fixture.yaml"));
        first.start(true);
        first.select("Route", "本地 🐈 #1");
        first.stop();
        assert(readFile(first.cfg / "settings.json").find("本地") == string::npos);
      }
      Client c;
      c.startSession();
      assert(c.groups.at("Route").current == "本地 🐈 #1");
      auto before = c.selections;
      c.selections[sha("Route")] = sha("removed");
      c.restoreSelections();
      assert(c.groups.at("Route").current == "本地 🐈 #1");
      c.selections = before;
      c.select("Route", "本地 🐈 #1");
      c.list();
      assert(c.groups.at("Route").current == "本地 🐈 #1");
      c.stop();
      c.startSession();
      assert(c.groups.at("Route").current == "本地 🐈 #1");
      assert(!c.closeOld);
      c.select("Route", "DIRECT");
      cout << "INSPECT" << endl;
      string commandLine;
      getline(cin, commandLine);
      assert(commandLine == "inspect");
      auto open = ConnectionList::fetch(c.secret);
      assert(open.rows.size() == 2);
      assert(count_if(open.rows.begin(), open.rows.end(), [](auto &row) {
        return row.used("Route", "DIRECT");
      }) == 1);
      c.closeOld = true;
      c.select("Route", "REJECT");
      assert(c.selectionWarning.empty());
      cout << "CLOSED" << endl;
      getline(cin, commandLine);
      assert(commandLine == "continue");
      c.closeOld = false;
      map<string, string> candidates{{"first", "loopback"}, {"second", "loopback"},
                                     {"本地 🐈 #1", "loopback"}};
      auto measure = [](const string &name, int) { return name == "本地 🐈 #1" ? 15 : 0; };
      try {
        c.selectRoute(c.options, candidates, false, measure);
        assert(false);
      } catch (const Error &) {}
      assert(c.groups.at("Route").current == "REJECT");
      assert(c.delays.at("first") == 0 && c.delays.at("second") == 0);
      c.stop();
      c.startSession();
      c.selectRoute(c.options, candidates, false, measure);
      assert(c.groups.at("Route").current == "本地 🐈 #1");
      assert(c.quality.recent("本地 🐈 #1", time(nullptr)).size() == 1);
      c.list();
      assert(c.quality.recent("本地 🐈 #1", time(nullptr)).size() == 1);
      auto chain = exampleOverrides();
      chain.proxies.front().dialer = "Route";
      c.configureOverrides(chain);
      assert(c.overrideWarning.empty() && c.protocols.count("示例出口"));
      assert(c.groups.at("Route").current == "本地 🐈 #1");
      cout << "READY" << endl;
      string line;
      getline(cin, line);
      {
        auto saved = c.selections;
        map<string,string> eligible{{"first","gw1"},{"本地 🐈 #1","gw2"}};
        c.selectRoute(c.options, eligible, false, [](const string &n,int){return n=="first"?30:0;});
        assert(c.groups.at("Route").current == "first" && c.selections == saved);
        c.selectRoute(c.options, eligible, false, [](const string &,int){return 25;});
        assert(c.groups.at("Route").current == "本地 🐈 #1" && c.selections == saved);
        c.selectRoute(c.options, eligible, true, [](const string &name, int) {
          assert(name == "first");
          return 120;
        }, false, true);
        assert(c.groups.at("Route").current == "first" && c.selections == saved);
      }
      c.logout();
      assert(!fs::exists(c.historyPath) && c.quality.records.empty() && c.selections.empty());
      return line == "done" ? 0 : 1;
    }
    {
      auto file = data / "quality-test.txt";
      auto now = time(nullptr);
      RouteHistory first;
      first.bind({{"private node", "host.invalid"}});
      for (int i = 1; i <= 25; ++i)
        first.record(file, {{"private node", i}}, now - 25 + i);
      first.record(file, {{"private node", -1}}, now);
      auto stored = readFile(file);
      assert(stored.find("private") == string::npos && stored.find("host.invalid") == string::npos);
      auto legacyId = sha("legacy node" + string(1, '\0') + "old.invalid");
      save(file, "invalid row\n" + legacyId + " " + to_string(now) + " 77\n" + stored);
      RouteHistory restored;
      restored.load(file, now);
      restored.bind({{"legacy node", "old.invalid"}});
      assert(restored.recent("legacy node", now).at(0).ms == 77);
      assert(restored.recent("legacy node", now, 1).empty());
      restored.bind({{"private node", "host.invalid"}});
      auto items = restored.recent("private node", now);
      assert(items.size() == 20 && items.front().ms == 6 && items.back().ms == 25);
      assert(restored.recent("private node", now, 0).empty());
      RouteHistory::Targets samples;
      samples[0]["private node"] = 55;
      samples[1]["private node"] = 0;
      restored.record(file, {{"private node", 55}}, now, samples);
      RouteHistory byUrl;
      byUrl.bind({{"private node", "host.invalid"}});
      byUrl.load(file, now);
      assert(byUrl.recent("private node", now, 0).at(0).ms == 55);
      assert(byUrl.recent("private node", now, 1).at(0).ms == 0);
      assert(byUrl.predicted("private node", 45, now, 0) > byUrl.predicted("private node", 45, now, 1));
      restored.bind({{"private node", "other.invalid"}});
      assert(restored.recent("private node", now).empty());
    }
    {
      Client fresh;
      assert(fresh.automatic() && fresh.options.trojanHosts->size() == 121);
      assert(fresh.options.preferOriginal);
      auto path = fresh.verifiedPath;
      save(path, "not json");
      assert(!subscription::VerifiedRoute::load(path).checked);
      save(fresh.raw, profile);
      Catalog info;
      runtimeYaml(profile, fresh.options, fresh.secret, {}, &info);
      auto id = sha(string("Test") + '\0' + info.endpoints.at("Test"));
      auto scope = fresh.routeScope(profile);
      subscription::VerifiedRoute entry{scope, id, "original", time(nullptr)};
      entry.write(path);
      auto record = subscription::VerifiedRoute::load(path);
      assert(record.valid(scope, entry.checked + 899));
      assert(!record.valid(scope, entry.checked + 900));
      assert(!record.valid(scope, entry.checked - 1));
      assert(!record.valid(fresh.routeScope(profile + "# changed"), entry.checked));
      fresh.email = "other@example.invalid";
      fresh.restoreVerifiedRoute();
      assert(!fresh.resumedRoute);
      fresh.email.clear();
      fresh.restoreVerifiedRoute();
      assert(fresh.resumedRoute && fresh.options.preferOriginal);
      assert(readFile(path).find("example.invalid") == string::npos);
      fresh.fallbackFile = data / "backup.yaml";
      save(fresh.fallbackFile, profile);
      auto local = fresh.fileFallback(fresh.options);
      assert(!local.preferOriginal && local.fallbackVersion == sha(profile));
      assert(local.trojanHosts->size() == 1);
      fs::remove(fresh.fallbackFile);
      vector<fs::path> staged;
      for (const auto &file : {fresh.cfg / "auth.json", fresh.raw, fresh.run,
               fresh.data / "candidate.raw", fresh.data / "candidate.yaml",
               fresh.data / "pending-update",
               fresh.data / "raw_sub.yaml.previous", fresh.data / "runtime_config.yaml.previous",
               fresh.verifiedPath, fresh.historyPath}) {
        staged.emplace_back(file.string() + ".new");
        save(staged.back(), "fixture");
      }
      save(fresh.data / "unrelated.new", "keep");
      assert(fresh.logArchive.append("INFO", "old event"));
      fresh.logout();
      assert(!fs::exists(fresh.data / "freecat.log"));
      for (auto &file : staged) assert(!fs::exists(file));
      assert(readFile(fresh.data / "unrelated.new") == "keep");
      assert(!fs::exists(path) && !fresh.resumedRoute);
      assert(fresh.automatic());
    }
    {
      Client restored;
      assert(restored.automatic());
      restored.setAutomatic(false);
      restored.logout();
    }
    { Client disabled; assert(!disabled.automatic()); }
    save(data / "settings.json", R"({"trusted_endpoint_version":"older"})");
    { Client changed; assert(!changed.automatic()); }
    {
      Client first;
      Group group{"DIRECT", {"a", "b", "c", "d", "e", "f"}, true};
      first.groups["Main"] = first.groups["GLOBAL"] = group;
      map<string, string> hosts;
      for (auto &name : group.names) hosts[name] = name;
      auto failedWave = [&](const Options &route) {
        first.delays.clear();
        try {
          first.selectRoute(route, hosts, true, [](const string &, int) { return 0; }, true);
          assert(false);
        } catch (const Client::NoRoute &) {}
        return first.delays;
      };
      auto original = first.options;
      original.preferOriginal = true;
      auto bundled = original;
      bundled.preferOriginal = false;
      auto file = bundled;
      file.fallbackVersion = "fixture";
      auto global = original;
      global.mode = "global";
      const map<string, int> front{{"a", 0}, {"b", 0}, {"c", 0}};
      const map<string, int> back{{"d", 0}, {"e", 0}, {"f", 0}};
      assert(failedWave(original) == front);
      assert(failedWave(bundled) == front);
      assert(failedWave(original) == back);
      assert(failedWave(global) == front);
      assert(failedWave(file) == front);
      assert(failedWave(bundled) == back);
    }
    {
      Client c;
      auto proxies = parse(R"({"a":{"type":"Http","id":"one","history":[
          {"time":"2025-01-01T00:00:00.123456789Z","delay":0}]},"b":{"type":"Http"}})");
      c.updateProxies(proxies.get());
      assert(c.delays.at("a") == 0 && c.measuredAt.at("a") == 1735689600123456LL);
      auto batch = Client::probeDelay("", {"a"}, [](string path) {
        if (path.find("gstatic") == string::npos) throw HttpError(504);
        return parse(R"({"delay":37})");
      });
      c.recordDelays(batch);
      c.updateProxies(proxies.get());
      assert(c.delays.at("a") == 37);
      auto measured = c.measuredAt.at("a");
      c.acceptLatency("a", {0, measured});
      assert(c.delays.at("a") == 37);
      c.acceptLatency("a", {51, measured + 1});
      c.updateProxies(proxies.get());
      assert(c.delays.at("a") == 51);

      c.pendingBatch = {"a", "b"};
      c.updateProxies(parse(R"({"a":{"type":"Http","id":"one"},
          "b":{"type":"Http","history":[{"delay":12}]}})").get());
      assert(c.delays.at("a") == 51 && !c.delays.count("b"));
      c.finishBatch(true);
      c.acceptLatency("b", {12, c.measuredAt.at("b")});
      assert(!c.delays.count("b"));
      c.updateProxies(parse(R"({"a":{"type":"Http","id":"two"}})").get());
      assert(c.delays.empty() && c.measuredAt.empty());
    }
    {
      Client first;
      first.options.mode = "rule";
      first.groups["Main"] = {"Auto", {"Auto"}, true};
      first.groups["Auto"] = {"Node A", {"Node A"}, false};
      first.groups["GLOBAL"] = {"DIRECT", {"DIRECT"}, true};
      assert(first.currentPath() == vector<string>({"Main", "Auto", "Node A"}));
      first.groups["Auto"].current = "Main";
      assert(first.currentPath().empty());
      first.groups["Other"] = {"B", {"B"}, true};
      assert(first.primaryGroup().empty());
      first.options.mode = "global";
      assert(first.currentPath() == vector<string>({"GLOBAL", "DIRECT"}));
      first.options.mode = "direct";
      assert(first.currentPath() == vector<string>({"DIRECT"}));
      first.closeToTray = true;
      first.recentNodes = {first.memberId("Node A")};
      first.toggleFavorite("Node A");
      assert(readFile(data / "settings.json").find("Node A") == string::npos);
    }
    {
      Client restored;
      assert(restored.closeToTray && restored.favorites.count(restored.memberId("Node A")));
      assert(restored.recentNodes == vector<string>{restored.memberId("Node A")});
      restored.logout();
      assert(restored.recentNodes.empty() && restored.favorites.empty());
    }
    {
      Client first;
      first.apply(o, sample);
      first.configureOverrides(exampleOverrides());
    }
    {
      Client restored;
      restored.startSession();
      assert(restored.protocols.count("示例出口") && restored.savedOverrides().rules.size() == 4);
      restored.logout();
      assert(!field(parse(readFile(data / "settings.json")).get(), "overrides"));
    }
    save(
        data / "settings.json",
        R"({"custom_hosts":["https://test.example"],"subscribe_user_agent":"FreeCatTest","component_update_days":4,"unknown":42})");
    Client c;
    assert(c.automatic());
    assert(!c.autoConnect && !c.autostart.enabled());
    c.autostart.set(true);
    assert(c.autostart.enabled());
    c.autostart.set(false);
    assert(!fs::exists(c.autostart.path));
    save(c.autostart.path, "custom");
    try {
      c.autostart.set(true);
      assert(false);
    } catch (const Error &) {
    }
    assert(readFile(c.autostart.path) == "custom");
    fs::remove(c.autostart.path);
    assert(c.baseline == "3.1.0" && c.interval == 4 && c.custom.size() == 1 &&
           c.ua == "FreeCatTest" && c.options.port == 7890);
    auto fixture = dir / "updates";
    fs::create_directory(fixture);
    {
      string bytes(2048, 'g');
      const set<string> required{"geosite.dat"};
      auto dest = fixture / "GeoSite.dat";
      save(dest, string(2048, 'x'));
      assert(!geoCached(dest));
      save(dest, "partial");
      for (bool offline : {true, false}) {
        try {
          prepareGeo(fixture, required, [&](string url) {
            if (offline) throw Error("offline");
            return url == geoUrl + "geosite.dat.sha256sum" ? sha(bytes) : string(2048, 'x');
          });
          assert(false);
        } catch (const Error &e) {
          assert(string(e.what()).find("GeoSite.dat") != string::npos);
        }
        assert(readFile(dest) == "partial");
      }
      prepareGeo(fixture, required, [&](string url) {
        assert(url == geoUrl + "geosite.dat" || url == geoUrl + "geosite.dat.sha256sum");
        return url == geoUrl + "geosite.dat" ? bytes : sha(bytes);
      });
      assert(readFile(dest) == bytes);
      prepareGeo(fixture, required, [](string) -> string { throw Error("unexpected request"); });
      save(dest, string(2048, 'x'));
      assert(!geoCached(dest));
      prepareGeo(fixture, required, [&](string url) {
        return url == geoUrl + "geosite.dat" ? bytes : sha(bytes);
      });
      assert(readFile(dest) == bytes && geoCached(dest));
    }
    for (auto &[remote, file] : geoNames)
      save(fixture / file, "old");
    auto get = [](string url) {
      return url.find(".sha256sum") != string::npos ? sha("new") + "  file"
                                                    : string("new");
    };
    try {
      updateComponents(fixture, false, [&](string url) {
        return url == geoUrl + "geosite.dat" ? string("corrupt") : get(url);
      });
      assert(false);
    } catch (Error &) {
    }
    for (auto &[remote, file] : geoNames)
      assert(readFile(fixture / file) == "old");
    updateComponents(fixture, false, get);
    for (auto &[remote, file] : geoNames)
      assert(readFile(fixture / file) == "new");
    assert(updateComponents(fixture, false, get).find("已是最新") !=
           string::npos);
    save(fixture / "mihomo", "previous");
    if (auto record = getenv("FREECAT_RELEASE_FIXTURE")) {
      auto release = readFile(record);
      auto info = releaseInfo(release);
      assert(info.url.find(architecture) != string::npos);
      try {
        updateComponents(fixture, true, [&](string url) {
          return url == info.url ? string("corrupt") : release;
        });
        assert(false);
      } catch (Error &) {
      }
      assert(readFile(fixture / "mihomo") == "previous");
      if (auto package = getenv("FREECAT_CORE_FIXTURE")) {
        auto result = updateComponents(fixture, true, [&](string url) {
          return url == info.url ? readFile(package) : release;
        });
        assert(fs::exists(fixture / "managed.sha256"));
        cout << result << endl;
      }
      if (getenv("FREECAT_DOWNLOAD_TEST")) {
        cout << updateComponents(fixture, true, [&](string url) {
          return url == info.url ? download(url, 0) : release;
        }) << endl;
        cout << updateComponents(fixture, false, [](string url) {
          return download(url, 0);
        }) << endl;
      }
    }
    if (fs::exists(c.raw) || fs::exists(c.run) || !c.jwt.empty())
      return 2;
    auto defaultOptions = c.options;
    defaultOptions.port = o.port;
    c.apply(defaultOptions, sample);
    auto saved = parse(readFile(data / "settings.json"));
    assert(num(saved.get(), "unknown") == 42 &&
           val(saved.get(), "subscribe_user_agent") == "FreeCatTest");
    c.startSession();
    {
      auto draft = exampleOverrides();
      auto baseline = readFile(c.run);
      auto collision = draft;
      collision.proxies[0].name = "Local";
      try { c.configureOverrides(collision); assert(false); } catch (const Error &) {}
      assert(c.savedOverrides().empty() && readFile(c.run) == baseline);
      c.configureOverrides(draft);
      assert(c.protocols.count("示例出口") && readFile(c.raw) == sample);
      auto tun = c.options;
      tun.tun = true;
      auto check = data / "tun-check.yaml";
      save(check, runtimeYaml(sample, tun, c.secret));
      command({c.binary, "-t", "-d", data, "-f", check});
      fs::remove(check);
      c.apply(c.options, sample);
      for (auto path : {c.cfg / "settings.json", c.run, c.raw, data / "runtime_config.yaml.previous"})
        assert((fs::status(path).permissions() & fs::perms::mask) == fs::perms(0600));
      auto changed = sample;
      while (changed.find("Test") != string::npos) changed.replace(changed.find("Test"), 4, "Renamed");
      c.apply(c.options, changed);
      assert(!c.protocols.count("示例出口") && c.groups.count("Renamed") &&
             c.overrideWarning.find("dialer-proxy") != string::npos && !c.savedOverrides().empty());
      c.apply(c.options, sample);
      assert(c.overrideWarning.empty() && c.protocols.count("示例出口"));
      c.apply(c.options, "proxies: [{name: Local, type: direct}]\n"
                         "proxy-groups: [{name: Test, type: select, include-all: true}]\n"
                         "rules: ['MATCH,Test']\n");
      assert(c.groups.at("Test").names == vector<string>{"Local"});
      // Mihomo trims rule targets but preserves trailing spaces in proxy names.
      // This passes the reference check, then fails only the merged -t check.
      c.apply(c.options, "proxies: [{name: 'space ', type: direct}]\nrules: ['MATCH,DIRECT']\n");
      c.configureOverrides({{}, {{"DOMAIN", "example.org", "space "}}});
      assert(c.overrideWarning.find("Mihomo -t") != string::npos && c.pid && !c.options.overrides);
      assert(readFile(c.run).find("example.org") == string::npos && c.savedOverrides().rules.size() == 1);
      c.configureOverrides({});
      c.apply(c.options, sample);
      c.configureOverrides(draft);
      c.configureOverrides({});
      assert(!c.protocols.count("示例出口") && readFile(c.run) == baseline && c.savedOverrides().empty());
      assert(!fs::exists(c.run.string() + ".previous"));
    }
    auto tunConfig = c.api("/configs");
    assert(ConnectionList::inspect(c.secret, c.pid, data / "geoip.metadb").rss > 0);
    if (fs::exists(data / "geoip.metadb")) {
      Regions regions(data / "geoip.metadb");
      assert(!regions.lookup("8.8.8.8").empty() && regions.lookup("example.org").empty());
    }
    assert(!c.coreLog->take().empty());
    c.api("/connections", "DELETE");
    auto localFile = data / "fixture.yaml";
    save(localFile, "proxies: [{name: LocalNode, type: http, server: 127.0.0.1, port: 13333}]");
    c.importProvider(localFile);
    assert(!c.providers().empty() && readFile(c.raw) == sample);
    c.api("/providers/proxies/FreeCat-local", "PUT");
    Network advanced;
    advanced.values = {{"ipv6","false"},{"stack","system"},{"tcp-concurrent","true"},
      {"sniffer","true"},{"unified-delay","true"},{"dns-mode","fake-ip"},
      {"nameserver","https://dns.google/dns-query"},{"find-process-mode","off"},
      {"route-address","0.0.0.0/0"},{"url0","https://test.example/check"},
      {"bypass","*.example.org,192.0.2.0/24"},{"interface-name","lo"}};
    auto withEndpoint = sample;
    withEndpoint.insert(withEndpoint.find("proxy-groups:"),
        " - {name: Probe, type: http, server: 127.0.0.1, port: 13334}\n");
    c.apply(c.options, withEndpoint);
    c.recordDelays({{"Probe", 29}});
    c.list();
    assert(c.delays.at("Probe") == 29);
    c.apply(c.options, withEndpoint);
    assert(c.delays.at("Probe") == 29);
    auto changedEndpoint = withEndpoint;
    changedEndpoint.replace(changedEndpoint.find("13334"), 5, "13335");
    c.apply(c.options, changedEndpoint);
    assert(!c.delays.count("Probe") && !c.measuredAt.count("Probe"));
    auto memberBefore = c.memberId("Probe");
    auto historyBefore = c.quality.ids.at("Probe");
    c.configureNetwork(advanced);
    assert(c.memberId("Probe") == memberBefore && c.quality.ids.at("Probe") != historyBefore);
    bool customProbe = false;
    Client::probeDelay("VM", {}, [&](string path) {
      if (path.find(escape(advanced.url(0))) != string::npos) customProbe = true;
      return parse(R"({"delay":20})");
    }, advanced);
    assert(customProbe);
    auto live = c.api("/configs");
    assert(!num(live.get(),"ipv6") && num(live.get(),"tcp-concurrent"));
    assert(readFile(c.run).find("fake-ip") != string::npos);
    assert(advanced.list("bypass").size() == 2);
    for (auto key : {"url0","route-address","stack","nameserver","bypass"}) {
      auto bad = advanced;
      bad.values[key] = "bad 'value";
      try { c.configureNetwork(bad); assert(false); } catch (const Error &) {}
      assert(c.options.net.values == advanced.values);
    }
    c.configureNetwork({});
    assert(c.quality.ids.at("Probe") == historyBefore);
    c.apply(c.options, sample);
    c.resetConnections();
    c.select("Test", "LocalNode");
    c.select("Test", "DIRECT");
    c.importProvider("");
    assert(c.options.provider.empty());
    assert(field(field(tunConfig.get(), "tun"), "enable") &&
           !num(field(tunConfig.get(), "tun"), "enable"));
    if (!c.tunProblem(c.binary).empty()) {
      auto beforeTun = readFile(c.run);
      try {
        c.setTun(true);
        assert(false);
      } catch (const Error &) {}
      assert(c.pid && !c.options.tun && !c.preferTun && readFile(c.run) == beforeTun);
    }
    cout << str(c.api("/version").get()) << endl;
    c.chooseNode("Test", "Local");
    c.chooseNode("Test", "DIRECT");
    c.chooseNode("Test", "Local");
    assert(c.recentNodes == vector<string>({c.memberId("Local"), c.memberId("DIRECT")}));
    c.select("Test", "DIRECT");
    assert(c.recentNodes.front() == c.memberId("Local"));
    c.list();
    assert(c.groups.at("Test").current == "DIRECT");
    assert(c.automatic() && c.matched.empty());
    c.autoPick();
    assert(c.groups.at("Test").current == "DIRECT");
    {
      auto unreachable = string(
          "proxies: [{name: TestNode, type: trojan, server: 127.0.0.1, port: 1, "
          "password: dummy, sni: test.invalid, udp: false, skip-cert-verify: false}]\n"
          "proxy-groups: [{name: LocalGroup, type: select, proxies: [TestNode]}]\n"
          "rules: ['MATCH,LocalGroup']\n");
      auto local = c.options;
      local.trojanHosts = snapshotHosts(
          "proxies: [{name: TestNode, type: trojan, server: backup.invalid, port: 1, "
          "sni: test.invalid, udp: false, skip-cert-verify: false}]\n");
      unreachable += "hosts: {backup.invalid: 127.0.0.1}\n";
      auto oldProfile = readFile(c.run);
      auto oldPid = c.pid;
      try { c.applyOnce(local, unreachable, true); assert(false); }
      catch (const Client::NoRoute &) {}
      assert(c.pid == oldPid && readFile(c.raw) == sample && readFile(c.run) == oldProfile);
      assert(c.groups.at("Test").current == "DIRECT" && !fs::exists(c.verifiedPath));
      c.apply(local, unreachable);
      auto before = readFile(c.run);
      assert(c.options.preferOriginal && c.matched.at("TestNode") == "127.0.0.1");
      try { c.connectProxy(false, false); assert(false); }
      catch (const Client::NoRoute &) {}
      assert(c.pid && c.options.preferOriginal && readFile(c.run) == before);
      assert(readFile(c.raw) == unreachable && c.groups.count("LocalGroup"));
      c.apply(defaultOptions, sample);
      c.select("Test", "DIRECT");
    }
    c.setAutomatic(false);
    try {
      c.setAutomatic(true);
      assert(false);
    } catch (const Error &) {}
    assert(!c.automatic() && c.pid && readFile(c.raw) == sample);
    assert(c.groups.at("Test").current == "DIRECT");
    auto original = readFile(c.run);
    auto goodExit = [](int) -> Client::ExitChecks { return {"通过", "通过"}; };
    auto brokenExit = [](int port) -> Client::ExitChecks {
      return {port == 7892 ? "通过" : "失败", "失败"};
    };
    try {
      c.toggleRelay("Test", brokenExit);
      assert(false);
    } catch (const Error &) {
    }
    assert(c.relayGroup.empty() && c.pid &&
           c.groups.at("Test").current == "DIRECT");
    c.toggleRelay("Test", goodExit);
    assert(c.groups.at("Test").current == relayName &&
           c.protocols.count(relayName));
    assert(readFile(c.run) == original && readFile(c.raw) == sample);
    c.toggleRelay("Test", goodExit);
    assert(!c.protocols.count(relayName) &&
           c.groups.at("Test").current == "DIRECT");
    // Force a filesystem failure after successful PUT, before pair commit.
    auto conflict = data / "pending-update.new";
    fs::create_directory(conflict);
    auto changed = o;
    changed.mode = "global";
    try {
      c.apply(changed, sample + "# new version\n");
      assert(false);
    } catch (const Error &) {}
    fs::remove(conflict);
    assert(c.pid && val(c.api("/configs").get(), "mode") == o.mode);
    assert(readFile(c.run) == original && readFile(c.raw) == sample);
    assert(readFile(data / "runtime_config.yaml.previous") == original);
    auto before = chrono::steady_clock::now();
    c.changeMode("direct");
    assert(val(c.api("/configs").get(), "mode") == "direct");
    assert(readFile(c.run) == original);
    assert(val(parse(readFile(data / "settings.json")).get(), "mode") ==
           "direct");
    cout << "Mode PATCH and verification: "
         << chrono::duration_cast<chrono::milliseconds>(
                chrono::steady_clock::now() - before)
                .count()
         << " ms" << endl;
    o.mode = "global";
    c.apply(o);
    assert(val(c.api("/configs").get(), "mode") == "global");
    cout << str(c.api("/traffic").get()) << endl;
    try {
      c.apply(o, "bad");
      assert(false);
    } catch (Error &) {
    }
    assert(readFile(c.raw) == sample);
    c.stop();
    c.host = "https://old.example";
    c.custom = {"https://old.example", "https://new.example"};
    int probes = 0, requests = 0, downloads = 0;
    int response = 200;
    auto good = readFile(c.raw);
    c.send = [&](string url, string method, string body, string auth,
                 string agent) -> Response {
      if (method == "POST") {
        assert(url == "https://old.example/api/v1/passport/auth/login");
        auto credentials = parse(body);
        assert(auth.empty() &&
               val(credentials.get(), "email") == "demo@example.invalid" &&
               val(credentials.get(), "password") == "test");
        return Response{R"({"data":{"auth_data":"test-session"}})"};
      }
      assert(method == "GET" && body.empty());
      if (url == "https://new.example/api/v1/guest/comm/config") {
        ++probes;
        return Response{R"({"data":{}})"};
      }
      if (url == "https://sub.example/config") {
        ++downloads;
        assert(auth.empty() && agent == "FreeCatTest");
        if (response == 0)
          return Response{"  <!DOCTYPE html>"};
        if (response != 200)
          throw HttpError(response);
        Response r{good};
        r.hours = 6;
        return r;
      }
      ++requests;
      assert(auth == "Authorization: test-session");
      if (url == "https://old.example/api/v1/user/getSubscribe")
        throw TransportError(CURLE_OPERATION_TIMEDOUT);
      assert(url == "https://new.example/api/v1/user/getSubscribe");
      return Response{
          R"({"data":{"subscribe_url":"https://sub.example/config","u":1,"d":2,"transfer_enable":10}})"};
    };
    c.login("demo@example.invalid", "test");
    assert(c.jwt == "test-session");
    fs::remove(c.cfg / "auth.json");
    save(c.raw, "not a profile");
    c.startSession();
    assert(c.pid && readFile(c.raw) == good && c.usedBytes == 3 &&
           c.totalBytes == 10);
    assert(c.due - c.lastRefresh >= 21600 && probes == 1 && requests == 2 &&
           downloads == 1);
    assert(val(parse(readFile(data / "settings.json")).get(), "last_gateway") ==
           "https://new.example");
    c.resumeSession(false, false);
    assert(c.pid && downloads == 1);
    {
      c.configureOverrides(exampleOverrides());
      auto pass = exchange(c.password, {});
      auto pending = c.prefetchSubscription();
      pending.wait();
      assert(downloads == 2 && c.pid && readFile(c.raw) == good);
      auto revision = c.refreshRevision;
      auto generation = c.generation;
      c.refresh(&pending);
      assert(c.generation == generation);
      assert(c.protocols.count("示例出口") && c.overrideWarning.empty());
      good += "# subscription revision\n";
      c.refresh();
      assert(readFile(c.raw) == good && c.protocols.count("示例出口") && c.overrideWarning.empty());
      c.configureOverrides({});
      assert(!pending.valid() && c.refreshRevision == revision + 2 &&
             c.usedBytes == 3 && c.due - c.lastRefresh == 6 * 3600);
      c.password = pass;
    }
    c.stop();
    c.resumeSession(false, false);
    assert(!c.pid);
    auto priorCos = c.cos;
    c.cos = "invalid";
    auto diagnosis = c.diagnostics();
    assert(diagnosis.find("本地订阅　格式正常") != string::npos &&
           diagnosis.find("test-session") == string::npos);
    c.cos = priorCos;
    assert(probes == 2);
    for (int status : {403, 567, 0}) {
      response = status;
      try {
        c.refresh();
        assert(false);
      } catch (const Error &e) {
        assert(string(e.what()).find(status ? to_string(status) : "网页") !=
               string::npos);
      }
      assert(readFile(c.raw) == good && c.due > time(nullptr) && probes == 2);
    }
    for (int status : {403, 567, 429}) {
      int calls = 0;
      c.send = [&](string, string, string, string, string) -> Response {
        ++calls;
        throw HttpError(status);
      };
      try {
        c.refresh();
        assert(false);
      } catch (const HttpError &e) {
        assert(e.status == status && calls == 1);
      }
    }
    int posts = 0;
    c.send = [&](string, string method, string, string, string) -> Response {
      assert(method == "POST");
      ++posts;
      throw TransportError(CURLE_OPERATION_TIMEDOUT);
    };
    try {
      c.login("demo@example.invalid", "test");
      assert(false);
    } catch (const TransportError &) {
      assert(posts == 1 && c.host.empty());
    }
    assert(c.lastLoginFailure == "https://new.example");
    c.send = [](string url, string method, string body, string auth, string) {
      assert(method == "GET" && body.empty() && auth.empty());
      assert(url == "https://old.example/api/v1/guest/comm/config");
      return Response{R"({"data":{}})"};
    };
    c.discover();
    assert(c.host == "https://old.example");
    c.custom.clear();
    auto unavailable = [&] {
      promise<string> pending;
      c.bootstrap = pending.get_future().share();
      pending.set_exception(make_exception_ptr(TransportError(CURLE_OPERATION_TIMEDOUT)));
      c.host.clear();
    };
    c.preferred = "https://old.example";
    unavailable();
    c.discover();
    assert(c.host == c.preferred);
    unavailable();
    c.preferred.clear();
    try {
      c.discover();
      assert(false);
    } catch (const Error &e) {
      assert(string(e.what()).find("下载网关列表超时") != string::npos);
    }
    c.jwt.clear();
    int backupChecks = 0;
    c.send = [&](string url, string method, string body, string auth, string) {
      assert(method == "GET" && body.empty() && auth.empty());
      ++backupChecks;
      if (url == "https://tuc.skyoutdoors.com.cn/api/v1/guest/comm/config")
        throw TransportError(CURLE_OPERATION_TIMEDOUT);
      assert(url == "https://tccdnclient.miaowuppaa.com/api/v1/guest/comm/config");
      return Response{R"({"data":{}})"};
    };
    c.tryBackupGateway();
    assert(c.host == "https://tccdnclient.miaowuppaa.com" && backupChecks == 2);
    try {
      c.tryBackupGateway();
      assert(false);
    } catch (const Error &) {}
    assert(backupChecks == 3 && c.host == "https://tccdnclient.miaowuppaa.com");
    c.options.tun = true;
    c.preferTun = true;
    c.stop();
    c.persist();
    assert(!c.options.tun &&
           num(parse(readFile(data / "settings.json")).get(), "prefer_tun"));
    c.preferTun = false;
    c.jwt.clear();
    cout << "Recovery and subscription checks passed" << endl;
    c.custom.clear();
    json_object_object_add(c.settings.get(), "custom_hosts",
                           json_object_new_array());
    c.interval = 0;
    c.persist();
    assert(!c.pid);
    cout << "Controller checks passed" << endl;
  }
}
