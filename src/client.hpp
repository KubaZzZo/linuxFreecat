#pragma once
#include "profile.hpp"
#include "updates.hpp"
#include <arpa/inet.h>

struct Group {
  string current;
  vector<string> names;
  bool selectable = false;
};
struct Client {
  fs::path cfg = fs::path(g_get_user_config_dir()) / "freecat-linux",
           data = fs::path(g_get_user_data_dir()) / "freecat-linux";
  fs::path raw = data / "raw_sub.yaml", run = data / "runtime_config.yaml";
  string email, jwt, password, host, secret, plan = "尚未同步套餐", binary;
  map<string, string> protocols;
  double usedBytes = 0, totalBytes = 0;
  time_t expires = 0, lastRefresh = 0;
  bool hasPlan = false;
  double fraction = 0;
  time_t due = 0;
  Options options;
  pid_t pid = 0;
  Desktop desktop;
  map<string, Group> groups;
  map<string, int> delays;
  Json settings;
  shared_future<string> bootstrap;
  string cos, ua, baseline;
  vector<string> custom;
  int interval = 0;
  void persist() {
    J j = settings.get();
    json_object_object_add(j, "mode",
                           json_object_new_string(options.mode.c_str()));
    json_object_object_add(j, "port", json_object_new_int(options.port));
    json_object_object_add(j, "lan", json_object_new_boolean(options.lan));
    json_object_object_add(j, "component_update_days",
                           json_object_new_int(interval));
    save(cfg / "settings.json",
         string(json_object_to_json_string_ext(
             j, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_NOSLASHESCAPE)) +
             "\n");
  }
  int lockfd = -1;
  Client() {
    for (auto d : {cfg, data}) {
      fs::create_directories(d);
      chmod(d.c_str(), 0700);
    }
    lockfd = open((cfg / "instance.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC,
                  0600);
    if (lockfd < 0 || flock(lockfd, LOCK_EX | LOCK_NB))
      throw Error("自由猫已在运行或目录不可写");
    unsigned char bytes[32];
    if (getrandom(bytes, 32, 0) != 32)
      throw Error("无法初始化随机密钥");
    for (auto c : bytes) {
      char b[3];
      snprintf(b, sizeof b, "%02x", c);
      secret += b;
    }
    if (fs::exists(cfg / "auth.json")) {
      auto j = parse(readFile(cfg / "auth.json"));
      jwt = val(j.get(), "jwt");
      email = val(j.get(), "email");
    }
    settings = fs::exists(cfg / "settings.json")
                   ? parse(readFile(cfg / "settings.json"))
                   : parse("{}");
    J j = settings.get();
    if (!json_object_is_type(j, json_type_object))
      throw Error("settings.json 必须是对象");
    auto setting = [&](const char *k, const char *f) {
      if (!field(j, k))
        json_object_object_add(j, k, json_object_new_string(f));
      return val(j, k);
    };
    cos = setting("cos_config_url",
                  "https://flmain-1326556767.cos.ap-guangzhou.myqcloud.com/"
                  "ConFigOss.json");
    ua = setting("subscribe_user_agent", "FlClash");
    baseline = setting("protocol_baseline", "3.1.0");
    if (!field(j, "custom_hosts"))
      json_object_object_add(j, "custom_hosts", json_object_new_array());
    auto hosts = field(j, "custom_hosts");
    if (!json_object_is_type(hosts, json_type_array))
      throw Error("custom_hosts 必须是数组");
    for (size_t i = 0; i < json_object_array_length(hosts); ++i) {
      auto h = str(json_object_array_get_idx(hosts, i));
      if (!trusted(h, true))
        throw Error("custom_hosts 需要 HTTPS 域名");
      custom.push_back(h);
    }
    if (field(j, "port"))
      options.port = num(j, "port");
    if (field(j, "mode"))
      options.mode = val(j, "mode");
    options.lan = num(j, "lan");
    interval = clamp<int64_t>(num(j, "component_update_days"), 0, 365);
    persist();
  }
  ~Client() {
    try {
      stop();
    } catch (...) {
    }
    if (lockfd >= 0)
      close(lockfd);
  }
  static string loadCos(string url) {
    if (!trusted(url))
      throw Error("COS 地址无效");
    auto encoded = request(url).data;
    gsize n = 0;
    auto decoded = g_base64_decode(encoded.c_str(), &n);
    if (!decoded)
      throw Error("COS 响应无效");
    string text((char *)decoded, n);
    g_free(decoded);
    return text;
  }
  static string notice(const string &body, const string &base) {
    auto j = parse(body);
    string ver = val(j.get(), "version");
    if (ver.empty() || ver == base)
      return {};
    string msg = "上游版本变化 · " + ver + "\n" + val(j.get(), "body") + "\n" +
                 val(j.get(), "download_url");
    return g_utf8_validate(msg.c_str(), msg.size(), nullptr) ? msg : "";
  }
  future<string> monitor() {
    bootstrap = async(launch::async, loadCos, cos).share();
    return async(launch::async, [f = bootstrap, b = baseline]() -> string {
      try {
        auto j = parse(f.get());
        auto url = val(j.get(), "UpdateUrl");
        if (trusted(url) && !quitting)
          return notice(request(url).data, b);
      } catch (...) {
      }
      return {};
    });
  }
  bool probe(vector<string> hosts) {
    for (auto h : hosts) {
      if (quitting)
        break;
      if (!trusted(h, true))
        continue;
      if (h.back() == '/')
        h.pop_back();
      try {
        auto probe = parse(request(h + "/api/v1/guest/comm/config").data);
        if (json_object_is_type(field(probe.get(), "data"), json_type_object)) {
          host = h;
          return true;
        }
      } catch (HttpError &e) {
        if (e.status == 567 || e.status == 403)
          throw;
      } catch (Error &) {
      }
    }
    return false;
  }
  void discover() {
    auto first = move(bootstrap);
    if (probe(custom))
      return;
    auto j = parse(first.valid() ? first.get() : loadCos(cos));
    auto hosts = field(j.get(), "hosts");
    if (!json_object_is_type(hosts, json_type_array))
      throw Error("网关列表无效");
    vector<string> list;
    for (size_t i = 0; i < json_object_array_length(hosts); i++)
      list.push_back(str(json_object_array_get_idx(hosts, i)));
    if (!probe(list))
      throw Error("未找到可用网关");
  }
  void login(string user, string pass) {
    if (host.empty())
      discover();
    auto j = parse(request(host + "/api/v1/passport/auth/login", "POST",
                           object({{"email", user}, {"password", pass}}))
                       .data);
    string token = val(field(j.get(), "data"), "auth_data");
    if (token.empty())
      throw Error("登录失败，请检查邮箱和密码");
    save(cfg / "auth.json", object({{"email", user}, {"jwt", token}}));
    email = user;
    jwt = token;
    password = pass;
  }
  void prepare() {
    binary = fs::exists(data / "managed.sha256") ? "" : findBin("mihomo");
    if (binary.empty()) {
      binary = (data / "mihomo").string();
      if (!fs::exists(binary)) {
#ifdef __aarch64__
        string arch = "arm64", hash = "c905e5b269be631c0b0335ea23e26693d168f01f"
                                      "fc6bedcd818f6e7fa86fcf94";
#elif defined(__x86_64__)
        string arch = "amd64-v1", hash = "9380a643f794c115f4ac25ee6a78267e88992"
                                         "290222dea2b3e3523ae5e622ccb";
#else
#error Unsupported architecture
#endif
        auto gz = request("https://github.com/MetaCubeX/mihomo/releases/"
                          "download/v1.19.35/mihomo-linux-" +
                              arch + "-v1.19.35.gz",
                          "GET", "", "", true)
                      .data;
        auto digest = g_compute_checksum_for_data(
            G_CHECKSUM_SHA256, (guchar *)gz.data(), gz.size());
        bool verified = hash == digest;
        g_free(digest);
        if (!verified)
          throw Error("内核校验失败");
        auto file = data / "mihomo.download.gz";
        save(file, gz);
        command({"gzip", "-df", file.string()});
        fs::permissions(data / "mihomo.download", fs::perms::owner_all);
        fs::rename(data / "mihomo.download", binary);
      }
    }
    for (auto &[name, file] : geoNames) {
      auto dest = data / file;
      if (fs::exists(dest) && fs::file_size(dest) > 1024)
        continue;
      auto sum = digest(
          download(geoUrl + name + ".sha256sum", pid ? options.port : 0));
      verified(dest, download(geoUrl + name, pid ? options.port : 0), sum);
    }
  }
  Json api(string path, string method = "GET", string body = "") {
    if (!pid)
      throw Error("请先启动内核");
    auto s =
        request(local + path, method, body, "Authorization: Bearer " + secret)
            .data;
    return parse(s.empty() ? "{}" : s);
  }
  void apply(Options next, string source = "") {
    bool update = !source.empty();
    if (!update)
      source = readFile(raw);
    auto yaml = runtimeYaml(source, next, secret);
    lock_guard<mutex> guard(componentFiles);
    prepare();
    if (next.tun &&
        command({"getcap", binary}).find("cap_net_admin") == string::npos)
      throw Error("TUN 需要 cap_net_admin，请参考安装说明");
    auto tmp = data / "candidate.yaml";
    save(tmp, yaml);
    try {
      command({binary, "-t", "-d", data, "-f", tmp});
    } catch (...) {
      fs::remove(tmp);
      throw;
    }
    auto before = readFile(run);
    fs::rename(tmp, run);
    try {
      if (pid)
        api("/configs?force=true", "PUT", object({{"path", run.string()}}));
    } catch (...) {
      save(run, before);
      throw;
    }
    if (update)
      save(raw, source);
    options = next;
    persist();
    if (desktop.active)
      desktop.set(next.port);
  }
  void refresh() {
    due = time(nullptr) + 900;
    if (host.empty())
      discover();
    auto get = [&] {
      return parse(request(host + "/api/v1/user/getSubscribe", "GET", "",
                           "Authorization: " + jwt)
                       .data);
    };
    Json j;
    try {
      j = get();
    } catch (HttpError &e) {
      if (e.status != 401 || password.empty())
        throw;
      login(email, password);
      j = get();
    }
    auto d = field(j.get(), "data");
    string url = val(d, "subscribe_url");
    if (url.empty())
      throw Error("账号暂无可用订阅");
    double total = num(d, "transfer_enable"),
           used = double(num(d, "u")) + num(d, "d"),
           left = max(0., total - used);
    fraction = total ? clamp(left / total, 0., 1.) : 0;
    time_t end = num(d, "expired_at");
    char date[64] = "不限时";
    tm t{};
    if (end && localtime_r(&end, &t))
      strftime(date, sizeof date, "%Y-%m-%d 到期", &t);
    char buf[256];
    snprintf(buf, sizeof buf,
             "剩余 %.2f GiB    已用 %.2f / %.2f GiB    ·    %s",
             left / 1073741824, used / 1073741824, total / 1073741824, date);
    plan = buf;
    usedBytes = used;
    totalBytes = total;
    expires = end;
    hasPlan = true;
    if (!trusted(url))
      throw Error("订阅需要 HTTPS 域名");
    auto r = request(url, "GET", "", "", false, ua);
    if (r.data.empty())
      throw Error("订阅为空");
    apply(options, r.data);
    lastRefresh = time(nullptr);
    due = time(nullptr) + r.hours * 3600;
    if (pid)
      list();
  }
  void list() {
    auto j = api("/proxies");
    auto all = field(j.get(), "proxies");
    if (!json_object_is_type(all, json_type_object))
      throw Error("节点列表无效");
    groups.clear();
    delays.clear();
    protocols.clear();
    json_object_object_foreach(all, k, v) {
      protocols[k] = val(v, "type");
      auto history = field(v, "history");
      if (json_object_is_type(history, json_type_array) &&
          json_object_array_length(history))
        delays[k] = num(json_object_array_get_idx(
                            history, json_object_array_length(history) - 1),
                        "delay");
      auto a = field(v, "all");
      if (!json_object_is_type(a, json_type_array))
        continue;
      Group &g = groups[k];
      g.current = val(v, "now");
      g.selectable = val(v, "type") == "Selector";
      for (size_t i = 0; i < json_object_array_length(a); i++)
        g.names.push_back(str(json_object_array_get_idx(a, i)));
    }
  }
  void select(string group, string node) {
    api("/proxies/" + escape(group), "PUT", object({{"name", node}}));
    groups.at(group).current = node;
  }
  void speed(string group, string node) {
    auto j =
        api((node.empty() ? "/group/" + escape(group)
                          : "/proxies/" + escape(node)) +
            "/delay?timeout=5000&url=http://cp.cloudflare.com/generate_204");
    if (node.empty()) {
      for (auto &name : groups.at(group).names)
        delays[name] = num(j.get(), name.c_str());
    } else
      delays[node] = num(j.get(), "delay");
  }
  bool exited() {
    if (!pid || waitpid(pid, nullptr, WNOHANG) != pid)
      return false;
    pid = 0;
    stop();
    return true;
  }
  void stop() {
    if (pid) {
      kill(pid, SIGTERM);
      for (int i = 0; i < 50; i++) {
        if (waitpid(pid, nullptr, WNOHANG) != 0) {
          pid = 0;
          break;
        }
        usleep(100000);
      }
      if (pid) {
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        pid = 0;
      }
    }
    groups.clear();
    delays.clear();
    if (desktop.active)
      desktop.set(0);
  }
  void start() {
    if (pid)
      return;
    apply(options);
    for (int port : {9090, options.port}) {
      int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      addr.sin_port = htons(port);
      int yes = 1;
      setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
      int failed = bind(fd, (sockaddr *)&addr, sizeof addr);
      close(fd);
      if (failed)
        throw Error("端口被占用 · " + to_string(port));
    }
    auto parent = getpid();
    pid = fork();
    if (!pid) {
      prctl(PR_SET_PDEATHSIG, SIGTERM);
      if (getppid() != parent)
        _exit(1);
      int fd = open("/dev/null", O_WRONLY);
      dup2(fd, 1);
      dup2(fd, 2);
      execl(binary.c_str(), binary.c_str(), "-d", data.c_str(), "-f",
            run.c_str(), nullptr);
      _exit(127);
    }
    if (pid < 0) {
      pid = 0;
      throw Error("无法创建内核进程");
    }
    for (int i = 0; i < 60 && !quitting; i++) {
      usleep(200000);
      if (exited())
        break;
      try {
        api("/version");
        list();
        // The controller may bind before Mihomo has installed its proxies.
        if (groups.empty() ||
            num(api("/configs").get(), "mixed-port") != options.port)
          continue;
        return;
      } catch (Error &) {
      }
    }
    stop();
    throw Error("内核启动失败，请检查配置和权限");
  }
  void logout() {
    stop();
    for (auto f : {raw, run, cfg / "auth.json"})
      fs::remove(f);
    jwt.clear();
    password.clear();
    email.clear();
    due = 0;
    fraction = 0;
    hasPlan = false;
    lastRefresh = 0;
    plan = "尚未同步套餐";
  }
};
