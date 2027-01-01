#pragma once
#include "profile.hpp"
#include "openai-rules.hpp"
#include "services.hpp"
#include "session.hpp"
#include "updates.hpp"
#include "bootstrap.hpp"
#include "quality.hpp"
#include "connections.hpp"
#include "endpoints.hpp"
#include "subscription.hpp"
#include <arpa/inet.h>
#include <linux/capability.h>

struct Group {
  string current;
  vector<string> names;
  bool selectable = false;
};
struct Client {
  fs::path cfg = fs::path(g_get_user_config_dir()) / "freecat-linux",
           data = fs::path(g_get_user_data_dir()) / "freecat-linux";
  fs::path raw = data / "raw_sub.yaml", run = data / "runtime_config.yaml";
  string email, jwt, password, host, secret, planName, binary;
  map<string, string> protocols;
  double usedBytes = 0, totalBytes = 0;
  time_t expires = 0, lastRefresh = 0;
  bool hasPlan = false, expiryKnown = false;
  double fraction = 0;
  time_t due = 0;
  Options options;
  // Saved intent survives a failed check. options.overrides describes only
  // the last accepted runtime, including during rollback and relay reloads.
  string overrideWarning;
  Overrides savedOverrides() const {
    return Overrides::read(field(settings.get(), "overrides"));
  }
  Catalog subscriptionCatalog() const {
    Catalog result;
    auto base = options;
    base.overrides.reset();
    if (fs::exists(raw)) runtimeYaml(readFile(raw), base, secret, {}, &result);
    return result;
  }
  enum class OverrideChange { Editor, Sync, Metadata };
  void configureOverrides(const Overrides &draft, OverrideChange change = OverrideChange::Editor) {
    if (change != OverrideChange::Metadata) {
      auto catalog = subscriptionCatalog();
      draft.validate(catalog.nodes, catalog.groups);
    }
    auto old = own(json_object_get(field(settings.get(), "overrides")));
    auto replace = [&](J value) {
      if (value) json_object_object_add(settings.get(), "overrides", json_object_get(value));
      else json_object_object_del(settings.get(), "overrides");
    };
    auto value = draft.empty() ? Json{} : draft.json();
    replace(value.get());
    try {
      if (change == OverrideChange::Metadata) {
        persist();
        return;
      }
      if (change == OverrideChange::Sync) applyOnce(options, {}, false, true);
      else if (fs::exists(raw)) apply(options);
      else {
        persist();
        overrideWarning.clear();
      }
    } catch (...) {
      replace(old.get());
      throw;
    }
    // Once committed, the recovery copy may still contain a removed password.
    error_code ec;
    fs::remove(run.string() + ".previous", ec);
  }
  void enableOpenAI(bool enabled, const string &target) {
    auto draft = savedOverrides();
    if (enabled) {
      if (none_of(draft.proxies.begin(), draft.proxies.end(), [&](const auto &p) { return p.name == target; }) ||
          target.find_first_of("#&=%") != string::npos) throw Error("请选择支持 DNS 出口的自定义节点");
      if (draft.sync.target != target && openaiRules::countManaged(draft))
        throw Error("切换节点请先点击立即更新");
      draft.sync.target = target;
      draft.sync.checked = 0;
    }
    draft.sync.enabled = enabled;
    configureOverrides(draft, OverrideChange::Metadata);
  }
  string applyOpenAI(const string &body, const string &target, time_t now) {
    auto feed = openaiRules::decode(body);
    auto draft = savedOverrides();
    bool changed = openaiRules::merge(draft, feed, target, now);
    configureOverrides(draft, changed ? OverrideChange::Sync : OverrideChange::Metadata);
    return string(changed ? "已更新" : "规则无变化") + " · 过滤 " + to_string(feed.skipped.size()) + " 条" +
           (feed.skipped.empty() ? string() : "\n未纳入同步 · " + feed.filtered());
  }
  string updateOpenAI(const string &target) {
    if (!pid || !relayGroup.empty() || !overrideWarning.empty() || !options.overrides)
      throw Error("请先启用自定义覆写并关闭临时转发");
    auto response = request(openaiRules::source, "GET", {}, {}, false, "FreeCat-Linux", options.port);
    if (response.status != 200 || quitting) throw Error("未获取完整的 OpenAI 域名清单");
    return applyOpenAI(response.data, target, time(nullptr));
  }
  bool externalSnapshot = false;
  fs::path verifiedPath = data / "verified-route.json";
  fs::path fallbackFile;
  bool resumedRoute = false;
  string routeScope(const string &body) const {
    if (body.empty()) return {};
    return sha(sha(email) + sha(body) + endpointVersion());
  }
  static string routeSource(const Options &route) {
    if (route.preferOriginal) return "original";
    return route.fallbackVersion.empty() ? "bundled" : route.fallbackVersion;
  }
  string routeSource() const { return routeSource(options); }
  void rememberRoute(const string &name) {
    if (!automatic() || !matched.count(name) || !memberIds.count(name)) return;
    try {
      auto now = time(nullptr);
      auto scope = routeScope(readFile(raw));
      if (scope.empty()) return;
      auto old = subscription::VerifiedRoute::load(verifiedPath);
      // A warm start must not postpone the next original-source trial.
      auto checked = resumedRoute && old.valid(scope, now) ? old.checked : now;
      subscription::VerifiedRoute{scope, memberIds.at(name), routeSource(), checked}.write(verifiedPath);
    } catch (const exception &) { selectionWarning = "已选线，但未能保存入口缓存"; }
  }
  Options fileFallback(Options next) const {
    if (!fs::is_regular_file(fallbackFile) || fs::file_size(fallbackFile) > (8 << 20))
      throw Error("备用 YAML 不可用或超过 8 MiB");
    auto bytes = readFile(fallbackFile);
    next.trojanHosts = snapshotHosts(bytes);
    next.fallbackVersion = sha(bytes);
    next.preferOriginal = false;
    return next;
  }
  void restoreVerifiedRoute() {
    if (!automatic()) return;
    auto previous = subscription::VerifiedRoute::load(verifiedPath);
    if (!previous.checked) return;
    try {
      auto bytes = readFile(raw);
      if (!previous.valid(routeScope(bytes), time(nullptr))) return;
      auto candidate = options;
      if (previous.source == "bundled") {
        if (!fallbackFile.empty()) return;
        candidate.preferOriginal = false;
      } else if (previous.source != "original") {
        if (fallbackFile.empty()) return;
        candidate = fileFallback(candidate);
        if (previous.source != candidate.fallbackVersion) return;
      }
      Catalog catalog;
      runtimeYaml(bytes, candidate, secret, {}, &catalog);
      for (auto &[name, endpoint] : catalog.endpoints) {
        if (catalog.matched.count(name) && sha(name + '\0' + endpoint) == previous.member) {
          options = move(candidate);
          resumedRoute = true;
          return;
        }
      }
    } catch (const exception &) {} // The ordinary startup path validates the profile.
  }
  map<string, string> matched;
  // Keep each mode and endpoint source's search progress across core restarts.
  map<pair<string, string>, size_t> routeAttempts;
  bool automatic() const { return !externalSnapshot && bool(options.trojanHosts); }
  static string endpointVersion() {
    static const string id = sha(bundledEndpoints);
    return id;
  }
  bool preferTun = false;
  bool autoConnect = false;
  bool closeOld = false;
  bool closeToTray = false;
  set<string> favorites;
  vector<string> recentNodes;
  static constexpr size_t recentLimit = 12;
  map<string, string> selections, memberIds;
  map<string, SwitchGuard> switchGuards;
  string selectionWarning;
  string relayGroup, preRelayNode;
  Autostart autostart;
  LogArchive logArchive{data};
  shared_ptr<CoreLog> coreLog = make_shared<CoreLog>();
  thread logReader;
  pid_t pid = 0;
  Desktop desktop;
  map<string, Group> groups;
  map<string, int> delays;
  map<string, string> latencyIds;
  map<string, string> providerByNode;
  map<string, gint64> measuredAt; // Ignore history through this Unix time in microseconds.
  map<string, gint64> blockedLatencyUntil;
  set<string> pendingBatch;
  RouteHistory quality;
  fs::path historyPath = data / "route-history-v1.txt";
  Json settings;
  shared_future<string> bootstrap;
  string cos, ua, baseline;
  vector<string> custom;
  function<Response(string, string, string, string, string)> send =
      [](string url, string method, string body, string header, string agent) {
        return request(url, method, body, header, false, agent);
      };
  string preferred, lastLoginFailure;
  int interval = 0;
  void persist() {
    J j = settings.get();
    auto network = json_object_new_object();
    for (auto &[key, setting] : options.net.values)
      json_object_object_add(network, key.c_str(), json_object_new_string(setting.c_str()));
    json_object_object_add(j, "network", network);
    json_object_object_add(j, "local_provider", json_object_new_string(options.provider.c_str()));
    auto saved = json_object_new_object();
    for (const auto &[group, member] : selections)
      json_object_object_add(saved, group.c_str(), json_object_new_string(member.c_str()));
    json_object_object_add(j, "selected_map", saved);
    json_object_object_add(j, "close_to_tray", json_object_new_boolean(closeToTray));
    auto saveIds = [&](const char *key, const auto &ids) {
      auto array = json_object_new_array();
      for (const auto &id : ids) json_object_array_add(array, json_object_new_string(id.c_str()));
      json_object_object_add(j, key, array);
    };
    saveIds("favorites", favorites);
    saveIds("recent_nodes", recentNodes);
    json_object_object_add(j, "close_old_connections", json_object_new_boolean(closeOld));
    if (!externalSnapshot)
      json_object_object_add(j, "trusted_endpoint_version",
          json_object_new_string(automatic() ? endpointVersion().c_str() : ""));
    json_object_object_add(j, "mode",
                           json_object_new_string(options.mode.c_str()));
    json_object_object_add(j, "port", json_object_new_int(options.port));
    json_object_object_add(j, "lan", json_object_new_boolean(options.lan));
    json_object_object_add(j, "prefer_tun", json_object_new_boolean(preferTun));
    json_object_object_add(j, "auto_connect",
                           json_object_new_boolean(autoConnect));
    json_object_object_add(j, "last_gateway",
                           json_object_new_string(preferred.c_str()));
    json_object_object_add(j, "component_update_days",
                           json_object_new_int(interval));
    save(cfg / "settings.json",
         string(json_object_to_json_string_ext(
             j, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_NOSLASHESCAPE)) +
             "\n");
  }
  int lockfd = -1;
  Client() {
    if (auto path = g_getenv("FREECAT_FALLBACK_YAML"); path && *path)
      fallbackFile = path;
    if (auto path = g_getenv("FREECAT_ENDPOINT_SNAPSHOT"); path && *path) {
      if (!fs::is_regular_file(path) || fs::file_size(path) > (8 << 20))
        throw Error("节点快照文件不可用或超过 8 MiB");
      options.trojanHosts = snapshotHosts(readFile(path));
      externalSnapshot = true;
    }
    for (auto d : {cfg, data}) {
      fs::create_directories(d);
      chmod(d.c_str(), 0700);
    }
    lockfd = open((cfg / "instance.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC,
                  0600);
    if (lockfd < 0 || flock(lockfd, LOCK_EX | LOCK_NB))
      throw Error("自由猫已在运行或目录不可写");
    recoverPair();
    quality.load(historyPath, time(nullptr));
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
    ua = setting("subscribe_user_agent", subscription::encryptedAgent);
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
    preferTun = num(j, "prefer_tun");
    autoConnect = num(j, "auto_connect") == 1;
    auto network = field(j, "network");
    if (json_object_is_type(network, json_type_object)) {
      for (auto &f : Network::schema()) {
        auto s = val(network, f.key.c_str());
        if (!s.empty()) options.net.values[f.key] = s;
      }
      // Older clients accepted plaintext overrides. Never let one prevent
      // startup or silently disable protection after upgrading.
      if (!options.net.values.count("dns-protection")) {
        for (auto &server : options.net.list("nameserver")) {
          if (server == "system" || g_hostname_is_ip_address(server.c_str())) {
            options.net.values.erase("nameserver");
            break;
          }
        }
      }
      options.net.validate();
    }
    auto id = val(j, "local_provider");
    if (id.size() == 64 && id.find_first_not_of("0123456789abcdef") == string::npos)
      options.provider = id;
    closeOld = num(j, "close_old_connections") == 1;
    closeToTray = num(j, "close_to_tray") == 1;
    auto loadIds = [&](const char *key, auto insert) {
      auto array = field(j, key);
      if (!json_object_is_type(array, json_type_array)) return;
      for (size_t i = 0; i < json_object_array_length(array); ++i) {
        auto id = str(json_object_array_get_idx(array, i));
        if (id.size() == 64 && id.find_first_not_of("0123456789abcdef") == string::npos)
          insert(id);
      }
    };
    loadIds("favorites", [&](const string &id) { favorites.insert(id); });
    loadIds("recent_nodes", [&](const string &id) {
      if (recentNodes.size() < recentLimit && find(recentNodes.begin(), recentNodes.end(), id) == recentNodes.end())
        recentNodes.push_back(id);
    });
    auto saved = field(j, "selected_map");
    if (json_object_is_type(saved, json_type_object)) {
      json_object_object_foreach(saved, key, value) {
        if (strlen(key) == 64 && str(value).size() == 64) selections[key] = str(value);
      }
    }
    // A stored empty version means disabled. Never silently accept a changed list.
    if (!externalSnapshot && (!field(j, "trusted_endpoint_version") ||
                              val(j, "trusted_endpoint_version") == endpointVersion())) {
      options.trojanHosts = snapshotHosts(bundledEndpoints);
      options.preferOriginal = true;
    }
    preferred = val(j, "last_gateway");
    restoreVerifiedRoute();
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
    string encoded;
    try {
      encoded = request(url).data;
    } catch (const TransportError &e) {
      if (quitting || (!temporary(e.code) && e.code != CURLE_HTTP2)) throw;
      // Only retry the public configuration GET, with the same URL and TLS checks.
      encoded = request(url, "GET", "", "", false, "FlClash", 0, true).data;
    }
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
    auto platform = field(field(j.get(), "platforms"), "linux");
    auto value = [&](const char *k) {
      auto v = val(platform, k);
      return v.empty() ? val(j.get(), k) : v;
    };
    string ver = value("version");
    if (ver.empty() || ver == base)
      return {};
    string msg = "上游版本变化 · " + ver + "\n" + value("body") + "\n" +
                 value("download_url");
    return g_utf8_validate(msg.c_str(), msg.size(), nullptr) ? msg : "";
  }
  future<Services> monitor() {
    bootstrap = async(launch::async, loadCos, cos).share();
    return async(launch::async, [f = bootstrap, b = baseline]() {
      Services services;
      try {
        auto j = parse(f.get());
        services = Services::fromConfig(j.get());
        auto url = val(j.get(), "UpdateUrl");
        if (trusted(url) && !quitting)
          services.update = notice(request(url).data, b);
      } catch (...) {
      }
      return services;
    });
  }
  bool probe(vector<string> hosts, const string &failed) {
    for (auto &h : hosts)
      if (!h.empty() && h.back() == '/')
        h.pop_back();
    auto last = find(hosts.begin(), hosts.end(), preferred);
    if (last != hosts.end())
      rotate(hosts.begin(), last, last + 1);
    if (!lastLoginFailure.empty())
      stable_partition(hosts.begin(), hosts.end(),
                       [&](const string &h) { return h != lastLoginFailure; });
    for (auto h : hosts) {
      if (quitting)
        break;
      if (h == failed || !trusted(h, true))
        continue;
      try {
        auto probe = parse(
            send(h + "/api/v1/guest/comm/config", "GET", "", "", "FlClash")
                .data);
        if (json_object_is_type(field(probe.get(), "data"), json_type_object)) {
          host = h;
          return true;
        }
      } catch (HttpError &e) {
        if (e.status == 567 || e.status == 403 || e.status == 401 ||
            e.status == 429)
          throw;
      } catch (TransportError &e) {
        if (!temporary(e.code))
          throw;
      } catch (Error &) {
      }
    }
    return false;
  }
  void tryBackupGateway() {
    // Public HTTPS hosts in the provider's 2026-12-26 configuration.
    // Only probe after an explicit click. Login is a separate action.
    if (!jwt.empty()) throw Error("请先退出账号");
    vector<string> candidates{"https://tuc.skyoutdoors.com.cn",
                              "https://tccdnclient.miaowuppaa.com"};
    auto current = host;
    if (!probe(candidates, current))
      throw Error(current.empty() ? "备用网关均不可达，请检查虚拟机网络和 DNS"
                                  : "没有其他可用的备用网关，原网关未变");
  }
  void discover(const string &failed = {}) {
    auto first = move(bootstrap);
    if (probe(custom, failed))
      return;
    Json j;
    try {
      j = parse(first.valid() ? first.get() : loadCos(cos));
    } catch (const TransportError &e) {
      if (temporary(e.code) && !preferred.empty() && probe({preferred}, failed))
        return;
      if (e.code == CURLE_OPERATION_TIMEDOUT)
        throw Error("下载网关列表超时，请点击「尝试备用网关」或检查网络");
      if (e.code == CURLE_COULDNT_RESOLVE_HOST)
        throw Error("网关列表域名解析失败，请检查 DNS");
      throw Error(string("下载网关列表失败 · ") + e.what());
    }
    auto hosts = field(j.get(), "hosts");
    if (!json_object_is_type(hosts, json_type_array))
      throw Error("网关列表无效");
    vector<string> list;
    for (size_t i = 0; i < json_object_array_length(hosts); i++)
      list.push_back(str(json_object_array_get_idx(hosts, i)));
    host = subscription::discover(move(list), preferred, failed, lastLoginFailure,
      [](const string &url, const atomic<gint64> &deadline) {
        return request(url, "GET", "", "", false, "FlClash", 0, false, &deadline);
      });
  }
  static bool temporary(CURLcode code) {
    return code == CURLE_COULDNT_RESOLVE_HOST ||
           code == CURLE_COULDNT_CONNECT || code == CURLE_OPERATION_TIMEDOUT ||
           code == CURLE_RECV_ERROR || code == CURLE_SEND_ERROR ||
           code == CURLE_GOT_NOTHING;
  }
  Json account(string path, string body = {}) {
    bool loginRequest = !body.empty();
    if (host.empty())
      discover();
    for (int attempt = 0;; ++attempt) {
      try {
        auto j =
            parse(send(host + path, loginRequest ? "POST" : "GET", body,
                       loginRequest ? "" : "Authorization: " + jwt, "FlClash")
                      .data);
        return j;
      } catch (const TransportError &e) {
        if (!temporary(e.code))
          throw;
        // Only repeat a login when no request could have reached the server.
        if (loginRequest && e.code != CURLE_COULDNT_RESOLVE_HOST &&
            e.code != CURLE_COULDNT_CONNECT) {
          lastLoginFailure = host;
          host.clear();
          throw;
        }
      } catch (const HttpError &e) {
        if (loginRequest ||
            (e.status != 502 && e.status != 503 && e.status != 504))
          throw;
      }
      auto failed = host;
      host.clear();
      if (attempt || quitting)
        throw Error("网关暂时不可用，请稍后重试");
      discover(failed);
    }
  }
  Json service(string path, string body = {}) {
    if (jwt.empty())
      throw Error("请先登录");
    try {
      auto route = "/api/v1/user/" + path;
      if (body.empty())
        return account(route);
      if (host.empty())
        discover();
      auto result = parse(
          send(host + route, "POST", body, "Authorization: " + jwt, "FlClash")
              .data);
      if (!num(result.get(), "data"))
        throw Error("服务端未确认提交，请刷新工单列表核对");
      return result;
    } catch (const HttpError &e) {
      if (e.status == 404)
        throw Error("当前网关未提供此服务");
      if (e.status == 422)
        throw Error("服务端未接受请求，请检查填写内容或工单状态");
      throw;
    } catch (const TransportError &) {
      if (!body.empty())
        throw Error("无法确认提交结果，请先刷新工单列表，避免重复提交");
      throw;
    }
  }
  void login(string user, string pass) {
    auto j = account("/api/v1/passport/auth/login",
                     object({{"email", user}, {"password", pass}}));
    string token = val(field(j.get(), "data"), "auth_data");
    if (token.empty())
      throw Error("登录失败，请检查邮箱和密码");
    save(cfg / "auth.json", object({{"email", user}, {"jwt", token}}));
    preferred = host;
    lastLoginFailure.clear();
    email = user;
    jwt = token;
    password = pass;
  }
  bool missingGeo() const {
    for (auto &[name, file] : geoNames)
      if (!geoCached(data / file))
        return true;
    return false;
  }
  void prepare(const Catalog &catalog, const string &yaml, const Options &next,
               const string &source) {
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
        const fs::path bundled = "/usr/lib/freecat/mihomo";
        if (fs::is_regular_file(bundled)) {
          auto bytes = readFile(bundled);
          save(binary, bytes);
          fs::permissions(binary, fs::perms::owner_all);
          save(data / "managed.sha256", hash + " " + sha(bytes));
        } else {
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
    }
    if (pid)
      prepareGeo(data, catalog.geo, [this](string url) { return download(url, options.port); });
    else
      bootstrapGeo(data, binary, yaml, catalog.geo, [&](GeoRoutes &routes) {
        if (externalSnapshot || !next.trojanHosts) return;
        auto append = [&](Options alt) {
          Catalog fallback;
          auto config = runtimeYaml(source, alt, secret, {}, &fallback);
          addGeoRoutes(routes, config, 2, &fallback.matched);
        };
        // Regenerate from the original subscription, never an already
        // substituted host, when a remembered fallback is no longer reachable.
        auto alt = next;
        if (!next.preferOriginal) {
          alt.preferOriginal = true;
          append(alt);
        }
        if (!fallbackFile.empty()) {
          try { append(fileFallback(next)); }
          catch (const exception &) { selectionWarning = "备用 YAML 不可用，继续尝试其他入口"; }
        }
        alt.preferOriginal = false;
        alt.trojanHosts = snapshotHosts(bundledEndpoints);
        append(alt);
      });
  }
  Json api(string path, string method = "GET", string body = "") {
    if (!pid)
      throw Error("请先启动内核");
    auto s =
        request(local + path, method, body, "Authorization: Bearer " + secret)
            .data;
    return parse(s.empty() ? "{}" : s);
  }
  struct InvalidProfile : Error {
    using Error::Error;
  };
  // An interrupted pair of renames is rolled back on the next locked open.
  void recoverPair() {
    auto marker = data / "pending-update";
    if (!fs::exists(marker)) return;
    for (auto file : {raw, run}) {
      auto backup = file.string() + ".previous";
      if (fs::exists(backup)) save(file, readFile(backup));
      else fs::remove(file);
    }
    fs::remove(marker);
  }
  void verifyLoaded(const Options &want, const Catalog &catalog) {
    auto state = api("/configs");
    auto j = state.get();
    auto tun = field(j, "tun");
    if (val(j, "mode") != want.mode || num(j, "mixed-port") != want.port ||
        bool(num(j, "allow-lan")) != want.lan || !field(tun, "enable") ||
        bool(num(tun, "enable")) != want.tun)
      throw Error("内核模式、端口或网络设置不匹配");
    memberIds.clear();
    for (const auto &[name, endpoint] : catalog.endpoints)
      memberIds[name] = sha(name + '\0' + endpoint);
    list();
    for (auto &name : catalog.groups)
      if (!groups.count(name)) throw Error("未加载全部策略组");
    for (auto &name : catalog.nodes)
      if (!protocols.count(name) || groups.count(name))
        throw Error("未加载全部节点");
    auto providers = api("/providers/proxies");
    auto loaded = field(providers.get(), "providers");
    auto entries = field(field(loaded, "default"), "proxies");
    set<string> actual;
    if (json_object_is_type(entries, json_type_array)) {
      for (size_t i = 0; i < json_object_array_length(entries); ++i) {
        auto name = val(json_object_array_get_idx(entries, i), "name");
        if (name != "DIRECT" && name != "REJECT" && !groups.count(name))
          actual.insert(name);
      }
    }
    if (actual != catalog.nodes || groups.size() != catalog.groups.size() + groups.count("GLOBAL"))
      throw Error("内核节点或策略组数量不匹配");
    if (!catalog.providers.empty()) {
      for (auto &name : catalog.providers) {
        auto item = field(loaded, name.c_str());
        auto nodes = field(item, "proxies");
        if (!json_object_is_type(nodes, json_type_array) || !json_object_array_length(nodes))
          throw Error("节点提供者尚未加载");
      }
    }
    auto endpoints = catalog.endpoints;
    if (!want.net.get("url0").empty() || !want.net.get("url1").empty())
      for (auto &item : endpoints) item.second += '\0' + want.net.url(0) + '\0' + want.net.url(1);
    quality.bind(endpoints);
    restoreSelections();
  }
  static string tunFileProblem(const string &path) {
    if (access(path.c_str(), X_OK)) return "未找到可执行的 Mihomo 内核";
    try {
      if (command({"getcap", fs::canonical(path).string()}).find("cap_net_admin") != string::npos)
        return {};
    } catch (const exception &) {
      return "无法检查 TUN 权限，请检查 libcap2-bin 和内核路径";
    }
    return "TUN 需要 cap_net_admin，请参考安装说明";
  }
  string tunProblem(const string &path) const {
    if (access("/dev/net/tun", R_OK | W_OK))
      return "无法读写 /dev/net/tun，请检查设备和权限";
    if (pid) {
      // File capabilities only take effect at exec, not on a config reload.
      ifstream status("/proc/" + to_string(pid) + "/status");
      string line;
      while (getline(status, line)) {
        if (line.rfind("CapEff:", 0) != 0) continue;
        if (strtoull(line.c_str() + 7, nullptr, 16) & (1ULL << CAP_NET_ADMIN))
          return {};
        auto problem = tunFileProblem(path);
        if (problem.empty()) return "内核文件已授权，请断开并重新连接以启用 TUN";
        return problem + "，授权后请断开并重新连接";
      }
      return "无法读取内核进程权限，请检查内核状态";
    }
    return tunFileProblem(path);
  }
  struct NoRoute : Error { using Error::Error; };
  void tryFallback(Options next, const string &source) {
    if (quitting || !pid || externalSnapshot || !next.trojanHosts)
      throw NoRoute("无法继续尝试备用入口");
    if (!fallbackFile.empty()) {
      optional<Options> file;
      try {
        file = fileFallback(next);
      } catch (const exception &) {
        selectionWarning = "备用 YAML 无法读取或校验失败，尝试内置入口";
      }
      if (file && file->fallbackVersion != next.fallbackVersion) {
        try {
          applyOnce(*file, source, true);
          return;
        } catch (const NoRoute &) {
          if (quitting || !pid) throw;
        } catch (const InvalidProfile &) {
          if (quitting || !pid) throw;
        }
      }
    }
    next.preferOriginal = false;
    if (!next.fallbackVersion.empty()) next.trojanHosts = snapshotHosts(bundledEndpoints);
    next.fallbackVersion.clear();
    applyOnce(next, source, true);
  }
  void apply(Options next, const string &source = "") {
    if (!source.empty() && next.trojanHosts && !externalSnapshot) {
      next.preferOriginal = true;
      if (!next.fallbackVersion.empty()) next.trojanHosts = snapshotHosts(bundledEndpoints);
      next.fallbackVersion.clear();
    }
    try {
      applyOnce(next, source, false);
    } catch (const NoRoute &) {
      if (quitting || !next.preferOriginal) throw;
      tryFallback(next, source);
    }
  }
  void applyOnce(Options next, string source, bool requireSelection, bool requireOverrides = false) {
    if (!relayGroup.empty() && (next.tun || next.lan || next.port == 7892))
      throw Error("请先关闭临时 Windows 转发");
    bool update = !source.empty();
    if (!update)
      source = readFile(raw);
    // Geo bootstrap and automatic route selection use subscription nodes only.
    next.overrides.reset();
    string yaml;
    Catalog catalog;
    try {
      yaml = runtimeYaml(source, next, secret, {}, &catalog);
      if (requireSelection && catalog.matched.empty())
        throw Error("原始入口测速未通过，没有可匹配的备用入口");
      if (!externalSnapshot && next.trojanHosts && !automatic() && catalog.matched.empty())
        throw Error("没有匹配的 Trojan 节点，已保留原订阅入口");
    } catch (const Error &e) {
      throw InvalidProfile(e.what());
    }
    lock_guard<mutex> guard(componentFiles);
    prepare(catalog, yaml, next, source);
    if (next.tun) {
      auto problem = tunProblem(binary);
      if (!problem.empty()) throw Error(problem);
    }
    auto tmp = data / "candidate.yaml";
    auto check = [&](const string &payload) {
      save(tmp, payload);
      try {
        command({binary, "-t", "-d", data, "-f", tmp});
      } catch (const Error &) {
        fs::remove(tmp);
        throw InvalidProfile("Mihomo -t 配置检查失败");
      }
    };
    string warning;
    if (field(settings.get(), "overrides")) {
      try {
        next.overrides = make_shared<Overrides>(savedOverrides());
        Catalog merged;
        auto candidate = runtimeYaml(source, next, secret, {}, &merged);
        check(candidate);
        yaml = move(candidate);
        catalog = move(merged);
      } catch (const Error &e) {
        if (requireOverrides) throw;
        next.overrides.reset();
        warning = string("自定义覆写未生效，已回退到订阅 · ") + e.what();
      }
    }
    if (!next.overrides) check(yaml);
    auto staged = data / "candidate.raw";
    auto marker = data / "pending-update";
    auto previous = options;
    auto previousSelections = selections;
    auto reload = [&](const string &payload) {
      api("/configs?force=true", "PUT", object({{"payload", payload}}));
    };
    bool attempted = false, verified = false;
    try {
      if (update) save(staged, source);
      for (auto file : {raw, run}) {
        auto backup = file.string() + ".previous";
        if (fs::exists(file)) save(backup, readFile(file));
        else fs::remove(backup);
      }
      if (pid) {
        attempted = true;
        reload(yaml);
        verifyLoaded(next, catalog);
        if (!externalSnapshot && next.trojanHosts && !catalog.matched.empty() && relayGroup.empty() &&
            (requireSelection || !automatic() || (update && (desktop.active || next.tun)) ||
             (next.tun && !previous.tun))) {
          pickRoute(next, catalog.matched, false, true);
          verified = next.mode != "direct";
        }
      }
      save(marker, "pending");
      fs::rename(tmp, run);
      if (update) fs::rename(staged, raw);
      options = next;
      persist();
      fs::remove(marker);
    } catch (...) {
      options = previous;
      selections = move(previousSelections);
      error_code ec;
      fs::remove(tmp, ec);
      fs::remove(staged, ec);
      try {
        recoverPair();
        if (attempted) {
          Catalog old;
          auto payload = runtimeYaml(readFile(raw), previous, secret, relayGroup, &old);
          if (!relayGroup.empty()) old.nodes.insert(relayName);
          reload(payload);
          verifyLoaded(previous, old);
        }
      } catch (...) {
        stop();
        throw Error("恢复原配置失败，已停止内核");
      }
      throw;
    }
    matched = move(catalog.matched);
    if (selectionWarning == overrideWarning) selectionWarning.clear();
    overrideWarning = move(warning);
    if (!overrideWarning.empty()) selectionWarning = overrideWarning;
    if (update || requireSelection) resumedRoute = false;
    if (verified) rememberRoute(groups.at(routeGroup(next.mode, matched)).current);
    relayGroup.clear();
    preRelayNode.clear();
    if (desktop.active && !requireOverrides)
      desktop.set(next.port, next.net.list("bypass"));
  }
  void configureNetwork(Network net) {
    net.validate();
    auto next = options;
    next.net = move(net);
    if (fs::exists(raw)) apply(next);
    else {
      auto previous = options;
      options = next;
      try { persist(); }
      catch (...) { options = previous; throw; }
    }
    delays.clear();
    measuredAt.clear();
    blockedLatencyUntil.clear();
    switchGuards.clear();
    ++generation;
  }
  void importProvider(string path) {
    if (!pid) throw Error("请先启动内核");
    auto next = options;
    next.provider.clear();
    if (!path.empty()) {
      if (!fs::is_regular_file(path) || fs::file_size(path) > (8 << 20))
        throw Error("请使用 8 MiB 内的节点 YAML 文件");
      auto source = readFile(path);
      Catalog entries;
      runtimeYaml(source, Options{}, secret, {}, &entries);
      if (entries.nodes.empty() || !entries.providers.empty())
        throw Error("本地文件必须直接包含 proxies 节点");
      next.provider = sha(source);
      auto dest = data / ("local-" + next.provider + ".yaml");
      if (!fs::exists(dest)) save(dest, source);
    }
    apply(next);
  }
  struct Provider { string path, title; };
  vector<Provider> providers() {
    vector<Provider> result;
    for (string kind : {"proxies", "rules"}) {
      auto path = "/providers/" + kind;
      auto j = api(path);
      auto all = field(j.get(), "providers");
      if (!json_object_is_type(all, json_type_object)) continue;
      json_object_object_foreach(all, name, item) {
        auto type = val(item, "vehicleType");
        if (type == "Compatible") continue;
        auto nodes = field(item, "proxies");
        auto count = json_object_is_type(nodes, json_type_array) ?
            int64_t(json_object_array_length(nodes)) : num(item, "ruleCount");
        result.push_back({path + "/" + escape(name),
          string(kind == "rules" ? "规则 · " : "节点 · ") + name + " · " + type +
          " · " + to_string(count) + " 条 · " + val(item, "updatedAt")});
      }
    }
    return result;
  }
  void resetConnections() {
    if (!pid || !relayGroup.empty()) throw Error("请启动内核并关闭临时转发");
    bool tun = options.tun, proxy = desktop.active;
    stop();
    connectProxy(tun, proxy);
  }
  void readPlan(J d) {
    planName = val(field(d, "plan"), "name");
    if (planName.empty())
      planName = val(d, "plan_name");
    usedBytes =
        double(max<int64_t>(0, num(d, "u"))) + max<int64_t>(0, num(d, "d"));
    totalBytes = max<int64_t>(0, num(d, "transfer_enable"));
    fraction = totalBytes ? max(0., 1 - usedBytes / totalBytes) : 0;
    expiryKnown = json_object_object_get_ex(d, "expired_at", nullptr);
    expires = num(d, "expired_at");
    hasPlan = true;
  }
  using Subscription = subscription::Download;
  unsigned long refreshRevision = 0;
private:
  // A restored session can fetch using a token alone. The download worker
  // must never own the instance lock, core, password or live UI state.
  struct DownloadOnly {};
  explicit Client(DownloadOnly) {}
  Subscription downloadSubscription() {
    auto get = [&] { return account("/api/v1/user/getSubscribe"); };
    Json j;
    try {
      j = get();
    } catch (HttpError &e) {
      if (e.status != 401 || password.empty())
        throw;
      login(email, password);
      j = get();
    }
    auto r = subscription::fetch(field(j.get(), "data"), ua, send);
    if (r.data.empty() || r.data.size() > r.limit)
      throw InvalidProfile("订阅为空或超出大小限制");
    return {move(j), move(r), host};
  }
public:
  future<Subscription> prefetchSubscription() {
    if (jwt.empty() || !password.empty()) throw Error("仅支持已恢复的会话");
    unique_ptr<Client> copy(new Client(DownloadOnly{}));
    copy->jwt = jwt;
    copy->host = host;
    copy->cos = cos;
    copy->ua = ua;
    copy->preferred = preferred;
    copy->custom = custom;
    copy->bootstrap = move(bootstrap);
    copy->send = send;
    return async(launch::async, [copy = move(copy)] { return copy->downloadSubscription(); });
  }
  void refresh(future<Subscription> *pending = nullptr) {
    ++refreshRevision;
    try {
      auto result = pending ? pending->get() : downloadSubscription();
      auto d = field(result.metadata.get(), "data");
      auto &r = result.body;
      host = result.gateway;
      // Keep this unchanged until the server has confirmed subscription
      // metadata, the body passes validation and the core accepts a reload.
      auto oldPreferred = preferred;
      preferred = host;
      try {
        // Skip a reload only when both disk copies match the running profile.
        if (pid && relayGroup.empty() && overrideWarning.empty() && !externalSnapshot && fallbackFile.empty() &&
            (!automatic() || options.preferOriginal ||
             subscription::VerifiedRoute::load(verifiedPath).valid(routeScope(r.data), time(nullptr))) &&
            readFile(raw) == r.data &&
            readFile(run) == runtimeYaml(r.data, options, secret)) {
          api("/version");
          persist();
        } else {
          apply(options, r.data);
        }
      } catch (...) {
        preferred = oldPreferred;
        throw;
      }
      readPlan(d);
      lastRefresh = time(nullptr);
      due = lastRefresh + r.hours * 3600;
    } catch (...) {
      // A cached session may never have refreshed in this process. Basing
      // retries on lastRefresh would immediately retrigger every GTK tick.
      due = time(nullptr) + 900;
      throw;
    }
  }
  struct LatencySample {
    int delay = -1;
    gint64 measured = 0;
  };
  static int readDelay(J result) {
    if (!json_object_is_type(field(result, "delay"), json_type_int)) return -1;
    auto ms = num(result, "delay");
    return ms >= 0 && ms <= 60000 ? int(ms) : -1;
  }
  static LatencySample latestLatency(J proxy) {
    auto history = field(proxy, "history");
    if (!json_object_is_type(history, json_type_array) || !json_object_array_length(history))
      return {};
    auto latest = json_object_array_get_idx(history, json_object_array_length(history) - 1);
    LatencySample sample;
    sample.delay = readDelay(latest);
    if (auto at = g_date_time_new_from_iso8601(val(latest, "time").c_str(), nullptr)) {
      sample.measured = g_date_time_to_unix(at) * G_USEC_PER_SEC + g_date_time_get_microsecond(at);
      g_date_time_unref(at);
    }
    return sample;
  }
  void acceptLatency(const string &name, LatencySample sample) {
    if (sample.delay < 0 || pendingBatch.count(name)) return;
    auto blocked = blockedLatencyUntil.find(name);
    if (blocked != blockedLatencyUntil.end()) {
      if (g_get_real_time() < blocked->second) return;
      blockedLatencyUntil.erase(blocked);
    }
    auto last = measuredAt.find(name);
    if (last != measuredAt.end() && sample.measured <= last->second) return;
    delays[name] = sample.delay;
    if (sample.measured) measuredAt[name] = sample.measured;
  }
  void finishBatch(bool cancelled) {
    if (cancelled) {
      // Even an aborted controller request may have updated Mihomo's history.
      auto now = g_get_real_time();
      for (const auto &name : pendingBatch) {
        measuredAt[name] = now;
        blockedLatencyUntil[name] = now + 6250 * 1000LL;
      }
    }
    pendingBatch.clear();
  }
  void list() {
    auto j = api("/proxies");
    providerByNode.clear();
    auto providerList = api("/providers/proxies");
    auto allProviders = field(providerList.get(), "providers");
    if (json_object_is_type(allProviders, json_type_object)) {
      json_object_object_foreach(allProviders, provider, item) {
        if (string(provider) == "default") continue;
        auto nodes = field(item, "proxies");
        if (!json_object_is_type(nodes, json_type_array)) continue;
        for (size_t i = 0; i < json_object_array_length(nodes); ++i) {
          auto node = json_object_array_get_idx(nodes, i);
          auto name = val(node, "name");
          if (!name.empty()) providerByNode[name] = provider;
        }
      }
    }
    updateProxies(field(j.get(), "proxies"));
  }
  void updateProxies(J all) {
    if (!json_object_is_type(all, json_type_object))
      throw Error("节点列表无效");
    ++generation;
    groups.clear();
    protocols.clear();
    map<string, string> ids;
    json_object_object_foreach(all, name, proxy) {
      protocols[name] = val(proxy, "type");
      // Configured endpoints survive reloads. Provider members use Mihomo's instance ID.
      auto member = memberIds.find(name);
      ids[name] = protocols[name] + '\0' +
                  (member == memberIds.end() ? val(proxy, "id") : member->second);
    }
    for (const auto &[name, id] : latencyIds) {
      auto current = ids.find(name);
      if (current != ids.end() && current->second == id) continue;
      delays.erase(name);
      measuredAt.erase(name);
      blockedLatencyUntil.erase(name);
      pendingBatch.erase(name);
    }
    latencyIds = move(ids);
    json_object_object_foreach(all, k, v) {
      acceptLatency(k, latestLatency(v));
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
  void closeConnection(const string &id) {
    if (!Connection::safeId(id)) throw Error("连接标识无效");
    try { api("/connections/" + escape(id), "DELETE"); }
    catch (const HttpError &e) { if (e.status != 404) throw; }
  }
  string memberId(const string &name) const {
    auto it = memberIds.find(name);
    return it == memberIds.end() ? sha(name) : it->second;
  }
  void restoreSelections() {
    for (auto &[name, group] : groups) {
      auto saved = selections.find(sha(name));
      if (!group.selectable || saved == selections.end()) continue;
      for (const auto &member : group.names) {
        if (member == relayName || subscriptionNotice(member) || memberId(member) != saved->second) continue;
        if (group.current != member) select(name, member, true);
        break;
      }
    }
  }
  void toggleFavorite(const string &node) {
    auto id = memberId(node);
    bool added = favorites.insert(id).second;
    if (!added) favorites.erase(id);
    try { persist(); }
    catch (...) {
      if (added) favorites.erase(id);
      else favorites.insert(id);
      throw;
    }
  }
  void chooseNode(const string &group, const string &node) {
    select(group, node, false, false, false, true);
  }
  void select(string group, string node, bool temporary = false, bool staging = false,
              bool keepPreference = false, bool manual = false) {
    auto &g = groups.at(group);
    if (!g.selectable || find(g.names.begin(), g.names.end(), node) == g.names.end())
      throw Error("所选节点已不在手动策略组中");
    string previous = g.current;
    auto path = "/proxies/" + escape(group);
    vector<string> oldIds;
    if (!temporary && !staging && closeOld && previous != node && !previous.empty()) {
      try {
        auto list = ConnectionList::fetch(secret);
        for (auto &row : list.rows)
          if (row.used(group, previous)) oldIds.push_back(row.id);
      } catch (const Error &) { selectionWarning = "无法获取旧连接，已保留原连接"; }
    }
    if (previous != node) api(path, "PUT", object({{"name", node}}));
    g.current = val(api(path).get(), "now");
    if (g.current != node) throw Error("内核未确认节点选择，请刷新后重试");
    if (temporary || node == relayName) return;
    auto key = sha(group), id = memberId(node);
    if (manual) {
      recentNodes.erase(remove(recentNodes.begin(), recentNodes.end(), id), recentNodes.end());
      recentNodes.insert(recentNodes.begin(), id);
      if (recentNodes.size() > recentLimit) recentNodes.resize(recentLimit);
    }
    if (!keepPreference && (manual || selections[key] != id)) {
      selections[key] = id;
      if (!staging) {
        try { persist(); }
        catch (const exception &) { selectionWarning = "线路已切换，但未能保存选择"; }
      }
    }
    if (previous != node && !staging)
      switchGuards[group].switched(previous, g_get_monotonic_time() / G_USEC_PER_SEC);
    for (auto &connection : oldIds) {
      if (quitting) break;
      try { closeConnection(connection); }
      catch (const Error &) { selectionWarning = "线路已切换，部分旧连接未能关闭"; break; }
    }
  }
  void setAutomatic(bool enabled) {
    if (externalSnapshot) throw Error("请取消外部快照后重启");
    if (!relayGroup.empty()) throw Error("请先恢复订阅线路");
    auto next = options;
    next.trojanHosts = enabled ? snapshotHosts(bundledEndpoints) : nullptr;
    next.preferOriginal = enabled;
    next.fallbackVersion.clear();
    if (pid) {
      apply(next);
    } else {
      auto previous = options;
      options = next;
      try { persist(); }
      catch (...) { options = previous; throw; }
    }
    routeAttempts = {};
    resumedRoute = false;
    if (!enabled) fs::remove(verifiedPath);
  }
  struct Measurements : map<string, int> {
    using map<string, int>::map;
    RouteHistory::Targets targets;
    pair<string, string> report(int target, const Network &net) const {
      const auto &samples = targets.at(target);
      string label = target ? "Cloudflare" : "Google";
      if (!net.get(target ? "url1" : "url0").empty()) label = target ? "备用地址" : "主地址";
      int ok = 0, unavailable = 0;
      for (const auto &[name, ms] : samples) {
        ok += ms > 0;
        unavailable += ms == -2;
      }
      auto timeouts = samples.size() - ok - unavailable;
      string result = label + " · 成功 " + to_string(ok) + " / " + to_string(samples.size());
      if (ok && samples.size() == 1) result += " · " + to_string(samples.begin()->second) + " ms";
      if (timeouts) result += " · 超时 (504) " + to_string(timeouts);
      if (unavailable) result += " · 不可用 (503) " + to_string(unavailable);
      return {ok == int(samples.size()) ? "INFO" : "WARN", result};
    }
  };
  void recordDelays(const Measurements &results) {
    auto now = g_get_real_time();
    for (auto &[name, ms] : results) {
      delays[name] = ms;
      measuredAt[name] = now;
    }
    quality.record(historyPath, results, now / G_USEC_PER_SEC, results.targets);
  }
  void recordRoute(const Measurements &results, const Network &net) {
    recordDelays(results);
    for (int target : {0, 1}) {
      if (results.targets[target].empty()) continue;
      auto [level, message] = results.report(target, net);
      logArchive.append(level, "自动选线 · " + message);
    }
  }
  using Probe = function<int(const string &, int)>;
  static constexpr size_t probeConcurrency = 3;
  static constexpr int routeTimeout = 4500;
  // Probe at most one node per host in each wave before trying another port.
  static string bestRoute(const Group &g, const map<string, string> &hosts,
                          const Probe &probe, Measurements &results, bool force,
                          size_t attempt = 0, const RouteHistory *history = nullptr,
                          const SwitchGuard *guard = nullptr, bool firstConnect = false) {
    results.clear();
    results.targets = {};
    map<string, vector<string>> buckets;
    vector<string> candidates;
    for (auto &name : g.names)
      if (hosts.count(name) && !subscriptionNotice(name)) candidates.push_back(name);
    // A single gateway can serve many regions. Sample across the subscription
    // on first connect instead of accepting the first responsive default.
    for (size_t i = 0; i < candidates.size(); ++i) {
      auto &name = candidates[i];
      auto key = firstConnect ? to_string(i * probeConcurrency / candidates.size()) : hosts.at(name);
      buckets[key].push_back(name);
    }
    if (buckets.empty()) throw Error("没有匹配的节点，请关闭自动选线并刷新订阅");
    if (!firstConnect && !force && !quitting && hosts.count(g.current) && !subscriptionNotice(g.current) &&
        find(g.names.begin(), g.names.end(), g.current) != g.names.end()) {
      int delay = probe(g.current, 0);
      if (delay != -1) {
        results[g.current] = delay;
        results.targets[0][g.current] = delay;
        if (delay > 0 && !quitting) return g.current;
      }
    }
    // Count visits to each host separately. A host skipped in a batch must
    // not advance its port rotation while other hosts are being tested.
    vector<string> order;
    for (const auto &bucket : buckets) order.push_back(bucket.first);
    const auto width = min(probeConcurrency, order.size());
    for (size_t i = 0; i < width; ++i) {
      size_t index = attempt * width + i;
      auto &names = buckets.at(order[index % order.size()]);
      const size_t visits = index / order.size();
      const auto count = names.size();
      // Visit pairs in order. For even sizes shift by one after each full
      // sweep so a node isn't permanently tied to the same test URL.
      size_t offset = 2 * visits;
      if (count % 2 == 0) offset += visits / (count / 2);
      rotate(names.begin(), names.begin() + offset % count, names.end());
      // A failed current node already used the first URL. Keep the second
      // slot intact so its candidate still gets a turn on the other URL.
      if (results.count(names.front())) names.front() = names.back();
    }
    for (int round = 0; round < 2 && !quitting; ++round) {
      map<string, future<int>> jobs;
      for (size_t i = 0; i < width; ++i) {
        auto &names = buckets.at(order[(attempt * width + i) % order.size()]);
        const auto &name = names[round % names.size()];
        if (!round && results.count(name)) continue;
        jobs.emplace(name, async(launch::async, probe, name, round));
      }
      string best;
      int bestScore = -1;
      auto now = time(nullptr);
      for (auto &[name, job] : jobs) {
        int delay = job.get();
        if (delay == -1) continue; // cancelled probes have no latency sample
        results[name] = delay;
        results.targets[round][name] = delay;
        if (delay <= 0) continue;
        int score = history ? history->predicted(name, delay, now, round) : 0;
        if (guard) score -= guard->penalty(name, g_get_monotonic_time() / G_USEC_PER_SEC);
        if (best.empty() || score > bestScore ||
            (score == bestScore && delay < results.at(best))) {
          best = name;
          bestScore = score;
        }
      }
      if (!best.empty() && !quitting) return best;
    }
    throw NoRoute("本轮测速未通过，重试将轮换候选节点");
  }
  string routeGroup(const string &mode, const map<string, string> &hosts) const {
    string target;
    for (auto &[name, g] : groups) {
      if (!g.selectable || (mode == "global") != (name == "GLOBAL")) continue;
      if (none_of(g.names.begin(), g.names.end(), [&](auto &n){ return hosts.count(n); })) continue;
      if (!target.empty()) throw Error("多个手动策略组匹配，请手动选择节点");
      target = name;
    }
    if (target.empty()) throw Error("没有匹配的手动策略组，请关闭自动选线并刷新订阅");
    return target;
  }
  string primaryGroup() const {
    if (options.mode == "direct") return {};
    if (options.mode == "global") return groups.count("GLOBAL") ? "GLOBAL" : "";
    if (!relayGroup.empty()) return relayGroup;
    if (!matched.empty()) {
      try { return routeGroup(options.mode, matched); }
      catch (const Error &) {}
    }
    string only;
    for (const auto &[name, group] : groups) {
      if (name == "GLOBAL" || !group.selectable) continue;
      if (!only.empty()) return {};
      only = name;
    }
    return only;
  }
  vector<string> currentPath() const {
    if (options.mode == "direct") return {"DIRECT"};
    auto name = primaryGroup();
    vector<string> path;
    set<string> visited;
    while (!name.empty() && !subscriptionNotice(name) && visited.insert(name).second) {
      path.push_back(name);
      auto it = groups.find(name);
      if (it == groups.end()) return path;
      name = it->second.current;
    }
    return {};
  }
  using DelayGet = function<Json(string)>;
  using ProviderLookup = function<string(const string &)>;
  static int probeTarget(const string &name, const string &url, int timeout,
                         const DelayGet &get, const string &provider = {}) {
    auto path = provider.empty()
                    ? "/proxies/" + escape(name) + "/delay?timeout=" + to_string(timeout)
                    : "/providers/proxies/" + escape(provider) + "/" + escape(name) +
                          "/healthcheck?timeout=" + to_string(timeout);
    path += "&expected=204&url=" + escape(url);
    try {
      auto reply = get(path);
      int delay = readDelay(reply.get());
      if (delay < 0) throw Error("控制器返回的延迟无效");
      auto alive = field(reply.get(), "__freecat_alive");
      if (json_object_is_type(alive, json_type_boolean) &&
          !json_object_get_boolean(alive))
        return 0;
      return delay;
    } catch (const HttpError &e) {
      if (e.status == 503) return -2;
      if (e.status == 504) return 0;
      throw;
    }
  }
  // Compare samples for the same URL only. Repeat probes share the original
  // timeout budget and never turn a successful measurement into a timeout.
  static int measureTarget(const string &name, const string &url, int timeout,
                           const DelayGet &get, const atomic<gint64> *deadline = nullptr,
                           const string &provider = {}) {
    const auto end = g_get_monotonic_time() + timeout * 1000LL;
    int first = probeTarget(name, url, timeout, get, provider);
    if (first <= 0) return first;

    auto repeat = [&]() -> optional<int> {
      int remaining = (end - g_get_monotonic_time()) / 1000;
      if (quitting || (deadline && deadline->load() <= 0) || remaining < first)
        return {};
      try {
        return probeTarget(name, url, remaining, get, provider);
      } catch (const TransportError &e) {
        if (e.code == CURLE_ABORTED_BY_CALLBACK || e.code == CURLE_OPERATION_TIMEDOUT ||
            e.code == CURLE_COULDNT_CONNECT || e.code == CURLE_COULDNT_RESOLVE_HOST)
          return {};
        throw;
      }
    };
    auto secondSample = repeat();
    if (!secondSample || *secondSample <= 0) return first;
    int second = *secondSample;
    int low = min(first, second), high = max(first, second);
    // Ignore small absolute differences on very fast routes. For larger
    // discrepancies use the median of three to reject a single outlier.
    if (high - low > max(10, low / 5)) {
      auto thirdSample = repeat();
      if (thirdSample && *thirdSample > 0) return clamp(*thirdSample, low, high);
    }
    return (first + second + 1) / 2;
  }
  static DelayGet delayController(const string &key, const atomic<gint64> *deadline = nullptr) {
    return [key, deadline](string path) {
      auto timeoutAt = path.find("timeout=");
      gint64 requestEnd = G_MAXINT64;
      if (timeoutAt != string::npos)
        requestEnd = g_get_monotonic_time() + stoll(path.substr(timeoutAt + 8)) * 1000LL;
      atomic<gint64> localDeadline(requestEnd);
      if (deadline) localDeadline = min(requestEnd, deadline->load());
      auto reply = parse(request(local + path, "GET", "", "Authorization: Bearer " + key,
                                 false, "FlClash", 0, false, &localDeadline)
                             .data);
      auto marker = path.find("/delay?");
      auto providerMarker = path.find("/healthcheck?");
      auto end = marker != string::npos ? marker : providerMarker;
      if (end == string::npos) return reply;
      auto prefix = path.substr(0, end);
      string infoPath;
      if (providerMarker != string::npos) {
        auto base = string("/providers/proxies/");
        if (prefix.rfind(base, 0) == 0) {
          auto rest = prefix.substr(base.size());
          auto slash = rest.find('/');
          if (slash != string::npos)
            infoPath = base + rest.substr(0, slash) + "/" + rest.substr(slash + 1);
        }
      } else {
        auto base = string("/proxies/");
        if (prefix.rfind(base, 0) == 0)
          infoPath = base + prefix.substr(base.size());
      }
      if (infoPath.empty()) return reply;
      Json info;
      try {
        info = parse(request(local + infoPath, "GET", "",
                             "Authorization: Bearer " + key, false, "FlClash", 0,
                             false, &localDeadline)
                         .data);
      } catch (const Error &) {
        return reply;
      }
      auto query = path.find("&url=");
      if (query == string::npos) return reply;
      auto url = unescape(path.substr(query + 5));
      auto extra = field(info.get(), "extra");
      auto target = json_object_is_type(extra, json_type_object)
                        ? field(extra, url.c_str())
                        : nullptr;
      auto alive = target && json_object_is_type(target, json_type_object)
                       ? field(target, "alive")
                       : nullptr;
      if (json_object_is_type(alive, json_type_boolean))
        json_object_object_add(reply.get(), "__freecat_alive",
                               json_object_new_boolean(json_object_get_boolean(alive)));
      return reply;
    };
  }
  static int routeDelay(const string &key, const string &name, int round, Network net,
                        const ProviderLookup &provider = {}) {
    auto source = provider ? provider(name) : string{};
    return measureTarget(name, net.url(round), routeTimeout, delayController(key), nullptr,
                         source);
  }
  static Probe routeProbe(const string &key, Network net = {},
                          const ProviderLookup &provider = {}) {
    auto deadline = make_shared<atomic<gint64>>(G_MAXINT64);
    return [deadline, net, provider, get = delayController(key, deadline.get())](
               const string &name, int round) {
      try {
        auto source = provider ? provider(name) : string{};
        int delay = probeTarget(name, net.url(round), routeTimeout, get, source);
        if (delay > 0) {
          gint64 open = G_MAXINT64;
          deadline->compare_exchange_strong(open, g_get_monotonic_time() + 180000);
        }
        return delay;
      } catch (const TransportError &e) {
        if (e.code == CURLE_ABORTED_BY_CALLBACK) return -1;
        throw;
      }
    };
  }
  void pickRoute(const Options &route, const map<string, string> &hosts,
                 bool force = false, bool staging = false, bool recovery = false) {
    auto provider = [this](const string &name) {
      auto it = providerByNode.find(name);
      return it == providerByNode.end() ? string{} : it->second;
    };
    selectRoute(route, hosts, force, routeProbe(secret, route.net, provider), staging, recovery);
  }
  void selectRoute(const Options &route, const map<string, string> &hosts,
                   bool force, const Probe &probe, bool staging = false, bool recovery = false) {
    const auto &mode = route.mode;
    if (mode == "direct" || !relayGroup.empty()) return;
    auto target = routeGroup(mode, hosts);
    auto &attempt = routeAttempts[{mode, routeSource(route)}];
    Measurements results;
    bool keepPreference = false;
    string best;
    try {
      auto guard = force && !recovery ? nullptr : &switchGuards[target];
      auto group = groups.at(target);
      const auto failedNode = group.current;
      auto saved = selections.find(sha(target));
      bool savedMember = false;
      if (saved != selections.end()) {
        for (const auto &name : group.names)
          if (!subscriptionNotice(name) && memberId(name) == saved->second) {
            savedMember = true;
            if (hosts.count(name)) {
              group.current = name;
              keepPreference = !force || recovery;
            }
            break;
          }
      }
      if (recovery && any_of(group.names.begin(), group.names.end(), [&](const string &name) {
            return name != failedNode && hosts.count(name) && !subscriptionNotice(name);
          })) {
        group.names.erase(remove(group.names.begin(), group.names.end(), failedNode), group.names.end());
      }
      bool first = !force && !savedMember && !attempt;
      best = bestRoute(group, hosts, probe, results, force, attempt, &quality, guard, first);
    } catch (...) {
      if (!results.empty() && !quitting) ++attempt;
      if (!quitting) recordRoute(results, route.net);
      throw;
    }
    recordRoute(results, route.net);
    select(target, best, false, staging, keepPreference);
    if (!staging) rememberRoute(best);
    if (force) ++attempt;
    else attempt = 0;
  }
  void autoPick(bool force = false, bool recovery = false) {
    if (!pid || !automatic() || matched.empty() || options.mode == "direct" || !relayGroup.empty()) return;
    try {
      pickRoute(options, matched, force, false, recovery);
    } catch (const NoRoute &) {
      if (quitting) throw;
      if (options.preferOriginal || !options.fallbackVersion.empty()) {
        tryFallback(options, {});
      } else {
        auto original = options;
        original.preferOriginal = true;
        applyOnce(original, {}, true);
      }
    }
  }
  bool watchEnabled() const {
    return pid && !jwt.empty() && automatic() && !matched.empty() && relayGroup.empty() &&
           options.mode != "direct" && (desktop.active || options.tun);
  }
  string watchedNode() const {
    if (!watchEnabled()) return {};
    try {
      auto &group = groups.at(routeGroup(options.mode, matched));
      return matched.count(group.current) ? group.current : string();
    } catch (const Error &) {
      // Ambiguous or unmatched subscription. Do not switch a manual selection.
      return {};
    }
  }
  void changeMode(const string &mode) {
    if (!relayGroup.empty() && mode != "rule")
      throw Error("请先关闭临时 Windows 转发");
    if (mode != "direct" && mode != "rule" && mode != "global")
      throw Error("未知代理模式");
    string old = options.mode;
    if (mode == old)
      return;
    auto patch = [&](const string &value) {
      api("/configs", "PATCH", object({{"mode", value}}));
    };
    if (pid && automatic() && !matched.empty() && (desktop.active || options.tun)) {
      auto next = options;
      next.mode = mode;
      try {
        pickRoute(next, matched);
      } catch (const NoRoute &) {
        if (quitting || (!options.preferOriginal && options.fallbackVersion.empty())) throw;
        tryFallback(next, {});
        return;
      }
    }
    if (pid)
      patch(mode);
    options.mode = mode;
    // The runtime YAML is regenerated from options before every start or
    // reload.
    try {
      persist();
    } catch (...) {
      options.mode = old;
      if (pid)
        patch(old);
      throw;
    }
  }
  static Measurements probeDelay(const string &node, const vector<string> &members,
                                 const DelayGet &get, const Network &net = {},
                                 const atomic<gint64> *deadline = nullptr,
                                 const map<string, string> *providers = nullptr) {
    const bool batch = node.empty();
    const size_t count = batch ? members.size() : 1;
    vector<array<int, 2>> samples(count, {-1, -1});
    atomic<size_t> next = 0;
    auto run = [&] {
      while (!quitting && (!deadline || deadline->load() > 0)) {
        size_t index = next++;
        if (index >= count) return;
        const string &name = batch ? members[index] : node;
        try {
          for (int target : {0, 1}) {
            string provider;
            if (providers) {
              auto it = providers->find(name);
              if (it != providers->end()) provider = it->second;
            }
            int ms = measureTarget(name, net.url(target), 6000, get, deadline, provider);
            samples[index][target] = ms;
            if ((!batch && ms > 0) || quitting || (deadline && deadline->load() <= 0)) break;
          }
        } catch (...) {
          if (!batch) throw;
        }
      }
    };
    vector<future<void>> jobs;
    for (size_t i = 1; i < min(count, probeConcurrency); ++i)
      jobs.push_back(async(launch::async, run));
    run();
    for (auto &job : jobs) job.get();
    Measurements results;
    for (size_t i = 0; i < count; ++i) {
      const auto &name = batch ? members[i] : node;
      for (int target : {0, 1}) {
        int ms = samples[i][target];
        if (ms == -1) continue;
        results.targets[target][name] = ms;
        // Keep the primary result comparable to single tests and route checks.
        if (target == 0 || samples[i][0] <= 0) results[name] = ms;
      }
    }
    return results;
  }
  unsigned long generation = 0;
  void resetCoreState() {
    // Mihomo has exited. Finish archiving its pipe before restart or logout.
    if (logReader.joinable()) logReader.join();
    relayGroup.clear();
    preRelayNode.clear();
    options.tun = false;
    ++generation;
    groups.clear();
    protocols.clear();
    latencyIds.clear();
    providerByNode.clear();
    blockedLatencyUntil.clear();
    pendingBatch.clear();
    delays.clear();
    measuredAt.clear();
  }
  bool reapExited() {
    if (!pid || waitpid(pid, nullptr, WNOHANG) != pid)
      return false;
    pid = 0;
    resetCoreState();
    return true;
  }
  bool exited() {
    if (!reapExited()) return false;
    desktop.set(0);
    return true;
  }
  void stop() {
    if (pid) {
      kill(pid, SIGTERM);
      const auto deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
      for (int delay = 2000;; delay = min(100000, delay * 2)) {
        auto result = waitpid(pid, nullptr, WNOHANG);
        if (result == pid || (result < 0 && errno == ECHILD)) {
          pid = 0;
          break;
        }
        auto remaining = deadline - g_get_monotonic_time();
        if (remaining <= 0) break;
        usleep(min<gint64>(delay, remaining));
      }
      if (pid) {
        kill(pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        pid = 0;
      }
    }
    resetCoreState();
    if (desktop.active)
      desktop.set(0);
  }
  void startSession() {
    if (pid)
      return;
    if (fs::exists(raw)) {
      try {
        start();
        return;
      } catch (const InvalidProfile &) {
        if (jwt.empty() || quitting)
          throw;
      }
    }
    refresh();
    start(true);
  }
  void connectProxy(bool tun, bool desktopProxy) {
    bool started = !pid;
    if (started)
      startSession();
    try {
      if (tun && !options.tun)
        setTun(true, false);
      else
        autoPick();
      if (desktopProxy)
        desktop.set(options.port, options.net.list("bypass"));
    } catch (...) {
      if (started)
        stop();
      throw;
    }
  }
  void connectPreferred() { connectProxy(preferTun, !preferTun); }
  void resumeSession(bool wasTun, bool wasDesktop) {
    if (jwt.empty() || quitting)
      return;
    if (exited())
      connectProxy(wasTun, wasDesktop);
    if (!pid)
      return;
    api("/version");
    if (wasTun || wasDesktop)
      refresh();
    else
      list();
  }
  static string checkExit(int port, const string &url) {
    try {
      auto r = request(url, "GET", "", "", false, "FreeCat", port);
      return r.status == 204 && r.data.empty() ? "通过" : "响应异常";
    } catch (const TransportError &e) {
      if (e.code == CURLE_COULDNT_CONNECT)
        return "本地端口拒绝连接";
      if (e.code == CURLE_OPERATION_TIMEDOUT)
        return "连接超时";
      if (e.code == CURLE_SSL_CONNECT_ERROR)
        return "TLS 握手中断";
      return e.what();
    } catch (const Error &e) {
      return e.what();
    }
  }
  using ExitChecks = pair<string, string>;
  static ExitChecks checkNetwork(int port) {
    auto google = async(launch::async, checkExit, port,
                        "https://www.gstatic.com/generate_204");
    auto cloudflare = checkExit(port, "https://cp.cloudflare.com/generate_204");
    return {google.get(), cloudflare};
  }
  static bool reachable(const ExitChecks &result) {
    return result.first == "通过" || result.second == "通过";
  }
  void toggleRelay(string group,
                   const function<ExitChecks(int)> &probe = checkNetwork) {
    if (!pid)
      throw Error("请先启动内核");
    auto reload = [&](const string &target) {
      auto yaml = runtimeYaml(readFile(raw), options, secret, target);
      api("/configs?force=true", "PUT", object({{"payload", yaml}}));
      list();
      restoreSelections();
    };
    auto restore = [&] {
      auto old = relayGroup, node = preRelayNode;
      reload("");
      relayGroup.clear();
      preRelayNode.clear();
      if (groups.count(old))
        select(old, node, true);
    };
    if (!relayGroup.empty()) {
      restore();
      return;
    }
    if (group == "GLOBAL" || !groups.count(group) ||
        !groups.at(group).selectable)
      throw Error("请先在节点页选择订阅中的手动策略组");
    if (options.port == 7892 || options.tun || options.lan ||
        options.mode != "rule")
      throw Error("需要规则模式，关闭 TUN 和局域网，并避开 7892 端口");
    if (!reachable(probe(7892)))
      throw Error("本机 7892 出站验证失败，未切换");
    auto old = groups.at(group).current;
    relayGroup = group;
    preRelayNode = old;
    try {
      reload(group);
      select(group, relayName, true);
      if (!reachable(probe(options.port)))
        throw Error("转发验证失败，已恢复原节点");
    } catch (...) {
      try {
        restore();
      } catch (...) {
        stop();
        throw Error("恢复原配置失败，已停止内核");
      }
      throw;
    }
  }
  string diagnostics(ExitChecks *exitResult = nullptr) {
    string report;
    auto check = [&](string title, auto test) {
      if (quitting)
        return;
      report += title + "　";
      try {
        report += test();
      } catch (const HttpError &e) {
        report += "HTTP " + to_string(e.status);
      } catch (const TransportError &e) {
        report += e.what();
      } catch (const exception &) {
        report += "检查失败";
      }
      report += "\n";
    };
    check("网关列表", [&] {
      auto j = parse(loadCos(cos));
      auto hosts = field(j.get(), "hosts");
      return json_object_is_type(hosts, json_type_array) &&
                     json_object_array_length(hosts)
                 ? "可用"
                 : "列表为空或格式不符";
    });
    check("服务网关", [&] {
      if (host.empty())
        return "尚未选择，请重选网关";
      auto j = parse(
          send(host + "/api/v1/guest/comm/config", "GET", "", "", "FlClash")
              .data);
      return json_object_is_type(field(j.get(), "data"), json_type_object)
                 ? "可用"
                 : "响应异常";
    });
    check("本地订阅", [&] {
      if (!fs::exists(raw))
        return "尚未下载";
      runtimeYaml(readFile(raw), options, secret);
      return "格式正常";
    });
    check("内核控制器", [&] {
      if (!pid)
        return "未运行";
      auto j = api("/configs");
      return num(j.get(), "mixed-port") == options.port ? "端口配置正常"
                                                        : "端口不一致";
    });
    if (pid) {
      auto results = checkNetwork(options.port);
      if (exitResult) *exitResult = results;
      report += "混合端口 · Google　" + results.first +
                "\n混合端口 · Cloudflare　" + results.second + "\n";
      if (!relayGroup.empty() && groups.count(relayGroup) &&
          groups.at(relayGroup).current == relayName)
        report += "当前策略组使用 Windows 转发，不能据此判断订阅节点可用\n";
      if (!reachable(results))
        report += "两个出站测试均失败，请在节点页测速并检查线路\n";
    } else
      report += "代理出站　未测试\n";
    return report;
  }
  void setTun(bool enabled, bool remember = true) {
    const bool started = enabled && !pid;
    if (started) startSession();
    const bool previous = preferTun;
    auto next = options;
    next.tun = enabled;
    if (remember) preferTun = enabled;
    try {
      apply(next); // verifies the loaded config and commits preferences together
    } catch (...) {
      preferTun = previous;
      if (started) stop();
      throw;
    }
  }
  void start(bool prepared = false) {
    if (pid)
      return;
    // GTK can poll the queue while the worker starts a new process.
    atomic_store(&coreLog, make_shared<CoreLog>());
    if (!prepared)
      apply(options);
    Catalog catalog;
    auto rendered = options;
    rendered.provider.clear();
    rendered.overrides.reset();
    runtimeYaml(readFile(run), rendered, secret, {}, &catalog);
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
    int logs[2];
    if (pipe2(logs, O_CLOEXEC)) throw Error("创建日志管道失败");
    auto parent = getpid();
    pid = fork();
    if (!pid) {
      prctl(PR_SET_PDEATHSIG, SIGTERM);
      if (getppid() != parent)
        _exit(1);
      int fd = logs[1];
      dup2(fd, 1);
      dup2(fd, 2);
      execl(binary.c_str(), binary.c_str(), "-d", data.c_str(), "-f",
            run.c_str(), nullptr);
      _exit(127);
    }
    close(logs[1]);
    if (pid > 0) {
      try { logReader = thread(&CoreLog::drain, coreLog, logs[0], ref(logArchive)); }
      catch (...) { close(logs[0]); stop(); throw; }
    }
    if (pid < 0) {
      close(logs[0]);
      pid = 0;
      throw Error("无法创建内核进程");
    }
    // Check fast local starts early, retaining the full slow-start allowance.
    for (int i = 0; i < 64 && !quitting; i++) {
      usleep(min(200000, 20000 << min(i, 4)));
      if (exited())
        break;
      try {
        verifyLoaded(options, catalog);
        matched = move(catalog.matched);
        return;
      } catch (Error &) {
      }
    }
    stop();
    throw Error("内核启动失败，请检查配置和权限");
  }
  void logout() {
    ++refreshRevision;
    // Desktop restoration can fail independently of local account cleanup.
    exception_ptr restoreFailure;
    try { stop(); }
    catch (const Error &) { restoreFailure = current_exception(); }
    resumedRoute = false;
    if (automatic()) {
      options.preferOriginal = true;
      options.fallbackVersion.clear();
      options.trojanHosts = snapshotHosts(bundledEndpoints);
    }
    quality = {};
    options.provider.clear();
    options.overrides.reset();
    overrideWarning.clear();
    json_object_object_del(settings.get(), "overrides");
    atomic_store(&coreLog, make_shared<CoreLog>());
    bool incomplete = !logArchive.clear();
    // save() stages every write beside its destination, including backups.
    for (const auto &file : {cfg / "auth.json", raw, run, data / "raw_sub.yaml.previous",
                             data / "runtime_config.yaml.previous", data / "candidate.raw",
                             data / "candidate.yaml", data / "pending-update", verifiedPath,
                             historyPath}) {
      for (const auto &path : {file, fs::path(file.string() + ".new")}) {
        error_code ec;
        fs::remove(path, ec);
        if (ec) incomplete = true;
      }
    }
    jwt.clear();
    password.clear();
    email.clear();
    due = 0;
    fraction = 0;
    usedBytes = totalBytes = 0;
    expiryKnown = false;
    expires = 0;
    selectionWarning.clear();
    hasPlan = false;
    lastRefresh = 0;
    planName.clear();
    matched.clear();
    selections.clear();
    favorites.clear();
    recentNodes.clear();
    memberIds.clear();
    switchGuards.clear();
    routeAttempts = {};
    persist();
    if (incomplete) throw Error("账号文件未完全清除，请检查配置和数据目录权限");
    if (restoreFailure) rethrow_exception(restoreFailure);
  }
};
