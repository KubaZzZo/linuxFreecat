#include "client.hpp"
#include <cassert>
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
  umask(0077);
  curl_global_init(CURL_GLOBAL_DEFAULT);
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
  assert(Client::notice(R"({"version":"3.1.0"})", "3.1.0").empty());
  assert(
      Client::notice(
          R"({"version":"3.1.0","body":"common","platforms":{"linux":{"version":"4.0"}}})",
          "3.1.0") == "上游版本变化 · 4.0\ncommon\n");
  ResumeDetector resume;
  assert(!resume.sample(4000, 3000));
  assert(!resume.sample(6000, 5000));
  assert(resume.sample(15000, 5100));
  assert(!resume.sample(15100, 5200));
  {
    RouteWatch health;
    health.track("A", 3, 100);
    assert(health.next == 160 && !health.confirming);
    assert(!health.result(false, 160) && health.confirming && health.next == 170);
    health.track("A", 3, 164);
    assert(health.next == 170);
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
    assert(snapshotHosts(bundledEndpoints)->size() == 121);
    for (auto label : {"剩余", "到期", "网址", "提示"})
      assert(string(bundledEndpoints).find(label) == string::npos);
    assert(string(bundledEndpoints).find("password") == string::npos);
    Group g{"a", {"DIRECT", "unmatched", "a", "b", "c", "d"}, true};
    map<string, string> hosts{{"a","one"}, {"b","one"}, {"c","two"}, {"d","two"}};
    Client::Measurements result;
    auto healthy = [](const string &name, int) { return name == "a" ? 98 : 35; };
    assert(Client::bestRoute(g, hosts, healthy, result, false) == "a");
    assert(result.size() == 1);
    result.clear();
    assert(Client::bestRoute(g, hosts, healthy, result, true) == "c");
    assert(result.size() == 2 && result.count("a") && result.count("c"));
    result.clear();
    auto fallback = [](const string &n, int wave) { return wave && n == "d" ? 64 : 0; };
    assert(Client::bestRoute(g, hosts, fallback, result, false) == "d");
    assert(result.size() == 4 && result.at("d") == 64);
    for (auto candidates : {hosts, map<string, string>{}}) {
      result.clear();
      try {
        Client::bestRoute(g, candidates, [](const string &, int) { return 0; }, result, false);
        assert(false);
      } catch (const Error &) {}
      assert(g.current == "a" && !result.count("DIRECT") && !result.count("unmatched"));
    }
  }
  auto delays = Client::probeDelay("", "A/B", {}, [&](string path) {
    assert(path.find("A%2FB") != string::npos);
    if (++attempts == 1)
      throw HttpError(504);
    assert(path.find("gstatic") != string::npos);
    return parse(R"({"delay":89})");
  });
  assert(attempts == 2 && delays.at("A/B") == 89);
  auto timeout = Client::probeDelay(
      "", "node", {}, [](string) -> Json { throw HttpError(504); });
  assert(timeout.at("node") == 0);
  auto partial = Client::probeDelay(
      "group", "", {"a", "b"}, [](string) { return parse(R"({"b":126})"); });
  attempts = 0;
  auto recovered = Client::probeDelay("group", "", {"a", "b"}, [&](string) {
    return parse(++attempts == 1 ? R"({"a":45})" : R"({"a":0,"b":80})");
  });
  assert(attempts == 2 && recovered.at("a") == 45 && recovered.at("b") == 80);
  attempts = 0;
  auto complete = Client::probeDelay("group", "", {"a"}, [&](string) {
    ++attempts;
    return parse(R"({"a":45})");
  });
  assert(attempts == 1 && complete.at("a") == 45);
  assert(partial.at("a") == 0 && partial.at("b") == 126);
  try {
    Client::probeDelay("", "node", {},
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
  assert(tunYaml.find("dns-hijack: ['any:53']") != string::npos);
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
    if (argc == 3 && string(argv[1]) == "--local-route") {
      Client c;
      Options localOptions;
      localOptions.port = stoi(argv[2]);
      c.apply(localOptions, readFile(dir / "fixture.yaml"));
      c.start(true);
      c.select("Route", "本地 🐈 #1");
      c.list();
      assert(c.groups.at("Route").current == "本地 🐈 #1");
      cout << "READY" << endl;
      string line;
      getline(cin, line);
      c.stop();
      return line == "done" ? 0 : 1;
    }
    save(
        data / "settings.json",
        R"({"custom_hosts":["https://test.example"],"subscribe_user_agent":"FreeCatTest","component_update_days":4,"unknown":42})");
    Client c;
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
    c.apply(o, sample);
    auto saved = parse(readFile(data / "settings.json"));
    assert(num(saved.get(), "unknown") == 42 &&
           val(saved.get(), "subscribe_user_agent") == "FreeCatTest");
    c.startSession();
    auto tunConfig = c.api("/configs");
    assert(field(field(tunConfig.get(), "tun"), "enable") &&
           !num(field(tunConfig.get(), "tun"), "enable"));
    cout << str(c.api("/version").get()) << endl;
    c.select("Test", "DIRECT");
    c.list();
    assert(c.groups.at("Test").current == "DIRECT");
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
