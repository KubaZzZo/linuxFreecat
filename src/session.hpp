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
