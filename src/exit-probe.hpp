#pragma once
#include "bootstrap.hpp"

// Probe a snapshot of one custom exit. Never change the running core's rules.
namespace exitProbe {
inline string address(const string &value) {
  if (value.find('\0') != string::npos) return {};
  auto addr = g_inet_address_new_from_string(value.c_str());
  if (!addr) return {};
  auto canonical = g_inet_address_to_string(addr);
  string ip(canonical);
  g_free(canonical);
  g_object_unref(addr);
  return ip;
}
inline string trace(const string &body) {
  istringstream in(body);
  string line;
  while (getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("ip=", 0) == 0) return address(line.substr(3));
  }
  return {};
}
// whoami.cloudflare. TXT CH asks the recursive resolver for its peer address.
// A subnet reported by a third-party authoritative DNS server can't do that.
inline const string question = string("\006whoami\012cloudflare\0\0\020\0\003", 23);
inline string dnsUrl() {
  string query(12, '\0');
  query[2] = query[5] = 1;
  query += question;
  auto encoded = g_base64_encode(reinterpret_cast<const guchar *>(query.data()), query.size());
  string param(encoded);
  g_free(encoded);
  replace(param.begin(), param.end(), '+', '-');
  replace(param.begin(), param.end(), '/', '_');
  while (!param.empty() && param.back() == '=') param.pop_back();
  return "https://cloudflare-dns.com/dns-query?dns=" + param;
}
inline string dnsAddress(const string &wire) {
  auto word = [&](size_t pos) { return (int((unsigned char)wire[pos]) << 8) | (unsigned char)wire[pos+1]; };
  if (wire.size() < 12 + question.size() || word(0) || (word(2) & 0xfa0f) != 0x8000 ||
      word(4) != 1 || word(6) != 1 || wire.compare(12, question.size(), question)) return {};
  size_t pos = 12 + question.size();
  if (!wire.compare(pos, 2, "\xc0\x0c", 2)) pos += 2;
  else if (!wire.compare(pos, question.size()-4, question, 0, question.size()-4)) pos += question.size()-4;
  else return {};
  if (wire.size() < pos + 11 || word(pos) != 16 || word(pos+2) != 3) return {};
  size_t size = word(pos+8);
  if (size < 2 || pos+10+size > wire.size() || size != 1u + (unsigned char)wire[pos+10]) return {};
  return address(wire.substr(pos+11, size-1));
}
inline string resolveHop(J all, string hop) {
  set<string> visited;
  while (!hop.empty()) {
    auto item = field(all, hop.c_str());
    if (!item || !visited.insert(hop).second || hop == "DIRECT" || hop == "REJECT")
      throw Error("前置线路不可用，请检查当前选线");
    if (!field(item, "all")) break;
    hop = val(item, "now");
    if (hop.empty()) throw Error("前置策略组没有选中节点");
  }
  return hop;
}
struct Result {
  string web, dns, webError, dnsError;
  bool complete() const { return !web.empty() && !dns.empty(); }
  bool same() const { return complete() && web == dns; }
  string summary() const {
    if (!complete()) return "检测未完成";
    return same() ? "网页与 DNS 出口一致" : "网页与 DNS 出口不同";
  }
};
inline Result measure(const fs::path &data, const string &binary, const string &yaml,
                      const Overrides::Proxy &proxy, J all) {
  if (val(field(all, proxy.name.c_str()), "type") != "Socks5")
    throw Error("当前内核未加载该 SOCKS5 节点");
  auto hop = resolveHop(all, proxy.dialer);
  auto uuid = g_uuid_string_random();
  string auth = string("probe:") + uuid;
  g_free(uuid);
  GeoHelper helper;
  int port = helper.start(data, binary, yaml, proxy.name, auth, hop);
  atomic<gint64> deadline{g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND};
  auto test = [&](bool dns, string &error) -> string {
    try {
      auto url = dns ? dnsUrl() : "https://www.cloudflare.com/cdn-cgi/trace";
      auto header = dns ? "Accept: application/dns-message" : "";
      auto fetch = [&] { return request(url, "GET", "", header, false, "FreeCat", port, false, &deadline, auth).data; };
      string body;
      try { body = fetch(); }
      catch (const TransportError &e) {
        if (e.code != CURLE_SSL_CONNECT_ERROR || quitting) throw;
        this_thread::sleep_for(300ms);
        body = fetch();
      }
      auto ip = dns ? dnsAddress(body) : trace(body);
      if (ip.empty()) error = "未返回有效 IP";
      return ip;
    } catch (const Error &e) { error = e.what(); return {}; }
  };
  Result result;
  auto web = async(launch::async, [&] { return test(false, result.webError); });
  result.dns = test(true, result.dnsError);
  result.web = web.get();
  return result;
}
} // namespace exitProbe
