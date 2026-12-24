#include "client.hpp"
#include <cassert>
int main(int argc, char **) {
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
          R"({"version":"3.2","body":"changed","download_url":"https://example.com"})",
          "3.1.0") == "上游版本变化 · 3.2\nchanged\nhttps://example.com");
  assert(sha("abc") ==
         "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  Options o;
  o.port = 18791;
  auto yaml = runtimeYaml(sample, o, "abc");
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
    save(
        data / "settings.json",
        R"({"custom_hosts":["https://test.example"],"subscribe_user_agent":"FreeCatTest","component_update_days":4,"unknown":42})");
    Client c;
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
    c.start();
    cout << str(c.api("/version").get()) << endl;
    c.select("Test", "DIRECT");
    c.list();
    assert(c.groups.at("Test").current == "DIRECT");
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
    c.custom.clear();
    json_object_object_add(c.settings.get(), "custom_hosts",
                           json_object_new_array());
    c.interval = 0;
    c.persist();
    assert(!c.pid);
    cout << "Controller checks passed" << endl;
  }
}
