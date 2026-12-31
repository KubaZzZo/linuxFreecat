#pragma once
#include "io.hpp"

struct Autostart {
  fs::path path =
      fs::path(g_get_user_config_dir()) / "autostart/freecat-linux.desktop";
  const string entry = "[Desktop Entry]\nType=Application\nName=FreeCat "
                       "Linux\nTryExec=/usr/bin/freecat\nExec=/usr/bin/"
                       "freecat\nTerminal=false\nIcon=freecat\n";
  bool enabled() const { return readFile(path) == entry; }
  void set(bool on) const {
    if (fs::is_symlink(path) || (fs::exists(path) && !enabled()))
      throw Error("已有自定义自启动文件，请在桌面设置中管理");
    if (on) {
      fs::create_directories(path.parent_path());
      if (fs::exists(path.string() + ".new") ||
          fs::is_symlink(path.string() + ".new"))
        throw Error("自启动临时文件已存在");
      save(path, entry);
    } else if (enabled())
      fs::remove(path);
  }
};

// BOOTTIME includes suspend. MONOTONIC excludes it and ignores wall clock
// edits.
struct ResumeDetector {
  long long previous = -1;
  bool sample(long long boot, long long running) {
    auto elapsed = boot - running;
    bool resumed = previous >= 0 && elapsed - previous >= 2000;
    previous = elapsed;
    return resumed;
  }
  bool poll() {
    timespec a{}, b{};
    if (clock_gettime(CLOCK_BOOTTIME, &a) || clock_gettime(CLOCK_MONOTONIC, &b))
      return false;
    return sample(a.tv_sec * 1000LL + a.tv_nsec / 1000000,
                  b.tv_sec * 1000LL + b.tv_nsec / 1000000);
  }
};

// All deadlines are monotonic seconds. Only the GTK thread owns these timers.
struct RouteWatch {
  static constexpr int confirmSeconds = 3;
  string node;
  unsigned long generation = 0;
  long long next = 0;
  bool confirming = false;
  int primaryFailure = 0;
  void track(const string &current, unsigned long version, long long now) {
    if (current == node && version == generation) return;
    node = current;
    generation = version;
    next = now + 60;
    confirming = false;
  }
  bool result(bool healthy, long long now) {
    bool failover = !healthy && confirming;
    confirming = !healthy && !failover;
    next = now + (confirming ? confirmSeconds : 60);
    return failover;
  }
};

struct Reconnect {
  bool tun = false, desktop = false;
  long long next = 0;
  unsigned attempts = 0;
  bool pending() const { return tun || desktop; }
  void retry(long long now) {
    constexpr int delays[] = {3, 10, 30, 60};
    next = now + delays[min(attempts, 3u)];
    if (attempts < 3) ++attempts;
  }
};

struct NetworkChange {
  long long due = 0;
  void signal(long long now) { due = now + 3; }
  bool poll(long long now) {
    if (!due || now < due) return false;
    due = 0;
    return true;
  }
};

struct SwitchGuard {
  string previous;
  long long until = 0;
  void switched(const string &from, long long now) {
    previous = from;
    until = now + 120;
  }
  int penalty(const string &name, long long now) const {
    return now < until && name == previous ? 15 : 0;
  }
};
