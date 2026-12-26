#include "client.hpp"
#include <cassert>

static void exercise(const string &full) {
  auto content = [](Response r) { return subscriptionBody(r.data, r.limit); };
  auto rejected = [&](const string &body) {
    try { runtimeYaml(body, Options{}, "test-secret"); } catch (const Error &) { return true; }
    return false;
  };
  assert(content(Response{full}) == full);
  const string bom3 = string(1, '\xef') + string(1, '\xbb') + string(1, '\xbf');
  assert(content(Response{bom3 + "\r\n\t" + full, full.size() + 6}) == full);
  assert(content(Response{" \n" + bom3 + "\t" + full, full.size() + 6}) == full);
  for (const string &suffix : {string(" "), string("\t"), string("\r"), string("\n"), string("  \t\r\n")})
    assert(content(Response{full + suffix, full.size() + suffix.size()}) == full + suffix);
  for (const string &s : {string(), string(" \r\n\t"), string("<html></html>"), bom3 + " <!doctype html>",
       string("{\"error\":\"subscription expired\"}"), string("[]"), string("mixed-port: 7890"),
       string("\xff\xfe", 2), string("prefix", 1) + string(1, '\0')}) {
    if (s.find('<') != string::npos) {
      bool refuse = false;
      try { content(Response{s}); } catch (const Error &) { refuse = true; }
      assert(refuse);
    }
    assert(rejected(s));
  }
  assert(content(Response{full, full.size()}) == full);
  try { content(Response{full, full.size() - 1}); assert(false); } catch (const Error &) {}
  assert(content(Response{" \t" + full, full.size() + 2}) == full);
  for (const string prefix : {"proxies:\r\n  - {name: Local, type: direct}\r\n", "# header\r\n", "---\r\n"})
    content(Response{prefix + full});
  for (const string bad : {"<html>", " \r\n\t<html>"})
    assert(rejected(bad));
  cout << "Response handling passed: " << full.size() << " bytes" << endl;
}
int main(int argc, char **argv) {
  curl_global_init(CURL_GLOBAL_DEFAULT);
  if (argc > 1) exercise(readFile(argv[1]));
  if (argc > 2 && string(argv[2]) == "--http") {
    auto r = request(local + "/fixture", "GET", "", "X-Test: decode");
    assert(r.hours == 6 && r.data == readFile(argv[1]));
    runtimeYaml(r.data, Options{}, "fixture");
    cout << "Compressed HTML-labelled YAML passed" << endl;
  }
  for (const string &bad : {string("<html>"), string(" \r\n\t<html>")}) {
    bool refused = false;
    try { subscriptionBody(bad, 65536); } catch (const Error &) { refused = true; }
    assert(refused);
  }
  return 0;
}
