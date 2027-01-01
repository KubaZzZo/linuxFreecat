#pragma once
#include "profile.hpp"
#include "updates.hpp"
#include <arpa/inet.h>
#include <sys/mman.h>
#include <sys/xattr.h>

// Use the rendered endpoints, including any host substitutions. Never import
// DNS, rules, providers, listeners or controller settings into the helper.
vector<string> bootstrapNodes(const string &yaml, map<string, string> *hosts = nullptr) {
  ProfileYaml doc(yaml);
  vector<string> names;
  doc.each(doc.fields(doc.root)["proxies"], [&](auto entry) {
    auto f = doc.fields(entry);
    auto name = doc.required(f["name"]), type = doc.required(f["type"]);
    if (!subscriptionNotice(name) && type != "direct" && type != "reject" &&
        type != "dns" && !doc.text(f["server"]).empty() && !f["dialer-proxy"]) {
      names.push_back(name);
      if (hosts) hosts->emplace(name, doc.text(f["server"]));
    }
  });
  return names;
}

string bootstrapYaml(const string &yaml, const string &name, int port, const string &auth,
                     const string &firstHop = {}) {
  ProfileYaml doc(yaml);
  auto proxies = doc.fields(doc.root)["proxies"];
  if (!proxies || proxies->type != YAML_SEQUENCE_NODE) throw Error("缺少可检测的节点");
  auto &items = proxies->data.sequence.items;
  int target = 0, via = 0;
  for (auto i = items.start; i != items.top; ++i) {
    auto f = doc.fields(doc.node(*i));
    auto key = doc.text(f["name"]);
    if (key == name) {
      if (bool(f["dialer-proxy"]) != !firstHop.empty()) throw Error("节点的前置代理已变化，请重新检测");
      target = *i;
    } else if (!firstHop.empty() && key == firstHop && !f["dialer-proxy"] &&
               !doc.text(f["server"]).empty() && !subscriptionNotice(key)) via = *i;
  }
  if (!target) throw Error("找不到临时节点");
  if (!firstHop.empty() && !via) throw Error("无法复现前置线路，请选择订阅中的单个可用节点");
  items.top = items.start;
  if (via) *items.top++ = via;
  *items.top++ = target;
  auto &pairs = doc.root->data.mapping.pairs;
  for (auto p = pairs.start; p != pairs.top; ++p)
    if (doc.text(doc.node(p->key)) == "proxies") { *pairs.start = *p; break; }
  pairs.top = pairs.start + 1;
  doc.root->data.mapping.style = YAML_BLOCK_MAPPING_STYLE;
  // Replace references, not scalar values: other fields may share an alias.
  auto rename = [&](int id, const char *key, const char *value) {
    auto fields = doc.node(id)->data.mapping.pairs;
    for (auto k = fields.start; k != fields.top; ++k)
      if (doc.text(doc.node(k->key)) == key)
        k->value = yaml_document_add_scalar(&doc.document, (yaml_char_t *)YAML_STR_TAG,
            (yaml_char_t *)value, -1, YAML_SINGLE_QUOTED_SCALAR_STYLE);
  };
  rename(target, "name", "GeoNode");
  if (via) {
    rename(via, "name", "ProbeHop");
    rename(target, "dialer-proxy", "ProbeHop");
  }
  doc.document.start_implicit = 1;
  return "port: " + to_string(port) + "\nbind-address: 127.0.0.1\nallow-lan: false\n"
         "authentication: ['" + auth + "']\nmode: rule\nrules: ['MATCH,GeoNode']\n" + doc.dump();
}

struct GeoHelper {
  fs::path dir;
  pid_t child = -1;
  ~GeoHelper() {
    if (child > 0) {
      kill(child, SIGKILL);
      while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
    }
    error_code ec;
    if (!dir.empty()) fs::remove_all(dir, ec);
  }
  int start(const fs::path &data, const string &binary, const string &yaml,
            const string &name, const string &auth, const string &firstHop = {}) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof addr;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) throw Error("无法创建临时端口");
    bool failed = bind(fd, (sockaddr *)&addr, len) || getsockname(fd, (sockaddr *)&addr, &len);
    close(fd);
    if (failed) throw Error("无法分配临时端口");
    int port = ntohs(addr.sin_port);
    auto pattern = (data / ".geo-XXXXXX").string();
    if (!mkdtemp(pattern.data())) throw Error("无法创建临时目录");
    dir = pattern;
    // File capabilities can clear PDEATHSIG on exec. Run a plain private
    // copy in that case, with no opportunity to gain privileges.
    string exe = binary;
    if (getxattr(binary.c_str(), "security.capability", nullptr, 0) >= 0 ||
        (errno != ENODATA && errno != ENOTSUP)) {
      exe = (dir / "mihomo").string();
      save(exe, readFile(binary));
      fs::permissions(exe, fs::perms::owner_all);
    }
    // Feed -f - from anonymous memory. A crash cannot leave YAML on disk.
    auto config = bootstrapYaml(yaml, name, port, auth, firstHop);
    int input = memfd_create("geo", MFD_CLOEXEC);
    if (input < 0 || write(input, config.data(), config.size()) != (ssize_t)config.size() ||
        lseek(input, 0, SEEK_SET) < 0) {
      if (input >= 0) close(input);
      throw Error("无法准备临时配置");
    }
    auto parent = getpid();
    child = fork();
    if (!child) {
      if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent) _exit(1);
      if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || dup2(input, STDIN_FILENO) < 0 ||
          fcntl(STDIN_FILENO, F_SETFD, 0) < 0) _exit(1);
      int sink = open("/dev/null", O_WRONLY);
      if (sink < 0 || dup2(sink, 1) < 0 || dup2(sink, 2) < 0) _exit(1);
      execl(exe.c_str(), exe.c_str(), "-d", dir.c_str(), "-f", "-", nullptr);
      _exit(127);
    }
    close(input);
    if (child < 0) throw Error("无法启动临时内核");
    for (int i = 0; i < 100 && !quitting; ++i) {
      usleep(20000);
      if (waitpid(child, nullptr, WNOHANG) == child) {
        child = -1;
        break;
      }
      fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
      if (fd < 0) break;
      bool ready = !connect(fd, (sockaddr *)&addr, len);
      close(fd);
      if (ready) return port;
    }
    throw Error("临时内核未就绪");
  }
};

struct GeoRoute {
  shared_ptr<const string> yaml;
  string node, host;
};
using GeoRoutes = vector<GeoRoute>;
void addGeoRoutes(GeoRoutes &routes, const string &yaml, size_t limit,
                  const map<string,string> *changed = nullptr) {
  map<string, string> hosts;
  auto names = bootstrapNodes(yaml, &hosts);
  names.erase(remove_if(names.begin(), names.end(), [&](const string &name) {
    if (changed && !changed->count(name)) return true;
    return any_of(routes.begin(), routes.end(), [&](const GeoRoute &r) {
      return r.node == name && r.host == hosts.at(name);
    });
  }), names.end());
  auto profile = make_shared<const string>(yaml);
  size_t count = min(limit, names.size());
  for (size_t i = 0; i < count; ++i) {
    auto &name = names[i * names.size() / count];
    routes.push_back({profile, name, hosts.at(name)});
  }
}

void bootstrapGeo(const fs::path &data, const string &binary, const string &yaml,
                  const set<string> &required, const function<void(GeoRoutes &)> &fallback) {
  if (all_of(required.begin(), required.end(), [&](const string &name) {
        return geoCached(data / geoNames.at(name));
      })) return;
  GeoRoutes routes;
  addGeoRoutes(routes, yaml, 5);
  fallback(routes);
  auto end = g_get_monotonic_time() + 180 * G_TIME_SPAN_SECOND;
  size_t count = routes.size();
  for (size_t i = 0; i <= count; ++i) {
    if (quitting) throw Error("已取消规则库下载");
    auto now = g_get_monotonic_time();
    // Reserve time for every remaining route including direct access.
    auto until = now + (end - now) / (gint64)(count + 1 - i);
    try {
      GeoHelper helper;
      int port = 0;
      string auth;
      if (i < count) {
        auto uuid = g_uuid_string_random();
        auth = string("geo:") + uuid;
        g_free(uuid);
        port = helper.start(data, binary, *routes[i].yaml, routes[i].node, auth);
      }
      auto started = g_get_monotonic_time();
      prepareGeo(data, required, [&](string url) {
        atomic<gint64> deadline{min<gint64>(until, g_get_monotonic_time() +
            (url.find(".sha256sum") != string::npos ? 12 : 90) * G_TIME_SPAN_SECOND)};
        auto fetch = [&] {
          return request(url, "GET", "", "", true, "FreeCat-Linux", port, false, &deadline, auth).data;
        };
        try {
          return fetch();
        } catch (const TransportError &e) {
          // The HTTP listener can accept CONNECT before Mihomo enables routing.
          if (!port || quitting || e.code != CURLE_SSL_CONNECT_ERROR ||
              g_get_monotonic_time() - started >= G_TIME_SPAN_SECOND) throw;
          this_thread::sleep_for(300ms);
          return fetch();
        }
      });
      return;
    } catch (const Error &e) {
      if (quitting) throw;
      if (i == count || g_get_monotonic_time() >= end)
        throw Error(string(e.what()) + "，请检查网络或离线导入规则库后重试");
    }
  }
}
