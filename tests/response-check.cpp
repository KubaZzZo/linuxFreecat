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
  const string encrypted = "8f8gqP4M8586dM9tebB410D8+D+lQwaEk9HG9+bc2MBpVJru+sLE9hmLaofG+DDWO6/Bw/LF9h+zXvPYYpOI4zSotmPXzJp2Ofxo42i/j+jnGH2qMO49u3qWRJ/JCovY";
  const string plain = "proxies: [{name: local, type: direct}]\nrules: [MATCH,DIRECT]\n";
  auto data = parse(R"({"subscribe_url":"https://subscription.invalid/profile"})");
  auto fetch = [&](string agent, string body) {
    return subscription::fetch(data.get(), agent, [&](string, string method, string payload,
                                                      string header, string ua) {
      assert(method == "GET" && payload.empty() && header.empty() && ua == agent);
      return Response{body};
    }).data;
  };
  assert(fetch(subscription::encryptedAgent, " " + encrypted + "\r\n") == plain);
  assert(fetch("FlClash", plain) == plain);
  for (const auto &bad : {plain, encrypted.substr(4), encrypted.substr(0, 120) + "AAAAAAAA",
                          string("!!!!"), string("<html>")}) {
    bool rejected = false;
    try { fetch(subscription::encryptedAgent, bad); } catch (const Error &) { rejected = true; }
    assert(rejected);
  }
  cout << "Encrypted and plain subscription checks passed" << endl;
  if (argc == 2 && string(argv[1]) == "--session") {
    try {
      Client client;
      string input((istreambuf_iterator<char>(cin)), istreambuf_iterator<char>());
      client.jwt = val(parse(input).get(), "jwt");
      if (client.jwt.empty() || client.ua != subscription::encryptedAgent) return 2;
      auto response = client.prefetchSubscription().get().body;
      cout << "Encrypted download decoded" << endl;
      runtimeYaml(subscriptionBody(response.data, response.limit), client.options, client.secret);
      cout << "Mihomo YAML conversion passed" << endl;
      return 0;
    } catch (const HttpError &e) {
      cerr << "HTTP " << e.status << endl;
    } catch (const TransportError &e) {
      cerr << "Transport error " << e.code << endl;
    } catch (const exception &) {
      cerr << "Subscription validation failed" << endl;
    }
    return 1;
  }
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
