#pragma once
#include "io.hpp"
#include <mutex>
#include <maxminddb.h>
mutex componentFiles;

const map<string, string> geoNames = {{"geoip.dat", "GeoIP.dat"},
                                      {"geoip.metadb", "geoip.metadb"},
                                      {"geosite.dat", "GeoSite.dat"},
                                      {"GeoLite2-ASN.mmdb", "ASN.mmdb"}};
const string geoUrl =
    "https://github.com/MetaCubeX/meta-rules-dat/releases/download/latest/";
#ifdef __aarch64__
const string architecture = "arm64";
#else
const string architecture = "amd64-v1";
#endif

string sha(const string &bytes) {
  auto sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256,
                                         (guchar *)bytes.data(), bytes.size());
  string result = sum;
  g_free(sum);
  return result;
}
string digest(string text) {
  auto hash = text.substr(0, 64);
  if (hash.size() != 64 ||
      hash.find_first_not_of("0123456789abcdef") != string::npos)
    throw Error("缺少有效的 SHA-256");
  return hash;
}
struct Release {
  string tag, url, hash;
};
Release releaseInfo(const string &body) {
  auto j = parse(body);
  string tag = val(j.get(), "tag_name");
  auto assets = field(j.get(), "assets");
  if (tag.empty() || tag[0] != 'v' ||
      tag.find_first_not_of("v0123456789.") != string::npos ||
      !json_object_is_type(assets, json_type_array))
    throw Error("内核发布记录无效");
  string file = "mihomo-linux-" + architecture + "-" + tag + ".gz";
  for (size_t i = 0; i < json_object_array_length(assets); i++) {
    auto a = json_object_array_get_idx(assets, i);
    if (val(a, "name") != file)
      continue;
    auto sum = val(a, "digest");
    if (sum.size() != 71 || sum.rfind("sha256:", 0) != 0)
      break;
    return {tag,
            "https://github.com/MetaCubeX/mihomo/releases/download/" + tag +
                "/" + file,
            digest(sum.substr(7))};
  }
  throw Error("没有匹配的内核或发布摘要");
}
string download(string url, int port) {
  auto fetch = [&](int p) {
    return request(url, "GET", "", "", true, "FreeCat-Linux", p).data;
  };
  if (port) {
    try {
      return fetch(port);
    } catch (HttpError &) {
      throw;
    } catch (Error &) {
      if (quitting)
        throw;
    }
  }
  return fetch(0);
}
using Fetch = function<string(string)>;
void verified(fs::path dest, const string &bytes, const string &hash) {
  if (sha(bytes) != hash)
    throw Error("校验失败 · " + dest.filename().string());
  save(dest, bytes);
}
bool geoCached(const fs::path &dest) {
  if (!fs::is_regular_file(dest) || fs::file_size(dest) <= 1024 ||
      fs::file_size(dest) > (128u << 20)) return false;
  auto receipt = dest.string() + ".sha256";
  if (fs::is_regular_file(receipt))
    return fs::file_size(receipt) == 64 && sha(readFile(dest)) == readFile(receipt);
  // Older installations and offline imports have no download receipt.
  if (dest.extension() != ".dat") {
    MMDB_s db{};
    if (MMDB_open(dest.c_str(), MMDB_MODE_MMAP, &db) != MMDB_SUCCESS) return false;
    MMDB_close(&db);
    return true;
  }
  // Both DAT formats are protobuf lists of length-delimited entries.
  auto bytes = readFile(dest);
  size_t pos = 0;
  while (pos < bytes.size()) {
    if (bytes[pos++] != 0x0a) return false;
    size_t length = 0;
    for (unsigned shift = 0;; shift += 7) {
      if (pos == bytes.size() || shift >= 28) return false;
      unsigned char b = bytes[pos++];
      length |= size_t(b & 127) << shift;
      if (!(b & 128)) break;
    }
    if (!length || length > bytes.size() - pos || bytes[pos] != 0x0a) return false;
    pos += length;
  }
  return !bytes.empty();
}
// Only required files block startup. The UI fills the rest after connection.
void prepareGeo(const fs::path &dir, const set<string> &required, const Fetch &get) {
  for (auto &name : required) {
    auto dest = dir / geoNames.at(name);
    if (geoCached(dest))
      continue;
    try {
      auto hash = digest(get(geoUrl + name + ".sha256sum"));
      auto bytes = get(geoUrl + name);
      if (bytes.size() <= 1024) throw Error("文件不完整");
      verified(dest, bytes, hash);
      save(dest.string() + ".sha256", hash);
    } catch (const Error &e) {
      throw Error("下载规则库 " + dest.filename().string() + " 失败 · " + e.what());
    }
  }
}
// The staging directory shares a filesystem with the active components.
void commitFiles(fs::path dir, fs::path stage, vector<string> files) {
  vector<string> done;
  try {
    for (auto &name : files) {
      if (fs::exists(dir / name))
        fs::create_hard_link(dir / name, stage / (name + ".old"));
      fs::rename(stage / name, dir / name);
      done.push_back(name);
    }
  } catch (...) {
    for (auto &name : done) {
      auto backup = stage / (name + ".old");
      if (fs::exists(backup))
        fs::rename(backup, dir / name);
      else
        fs::remove(dir / name);
    }
    throw;
  }
}
string updateComponents(fs::path dir, bool kernel, Fetch get) {
  auto pattern = (dir / ".update-XXXXXX").string();
  if (!mkdtemp(pattern.data()))
    throw Error("无法创建更新目录");
  fs::path stage = pattern;
  struct Temp {
    fs::path path;
    ~Temp() {
      error_code ec;
      fs::remove_all(path, ec);
    }
  } cleanup{stage};
  vector<string> files;
  string message;
  if (kernel) {
    auto release = releaseInfo(
        get("https://api.github.com/repos/MetaCubeX/mihomo/releases/latest"));
    message = "Mihomo " + release.tag;
    auto target = dir / "mihomo";
    if (!fs::exists(target) || readFile(dir / "managed.sha256") !=
                                   release.hash + " " + sha(readFile(target))) {
      auto gz = stage / "mihomo.gz";
      verified(gz, get(release.url), release.hash);
      command({"gzip", "-d", gz.string()});
      auto exe = stage / "mihomo";
      fs::permissions(exe, fs::perms::owner_all);
      if (command({exe, "-v"}).find(release.tag) == string::npos)
        throw Error("内核版本校验失败");
      if (fs::exists(dir / "runtime_config.yaml"))
        command({exe, "-t", "-d", dir, "-f", dir / "runtime_config.yaml"});
      save(stage / "managed.sha256", release.hash + " " + sha(readFile(exe)));
      files = {"mihomo", "managed.sha256"};
    }
  } else {
    message = "Geo 规则库";
    for (auto &[name, localName] : geoNames) {
      auto sum = digest(get(geoUrl + name + ".sha256sum"));
      if (!fs::exists(dir / localName) || sha(readFile(dir / localName)) != sum) {
        verified(stage / localName, get(geoUrl + name), sum);
        files.push_back(localName);
      }
      auto receipt = localName + ".sha256";
      if (readFile(dir / receipt) != sum) {
        save(stage / receipt, sum);
        files.push_back(receipt);
      }
    }
  }
  if (quitting)
    throw Error("已取消");
  lock_guard<mutex> guard(componentFiles);
  commitFiles(dir, stage, files);
  if (kernel && !files.empty())
    return message + " 已更新，下次启动生效。新文件需重新授权 cap_net_admin 才能使用 TUN";
  return message +
         (files.empty() ? " 已是最新" : " 已更新，下次启动内核时生效");
}
