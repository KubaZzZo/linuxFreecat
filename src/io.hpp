#pragma once
#include <algorithm>
#include <atomic>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <iostream>
#include <json-c/json.h>
#include <map>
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
  ofstream out(tmp, ios::binary);
  out << s;
  out.close();
  if (!out)
    throw Error("写入文件失败");
  fs::rename(tmp, path);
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
};
size_t receive(char *p, size_t a, size_t b, void *v) {
  auto &r = *static_cast<Response *>(v);
  if (r.data.size() + a * b > r.limit)
    return 0;
  r.data.append(p, a * b);
  if (r.stream && r.data.find('\n') != string::npos)
    return 0;
  return a * b;
}
size_t headers(char *p, size_t a, size_t b, void *v) {
  string h(p, a * b);
  if (!g_ascii_strncasecmp(h.c_str(), "profile-update-interval:", 24)) {
    int x = atoi(h.c_str() + 24);
    if (x > 0)
      static_cast<Response *>(v)->hours = min(x, 168);
  }
  return a * b;
}
int progress(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return quitting ? 1 : 0;
}
const string local = "http://127.0.0.1:9090";
struct TransportError : Error {
  CURLcode code;
  explicit TransportError(CURLcode c)
      : Error(string("网络错误 · ") + curl_easy_strerror(c)), code(c) {}
};
Response request(string url, string method = "GET", string body = "",
                 string header = "", bool asset = false, string ua = "FlClash",
                 int proxy = 0) {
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

  curl_easy_setopt(h, CURLOPT_USERAGENT, ua.c_str());
  if (proxy) {
    string address = "http://127.0.0.1:" + to_string(proxy);
    curl_easy_setopt(h, CURLOPT_PROXY, address.c_str());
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
  if (controller)
    curl_easy_setopt(h, CURLOPT_PROXY, "");
  if (asset) {
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
  }
  if (!body.empty())
    curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.c_str());
  curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, method.c_str());
  auto rc = curl_easy_perform(h);
  // Only retry idempotent reads interrupted before an HTTP response.
  if (method == "GET" && !controller && !quitting && r.data.empty() &&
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
    throw TransportError(rc);
  if (status < 200 || status >= 300)
    throw HttpError(status);
  r.status = status;
  return r;
}
