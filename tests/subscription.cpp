// Run in an isolated WSL home. FREECAT_TEST_SUBSCRIPTION selects the captured
// plain YAML; FREECAT_TEST_CORE specifies a local Mihomo executable. No account
// is contacted and no upstream URL is stored in this fixture.
#include "client.hpp"
#include <cassert>
#include <cstdlib>

[[noreturn]] void fail(const string &reason) { throw Error(reason); }

void check(bool passed, const string &reason) {
  if (!passed)
    fail(reason);
}

void finish(const string &reason) {
  cerr << "Subscription regression FAILED: " << reason << endl;
  exit(1);
}

void checkResponse(const string &full) {
  auto content = [](Response r) { return subscriptionBody(r.data, r.limit); };
  check(content(Response{full}) == full, "plain captured YAML changed");
  const string bom = "\xef\xbb\xbf";
  check(subscriptionBody(bom + full, full.size() + bom.size()) == full,
        "BOM/whitespace YAML not normalized");
  check(subscriptionBody(" \n" + bom + full, full.size() + bom.size() + 2) == full,
        "leading whitespace before BOM not normalized");
  for (const string &bad : {string(), string(" \r\n\t")}) {
    bool rejected = false;
    try { content(Response{bad}); } catch (const Error &) { rejected = true; }
    check(rejected, "empty response accepted");
  }
  for (const string &bad : {string("<html></html>"), bom + " <!doctype html>",
       string("{\"error\":\"subscription expired\"}"), string("[]"), string("mixed-port: 7890"),
       string("\xff\xfe", 2), string("prefix", 1) + string(1, '\0')}) {
    bool rejected = false;
    try { runtimeYaml(content(Response{bad}), Options{}, "abc"); } catch (const Error &) { rejected = true; }
    check(rejected, "malformed subscription accepted");
  }
  check(content(Response{full}) == full, "exact full body changed");
  for (const auto &suffix : {string(" "), string("\t"), string("\r"), string("\n"), string("  \t\r\n")})
    check(subscriptionBody(full + suffix, full.size() + suffix.size()) == full + suffix, "subscription body bytes trimmed");
  check(subscriptionBody(" \t" + full, full.size() + 2) == full, "leading transport framing not removed");
  for (const string prefix : {"# header\r\n", "---\r\n", "%YAML 1.1\r\n---\r\n"})
    runtimeYaml(content(Response{prefix + full}), Options{}, "abc");
}

void checkYaml() {
  map<string, string> cases = {
    {"scalar root", "just a title"},
    {"sequence root", "- name: local\n  type: direct\n"},
    {"missing proxy fields", "proxies: [{name: one}]\nrules: [MATCH,DIRECT]\n"},
    {"null proxy", "proxies: [null]\nrules: [MATCH,DIRECT]\n"},
    {"null rules", "proxies: [{name: one,type: direct}]\nrules: [null]\n"},
    {"null group", "proxies: [{name: one,type: direct}]\nproxy-groups: [null]\n"},
    {"rules not sequence", "proxies: [{name: one,type: direct}]\nrules: MATCH,DIRECT\n"},
    {"missing kind", "proxies: [{name: one}]\nrules: [MATCH,DIRECT]\n"},
    {"null sniffer", "sniffer: null\nproxies: [{name: one,type: direct}]\n"},
    {"duplicate keys", "proxies: [{name: one,type: direct}]\r\nproxies: []\r\n"},
    {"unsafe listener", "proxies: [{name: one,type: direct}]\ndns: {listen: '0.0.0.0:53'}\n"},
    {"control value", "proxies: [{name: one,type: direct,remark: 'a\x01b'}]\n"},
  };

  size_t count = 0;
  for (auto &[name, s] : cases) {
    ++count;
    bool rejected = false;
    try { runtimeYaml(s, Options{}, "abc"); }
    catch (const Error &) { rejected = true; }
    if (!rejected) finish(name);
  }
  cout << "YAML validation cases: " << cases.size() << " passed" << endl;
}

struct InstanceLock { int fd; };
InstanceLock holdLock(const fs::path &dir) {
  auto fd = open((dir / "freecat-linux/instance.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB)) throw Error("test lock unavailable");
  return {fd};
}

void responseRefresh(Client &c, const string &content, long status = 200) {
  c.send = [](string url, string method, string, string, string) -> Response {
    check(method == "GET" && url == "https://provider.invalid/api/v1/user/getSubscribe", "unexpected account request");
    return Response{R"({"data":{"subscribe_url":"https://subscription.invalid/profile","u":1,"d":2,"transfer_enable":10}})"};
  };
  auto account = c.send;
  c.send = [status, content, account](string url, string, string, string, string ua) -> Response {
    if (url.rfind("https://provider.invalid/", 0) == 0) return account(url, "GET", "", "", ua);
    check(url == "https://subscription.invalid/profile" && ua == "FreeCatOfficialUA", "wrong subscription URL/UA");
    if (status < 200 || status >= 300) throw HttpError(status);
    return Response{content};
  };
}

int main(int argc, char **) {
  try {
    umask(0077);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const string captured = [] {
      auto *p = getenv("FREECAT_TEST_SUBSCRIPTION");
      if (!p) throw Error("FREECAT_TEST_SUBSCRIPTION missing");
      return readFile(p);
    }();
    auto *core = getenv("FREECAT_TEST_CORE");
    if (!core || !getenv("FREECAT_TEST_HOME") || fs::canonical(getenv("FREECAT_TEST_HOME")) != fs::canonical(g_get_user_data_dir()) || fs::canonical(g_get_user_config_dir()) != fs::canonical(g_get_user_data_dir()))
      throw Error("integration tests require isolated home and local core");
    cerr << "[regression] response and YAML" << endl;
    checkResponse(captured);
    checkYaml();
    cerr << "[regression] local configuration" << endl;
    auto home = fs::path(getenv("FREECAT_TEST_HOME"));
    auto dir = home / "freecat-linux";
    fs::create_directories(dir);
    auto clean = [&] { return !fs::exists(dir / "auth.json") && !fs::exists(dir / "settings.json"); };
    check(clean(), "test requires fresh directory");
    save(dir / "settings.json", R"({"subscribe_user_agent":"FreeCatOfficialUA","mode":"rule","port":18790,"custom_hosts":[],"unknown":42})");
    Client c;
    c.host = "https://provider.invalid";
    if (!fs::exists(dir / "mihomo"))
      fs::create_symlink(fs::canonical(core), dir / "mihomo");
    auto yaml = runtimeYaml(subscriptionBody(captured, captured.size()), c.options, c.secret);
    auto seed = captured + "# intentionally differs from the new response\n";
    c.apply(c.options, seed);
    Catalog expected;
    runtimeYaml(yaml, c.options, c.secret, {}, &expected);
    bool fixture = expected.groups.count("Test");
    auto verifySelection = [&] {
      c.verifyLoaded(c.options, expected);
      return !fixture || c.groups.at("Test").current == "DIRECT";
    };
    if (argc > 1) {
      c.start(true);
      if (fixture)
        c.select("Test", "DIRECT");
      c.stop();
    }
    auto selectedRun = readFile(c.run);
    auto selectedRaw = readFile(c.raw);
    check(selectedRun != selectedRaw, "fixture did not distinguish runtime from raw");
    save(c.run, "stale runtime configuration");
    responseRefresh(c, captured + "bad: [unterminated\n");
    auto oldRefresh = c.lastRefresh;
    auto failedAt = time(nullptr);
    try { c.refresh(); fail("invalid update was accepted"); } catch (const Client::InvalidProfile &) {}
    check(c.lastRefresh == oldRefresh && c.due >= failedAt + 900 &&
          c.due <= time(nullptr) + 900 && !c.pid, "invalid update changed refresh state");
    check(readFile(c.raw) == selectedRaw && readFile(c.run) == "stale runtime configuration", "invalid update overwrote configuration");
    for (int code : {302, 403, 429, 500, 503, 567}) {
      responseRefresh(c, captured, code);
      bool httpError = false;
      try { c.refresh(); }
      catch (const HttpError &e) { httpError = e.status == code; }
      catch (const Error &e) {
        httpError = (code == 567 || code == 403) && string(e.what()).find(to_string(code)) != string::npos;
      }
      check(httpError, "HTTP status was not propagated");
      check(readFile(c.raw) == selectedRaw, "HTTP failure changed raw");
    }
    responseRefresh(c, captured);
    c.refresh();
    check(readFile(c.raw) == captured, "raw response was rewritten");
    c.start(true);
    auto readConfig = [&] { return c.api("/configs"); };
    auto active = readConfig();
    check(num(active.get(), "mixed-port") == c.options.port, "core loaded wrong port");
    check(readFile(c.run) == yaml, "generated runtime differs from reported YAML");
    check(c.groups.size() > 1 && c.protocols.size() > 1, "real node/group catalog not loaded");
    check(verifySelection(), "selection on starting core not restored");
    const auto catalog = c.protocols.size();
    save(c.raw, "stale raw subscription");
    c.refresh();
    check(c.pid && readFile(c.raw) == captured && readFile(c.run) == yaml, "running self-update corrupted stored files");
    check(verifySelection(), "running self-update did not retain active nodes");
    check(val(parse(request(local + "/configs", "GET", "", "Authorization: Bearer " + c.secret).data).get(), "mode") == "rule",
          "running self-update did not retain the active mode");
    c.stop();
    c.startSession();
    auto fresh = readConfig();
    check(c.pid && num(fresh.get(), "mixed-port") == c.options.port, "restored session not running");
    check(readFile(c.run) == yaml && readFile(c.raw) == captured, "session restore changed captured YAML");
    if (fixture)
      check(verifySelection(), "selected node was not restored after reload");
    auto probe = [&] {
      return request(local + "/configs", "GET", "", "Authorization: Bearer " + c.secret).data;
    };
    auto control = own(json_tokener_parse(probe().c_str()));
    check(control && num(control.get(), "mixed-port") == c.options.port && val(control.get(), "mode") == "rule", "independent controller identity mismatch");
    c.stop();
    // If refresh fails while an old valid non-TUN session is running, keep the
    // old core/raw/runtime intact; report the new error without staling due.
    c.start(true);
    auto prior = readFile(c.run);
    responseRefresh(c, captured + "invalid: [\n");
    oldRefresh = c.lastRefresh = time(nullptr) - 86400;
    failedAt = time(nullptr);
    try { c.refresh(); fail("invalid update bypassed running core"); } catch (const Client::InvalidProfile &) {}
    check(c.pid && c.lastRefresh == oldRefresh && c.due >= failedAt + 900 &&
          c.due <= time(nullptr) + 900 && readFile(c.raw) == captured &&
          readFile(c.run) == prior, "invalid running update corrupted session");
    c.stop();
    check(readFile(c.raw) == captured && readFile(c.run) == prior, "stopping rewritten state");
    save(c.run, "old runtime missing from the core cache");
    c.startSession();
    check(c.pid && readFile(c.raw) == captured && readFile(c.run) == prior, "cached session copy not restored from verified profile");
    c.stop();
    cout << "Captured subscription: " << captured.size() << " bytes; " << catalog << " proxies/groups; own session intact" << endl;
  } catch (const std::exception &e) {
    finish(e.what());
  }
  curl_global_cleanup();
  cout << "Subscription regression passed" << endl;
}
