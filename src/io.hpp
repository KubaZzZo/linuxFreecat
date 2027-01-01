#pragma once
#include <algorithm>
#include <atomic>
#include <cstring>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <iostream>
#include <json-c/json.h>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <yaml.h>

using namespace std;
namespace fs = std::filesystem;
using J = json_object *;
using Json = shared_ptr<json_object>;
using Error = runtime_error;
atomic<bool> quitting = false;
Json own(J j) { return Json(j, json_object_put); }
Json parse(const string &s) {
  auto j = own(json_tokener_parse(s.c_str()));
  if (!j)
    throw Error("返回数据格式无效");
  return j;
}
J field(J j, const char *k) { return json_object_object_get(j, k); }
string str(J j) {
  auto p = json_object_get_string(j);
  return p ? p : "";
}
string val(J j, const char *k) { return str(field(j, k)); }
int64_t num(J j, const char *k) { return json_object_get_int64(field(j, k)); }
string object(initializer_list<pair<string, string>> fields) {
  auto j = own(json_object_new_object());
  for (auto &[k, v] : fields)
    json_object_object_add(j.get(), k.c_str(),
                           json_object_new_string(v.c_str()));
  return str(j.get());
}
string readFile(fs::path path) {
  ifstream in(path, ios::binary);
  return {istreambuf_iterator<char>(in), {}};
}
void save(fs::path path, const string &s) {
  auto tmp = path.string() + ".new";
  // Protect credentials from the first write, even with a permissive umask.
  int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_TRUNC, 0600);
  if (fd < 0) throw Error("写入文件失败");
  bool ok = fchmod(fd, 0600) == 0;
  for (size_t pos = 0; ok && pos < s.size();) {
    auto written = write(fd, s.data() + pos, s.size() - pos);
    if (written < 0 && errno == EINTR) continue;
    if (written <= 0) ok = false;
    else pos += written;
  }
  if (close(fd) || !ok || rename(tmp.c_str(), path.c_str())) {
    unlink(tmp.c_str());
    throw Error("写入文件失败");
  }
}
string command(vector<string> args) {
  vector<char *> argv;
  for (auto &s : args)
    argv.push_back(s.data());
  argv.push_back(nullptr);
  int code = 0;
  char *out = nullptr;
  bool ok = g_spawn_sync(
      nullptr, argv.data(), nullptr,
      GSpawnFlags(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr,
      nullptr, &out, nullptr, &code, nullptr);
  string result = out ? out : "";
  g_free(out);
  if (!ok || code)
    throw Error(args[0] + " 执行失败，请检查安装和权限");
  return result;
}
string findBin(const char *name) {
  auto p = g_find_program_in_path(name);
  string s = p ? p : "";
  g_free(p);
  return s;
}
string escape(const string &s) {
  auto p = curl_easy_escape(nullptr, s.c_str(), s.size());
  string t = p ? p : "";
  curl_free(p);
  return t;
}
string unescape(const string &s) {
  int length = 0;
  auto p = curl_easy_unescape(nullptr, s.c_str(), s.size(), &length);
  string t = p ? string(p, length) : "";
  curl_free(p);
  return t;
}
bool trusted(const string &url, bool base = false) {
  GUri *u = g_uri_parse(url.c_str(), G_URI_FLAGS_NONE, nullptr);
  if (!u)
    return false;
  auto host = g_uri_get_host(u);
  bool ok = host && *host && !g_hostname_is_ip_address(host) &&
            url.rfind("https://", 0) == 0 && !g_uri_get_userinfo(u) &&
            !g_uri_get_fragment(u) &&
            url.find_first_of("\\\r\n\t ") == string::npos;
  if (base)
    ok = ok && !g_uri_get_query(u) && string(g_uri_get_path(u)).size() <= 1;
  g_uri_unref(u);
  return ok;
}
struct HttpError : Error {
  long status;
  HttpError(long s) : Error("请求失败 · HTTP " + to_string(s)), status(s) {}
};
struct Response {
  string data;
  size_t limit = 8 << 20;
  int hours = 24;
  bool stream = false;
  long status = 0;
  size_t responseBytes = 0;
};
string subscriptionBody(const string &raw, size_t limit) {
  if (raw.size() > limit)
    throw Error("订阅响应超出大小限制");
  // Inspect decoded bytes only. The caller stores the untouched response.
  const string whitespace = " \t\r\n";
  auto start = raw.find_first_not_of(whitespace);
  if (start != string::npos && raw.compare(start, 3, "\xef\xbb\xbf") == 0)
    start = raw.find_first_not_of(whitespace, start + 3);
  if (start == string::npos) throw Error("订阅为空");
  if (raw[start] == '<')
    throw Error("订阅返回了网页，请联系服务商确认订阅地址");
  // Keep common block indentation, but ignore stray transport padding.
  auto line = raw.rfind('\n', start);
  size_t base = line == string::npos ? 0 : line + 1;
  if (base < start && raw.find_first_not_of(' ', base) == start) {
    for (auto i = raw.find('\n', start); i != string::npos; i = raw.find('\n', i + 1)) {
      auto next = raw.find_first_not_of(" \t", i + 1);
      if (next != string::npos && raw[next] != '\n' && raw[next] != '\r' &&
          next - i - 1 < start - base)
        return raw.substr(start);
    }
    return raw.substr(base);
  }
  return raw.substr(start);
}
size_t receive(char *p, size_t a, size_t b, void *v) {
  auto &r = *static_cast<Response *>(v);
  if (a * b > r.limit - r.responseBytes)
    return 0;
  r.data.append(p, a * b);
  r.responseBytes = r.data.size();
  if (r.stream && r.data.find('\n') != string::npos)
    return 0;
  return a * b;
}
size_t headers(char *p, size_t a, size_t b, void *v) {
  auto &r = *static_cast<Response *>(v);
  static const string key = "profile-update-interval:";
  const size_t n = a * b;
  string h(p, n);
  if (h.rfind("HTTP/", 0) == 0) {
    r.hours = 24;
    r.status = 0;
    auto code = h.find(' ');
    if (code != string::npos)
      r.status = atol(h.c_str() + code + 1);
    return n;
  }
  if (h.size() >= key.size() &&
      !g_ascii_strncasecmp(h.c_str(), key.c_str(), key.size())) {
    auto start = h.find_first_not_of(" \t", key.size());
    if (start != string::npos) {
      auto text = h.substr(start);
      char *end = nullptr;
      auto value = strtol(text.c_str(), &end, 10);
      if (end && end != text.c_str() && value > 0 &&
          value <= numeric_limits<int>::max())
        r.hours = min<int>(value, 168);
    }
  }
  return n;
}
int progress(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return quitting ? 1 : 0;
}
const string local = "http://127.0.0.1:9090";
// A blocked easy_perform may not call its progress hook for a second.
// Poll time-limited requests so they can stop at the shared deadline.
CURLcode performUntil(CURL *handle, const atomic<gint64> &deadline) {
  unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
  if (!multi || curl_multi_add_handle(multi.get(), handle) != CURLM_OK)
    return CURLE_FAILED_INIT;
  CURLcode result = CURLE_ABORTED_BY_CALLBACK;
  while (!quitting && g_get_monotonic_time() < deadline.load()) {
    int running = 0;
    if (curl_multi_perform(multi.get(), &running) != CURLM_OK) {
      result = CURLE_RECV_ERROR;
      break;
    }
    if (!running) {
      int pending = 0;
      auto msg = curl_multi_info_read(multi.get(), &pending);
      result = msg && msg->msg == CURLMSG_DONE ? msg->data.result : CURLE_RECV_ERROR;
      break;
    }
    if (curl_multi_poll(multi.get(), nullptr, 0, 25, nullptr) != CURLM_OK) {
      result = CURLE_RECV_ERROR;
      break;
    }
  }
  curl_multi_remove_handle(multi.get(), handle);
  return result;
}
struct TransportError : Error {
  CURLcode code;
  explicit TransportError(CURLcode c)
      : Error(string("网络错误 · ") + curl_easy_strerror(c)), code(c) {}
};
Response request(string url, string method = "GET", string body = "",
                 string header = "", bool asset = false, string ua = "FlClash",
                 int proxy = 0, bool ipv4Http1 = false,
                 const atomic<gint64> *deadline = nullptr, const string &proxyAuth = {}) {
  bool controller = url.rfind(local + "/", 0) == 0;
  if (!controller && !trusted(url))
    throw Error("仅支持 HTTPS 域名");
  if (ua.empty() || ua.find_first_of("\r\n") != string::npos)
    throw Error("User-Agent 无效");
  if (header.find_first_of("\r\n") != string::npos)
    throw Error("认证信息无效");
  unique_ptr<CURL, decltype(&curl_easy_cleanup)> c(curl_easy_init(),
                                                   curl_easy_cleanup);
  auto h = c.get();
  if (!h)
    throw Error("网络初始化失败");
  Response r;
  r.stream = url == local + "/traffic";
  if (asset)
    r.limit = 128 << 20;
  curl_slist *l = nullptr;
  if (!header.empty())
    l = curl_slist_append(l, header.c_str());
  if (!body.empty())
    l = curl_slist_append(l, "Content-Type: application/json");
  curl_easy_setopt(h, CURLOPT_HTTPHEADER, l);
  curl_easy_setopt(h, CURLOPT_URL, url.c_str());
  if (ipv4Http1) {
    curl_easy_setopt(h, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(h, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
  }
  curl_easy_setopt(h, CURLOPT_USERAGENT, ua.c_str());
  if (proxy) {
    string address = "http://127.0.0.1:" + to_string(proxy);
    curl_easy_setopt(h, CURLOPT_PROXY, address.c_str());
    if (!proxyAuth.empty())
      curl_easy_setopt(h, CURLOPT_PROXYUSERPWD, proxyAuth.c_str());
    curl_easy_setopt(h, CURLOPT_NOPROXY, "");
  }
  curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 8L);
  curl_easy_setopt(h, CURLOPT_TIMEOUT, asset ? 180L : r.stream ? 3L : 15L);
  curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, receive);
  curl_easy_setopt(h, CURLOPT_WRITEDATA, &r);
  curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, headers);
  curl_easy_setopt(h, CURLOPT_HEADERDATA, &r);
  curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, progress);
  if (controller) {
    curl_easy_setopt(h, CURLOPT_PROXY, "");
    curl_easy_setopt(h, CURLOPT_NOPROXY, "*");
  }
  if (asset && deadline) {
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 8L);
  }
  if (asset) {
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
  }
  // Decode HTTP content coding once, without replacing the auth headers.
  if (!asset)
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
  if (!body.empty())
    curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.c_str());
  curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, method.c_str());
  auto rc = deadline ? performUntil(h, *deadline) : curl_easy_perform(h);
  // Only retry idempotent reads interrupted before an HTTP response.
  if (method == "GET" && !controller && !deadline && !quitting && r.data.empty() &&
      rc == CURLE_SSL_CONNECT_ERROR) {
    this_thread::sleep_for(300ms);
    curl_easy_setopt(h, CURLOPT_FRESH_CONNECT, 1L);
    rc = curl_easy_perform(h);
  }
  long status = 0;
  curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(l);
  if (rc && !(r.stream && rc == CURLE_WRITE_ERROR &&
              r.data.find('\n') != string::npos))
    {
      if (rc == CURLE_WRITE_ERROR)
        throw Error("响应超出大小限制");
      throw TransportError(rc);
    }
  if (status < 200 || status >= 300)
    throw HttpError(status);
  r.status = status;
  return r;
}
