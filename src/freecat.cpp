#include "client.hpp"
#include "exit-probe.hpp"
#include "theme.hpp"
#include "presentation.hpp"
#include "traffic.hpp"
#include <cmath>
#include <condition_variable>
#include <deque>
#include <utility>
#include <libayatana-appindicator/app-indicator.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif

// Ayatana falls back to GtkStatusIcon when the D-Bus watcher is absent.
// Its X11 tray image does not exist on Wayland, even during shell startup.
GType trayIndicatorType() {
#ifdef GDK_WINDOWING_WAYLAND
  if (GDK_IS_WAYLAND_DISPLAY(gdk_display_get_default())) {
    static GType type = g_type_register_static_simple(
        APP_INDICATOR_TYPE, "FreeCatWaylandIndicator", sizeof(AppIndicatorClass),
        [](gpointer klass, gpointer) {
          APP_INDICATOR_CLASS(klass)->fallback = [](AppIndicator *) -> GtkStatusIcon * {
            return nullptr;
          };
        }, sizeof(AppIndicator), nullptr, GTypeFlags(0));
    return type;
  }
#endif
  return APP_INDICATOR_TYPE;
}

using W = GtkWidget *;
using Action = function<void()>;
W box(W parent, bool horizontal = false, int gap = 12) {
  auto w = gtk_box_new(
      horizontal ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, gap);
  if (parent)
    gtk_box_pack_start(GTK_BOX(parent), w, false, false, 0);
  return w;
}
W add(W parent, W w, bool fill = false) {
  gtk_box_pack_start(GTK_BOX(parent), w, fill, fill, 0);
  return w;
}
W style(W w, const char *name) {
  gtk_style_context_add_class(gtk_widget_get_style_context(w), name);
  return w;
}
W label(W parent, string s, bool fill = false) {
  W w = add(parent, gtk_label_new(s.c_str()), fill);
  gtk_label_set_xalign(GTK_LABEL(w), 0);
  gtk_label_set_ellipsize(GTK_LABEL(w), PANGO_ELLIPSIZE_END);
  return w;
}
void caption(W w, const string &s) {
  gtk_label_set_text(GTK_LABEL(w), s.c_str());
}
void listen(W w, const char *event, Action f) {
  g_signal_connect_data(
      w, event,
      G_CALLBACK(+[](W, gpointer p) { (*static_cast<Action *>(p))(); }),
      new Action(move(f)),
      +[](gpointer p, GClosure *) { delete static_cast<Action *>(p); },
      GConnectFlags(0));
}
W button(W parent, const char *text, Action f, bool fill = false) {
  W w = add(parent, gtk_button_new_with_label(text), fill);
  listen(w, "clicked", move(f));
  return w;
}
string selected(W combo) {
  if (auto id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo))) return id;
  auto s = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo));
  string r = s ? s : "";
  g_free(s);
  return r;
}
void fitCombo(W combo) {
  auto cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(combo));
  if (cells)
    g_object_set(cells->data, "ellipsize", PANGO_ELLIPSIZE_END,
                 "max-width-chars", 16, nullptr);
  g_list_free(cells);
}
void choices(W w, vector<string> names, string current, bool routes = false) {
  gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(w));
  int idx = 0, i = 0;
  for (auto &s : names) {
    if (s == current)
      idx = i;
    if (routes)
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(w), s.c_str(), ui::routeLabel(s).text().c_str());
    else
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(w), s.c_str());
    i++;
  }
  gtk_combo_box_set_active(GTK_COMBO_BOX(w), names.empty() ? -1 : idx);
}
bool checked(W w) {
  return GTK_IS_SWITCH(w) ? gtk_switch_get_active(GTK_SWITCH(w))
                          : gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w));
}

void mark(W w, const char *k, bool on) {
  auto ctx = gtk_widget_get_style_context(w);
  if (on)
    gtk_style_context_add_class(ctx, k);
  else
    gtk_style_context_remove_class(ctx, k);
}
W fixed(W parent, string s, const char *k = "") {
  auto w = add(parent, gtk_label_new(s.c_str()));
  if (*k)
    style(w, k);
  return w;
}
void tone(W w, string name) {
  for (auto k : {"good", "warn", "bad", "accent"})
    mark(w, k, k == name);
}
string quality(int n) {
  return n == -2             ? "bad"
         : n < 0             ? ""
         : n == 0 || n > 400 ? "bad"
         : n >= 150          ? "warn"
                             : "good";
}
string delayText(int n) {
  return n == -2  ? "不可用"
         : n < 0  ? "未测速"
         : n == 0 ? "不可用"
                  : to_string(n) + " ms";
}
string amount(double v) {
  char buf[64];
  bool large = v >= 1073741824;
  snprintf(buf, sizeof buf, "%.2f %s", v / (large ? 1073741824. : 1048576.),
           large ? "GiB" : "MiB");
  return buf;
}
string maskEmail(const string &email) {
  auto at = email.find('@');
  if (email.empty()) return {};
  if (at == string::npos) return "****";
  auto start = email.c_str();
  auto count = g_utf8_strlen(start, at);
  auto head = g_utf8_offset_to_pointer(start, count >= 6 ? 3 : count > 1 ? 1 : 0);
  auto tail = g_utf8_offset_to_pointer(start, count >= 6 ? count - 2 : count);
  return string(start, head - start) + "****" + tail;
}
string fold(string s) {
  auto t = g_utf8_casefold(s.c_str(), -1);
  string r = t ? t : "";
  g_free(t);
  return r;
}
string entry(W w) { return gtk_entry_get_text(GTK_ENTRY(w)); }
W input(W p, string hint, bool fill = false) {
  auto w = add(p, gtk_entry_new(), fill);
  gtk_entry_set_placeholder_text(GTK_ENTRY(w), hint.c_str());
  gtk_entry_set_width_chars(GTK_ENTRY(w), fill ? 6 : 12);
  return w;
}
W searchInput(W parent, const char *hint, const string &description, int width = 6) {
  auto field = add(parent, gtk_search_entry_new(), true);
  gtk_entry_set_placeholder_text(GTK_ENTRY(field), hint);
  gtk_entry_set_width_chars(GTK_ENTRY(field), width);
  atk_object_set_name(gtk_widget_get_accessible(field), hint);
  gtk_widget_set_tooltip_text(field, (description + " · Ctrl+F 搜索 · Esc 清除").c_str());
  listen(field, "stop-search", [field] { gtk_entry_set_text(GTK_ENTRY(field), ""); });
  return field;
}
W card(W p) { return style(box(p, false, 10), "card"); }
void line(W p) {
  style(add(p, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL)), "divider");
}
W row(W p, string title, string desc = "") {
  auto r = box(p, true, 10);
  auto b = add(r, box(nullptr, false, 3), true);
  label(b, title);
  if (!desc.empty())
    style(label(b, desc), "small");
  return r;
}
void copyText(string s) {
  auto clip = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_set_text(clip, s.c_str(), -1);
  gtk_clipboard_store(clip);
}
W sw(W p, Action f) {
  auto w = add(p, gtk_switch_new());
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  g_signal_connect_data(
      w, "state-set",
      G_CALLBACK(+[](GtkSwitch *, gboolean, gpointer p) -> gboolean {
        (*static_cast<Action *>(p))();
        return TRUE;
      }),
      new Action(move(f)),
      +[](gpointer p, GClosure *) { delete static_cast<Action *>(p); },
      GConnectFlags(0));
  return w;
}
void switchState(W w, bool on) {
  g_object_set_data(G_OBJECT(w), "syncing", GINT_TO_POINTER(1));
  gtk_switch_set_state(GTK_SWITCH(w), on);
  gtk_switch_set_active(GTK_SWITCH(w), on);
  g_object_set_data(G_OBJECT(w), "syncing", nullptr);
}
W optionSwitch(W p, bool initial, function<void(bool)> f) {
  auto w = add(p, gtk_switch_new());
  switchState(w, initial);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  g_signal_connect_data(
      w, "state-set",
      G_CALLBACK(+[](GtkSwitch *w, gboolean next, gpointer p) -> gboolean {
        if (!g_object_get_data(G_OBJECT(w), "syncing"))
          (*static_cast<function<void(bool)> *>(p))(next);
        // A failed save restores the old active value. Suppress GTK's default commit then.
        return gtk_switch_get_active(w) != next;
      }), new function<void(bool)>(move(f)),
      +[](gpointer p, GClosure *) { delete static_cast<function<void(bool)> *>(p); },
      GConnectFlags(0));
  return w;
}
#include "override-editor.hpp"

// Keep the thread which forks Mihomo alive for PR_SET_PDEATHSIG.
class Worker {
  mutex lock;
  condition_variable cv;
  packaged_task<void()> pending;
  Action completion;
  bool done = false;
  thread runner;

public:
  Worker()
      : runner([this] {
          unique_lock<mutex> guard(lock);
          for (;;) {
            cv.wait(guard, [this] { return done || pending.valid(); });
            if (!pending.valid())
              return;
            auto task = move(pending);
            auto notify = move(completion);
            guard.unlock();
            task();
            // The future is ready even if the action threw.
            notify();
            guard.lock();
          }
        }) {}
  future<void> submit(Action fn, Action notify) {
    lock_guard<mutex> guard(lock);
    pending = packaged_task<void()>(move(fn));
    completion = move(notify);
    cv.notify_one();
    return pending.get_future();
  }
  ~Worker() {
    {
      lock_guard<mutex> guard(lock);
      done = true;
    }
    cv.notify_one();
    runner.join();
  }
};

struct Window {
  Worker worker;
  // Queued GTK callbacks may outlive the window. Only GTK dereferences it.
  shared_ptr<Window *> lifetime = make_shared<Window *>(this);
  using WindowRef = weak_ptr<Window *>;
  unsigned tickInterval() const {
    return gtk_widget_get_visible(win) ? 40 : 250;
  }
  void scheduleTick() {
    scheduledInterval = tickInterval();
    g_timeout_add(scheduledInterval, +[](gpointer data) -> gboolean {
      auto ref = static_cast<WindowRef *>(data);
      if (auto owner = ref->lock()) {
        auto window = *owner;
        window->tick();
        if (window->scheduledInterval == window->tickInterval()) return G_SOURCE_CONTINUE;
        window->scheduleTick();
      }
      delete ref;
      return G_SOURCE_REMOVE;
    }, new WindowRef(lifetime));
  }
  unsigned scheduledInterval = 0;
  AppIndicator *indicator = nullptr;
  W trayButton, trayToggle, trayConnect, trayState, closeToTray, trayNode, trayPick;
  bool trayReady = false;
  void present() {
    gtk_window_present(GTK_WINDOW(win));
    if (page == 3 && !checked(pause)) showLogs();
    gtk_menu_item_set_label(GTK_MENU_ITEM(trayToggle), "隐藏窗口");
  }
  void toggleWindow() {
    if (!gtk_widget_get_visible(win)) {
      present();
      return;
    }
    if (trayReady) {
      gtk_widget_hide(win);
      gtk_menu_item_set_label(GTK_MENU_ITEM(trayToggle), "显示窗口");
    } else
      gtk_window_iconify(GTK_WINDOW(win));
  }
  void setupTray(W brand) {
    trayButton = style(add(brand, gtk_button_new()), "flat");
    gtk_container_add(GTK_CONTAINER(trayButton), ui::icon(ui::Icon::Tray, 16));
    listen(trayButton, "clicked", [this] { toggleWindow(); });
    gtk_widget_set_tooltip_text(trayButton, "最小化；托盘可用时隐藏到托盘");
    atk_object_set_name(gtk_widget_get_accessible(trayButton), "收起");
    auto menu = gtk_menu_new();
    auto item = [menu](const char *title, Action action) {
      auto w = gtk_menu_item_new_with_label(title);
      gtk_menu_shell_append(GTK_MENU_SHELL(menu), w);
      listen(w, "activate", move(action));
      return w;
    };
    trayState = item("FreeCat", [] {});
    gtk_widget_set_sensitive(trayState, false);
    trayNode = item("当前线路", [] {});
    gtk_widget_set_sensitive(trayNode, false);
    trayToggle = item("隐藏窗口", [this] { toggleWindow(); });
    trayConnect = item("一键连接", [this] { connectAction(); });
    trayPick = item("重新优选", [this] {
      if (!job.valid() && canPick()) gtk_button_clicked(GTK_BUTTON(retryRoute));
    });
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    item("退出自由猫", [] { quitting = true; });
    gtk_widget_show_all(menu);
    indicator = APP_INDICATOR(
        g_object_new(trayIndicatorType(), "id", "freecat-linux", "category",
                     "ApplicationStatus", "icon-name", "freecat", nullptr));
    app_indicator_set_title(indicator, "自由猫 FreeCat");
    g_signal_connect(
        indicator, APP_INDICATOR_SIGNAL_CONNECTION_CHANGED,
        G_CALLBACK(+[](AppIndicator *, gboolean ready, gpointer data) {
          auto self = static_cast<Window *>(data);
          self->trayReady = ready;
          gtk_widget_set_tooltip_text(self->trayButton,
                                      ready ? "收至托盘" : "最小化到任务栏");
          if (!ready && !gtk_widget_get_visible(self->win))
            self->present();
        }),
        this);
    app_indicator_set_menu(indicator, GTK_MENU(menu));
    app_indicator_set_status(indicator, APP_INDICATOR_STATUS_ACTIVE);
  }
  ~Window() {
    g_signal_handlers_disconnect_by_data(gtk_settings_get_default(), this);
    g_signal_handlers_disconnect_by_data(g_network_monitor_get_default(), this);
    if (indicator) {
      g_signal_handlers_disconnect_by_data(indicator, this);
      app_indicator_set_status(indicator, APP_INDICATOR_STATUS_PASSIVE);
      g_object_unref(indicator);
    }
  }
  W quick, chart, chartUp, chartDown;
  Traffic traffic;
  pid_t sampling = 0;
  bool connected() const {
    return client.desktop.active || (client.pid && client.options.tun);
  }
  void connectAction() {
    if (job.valid() || quitting)
      return;
    if (reconnect.pending()) {
      reconnect = {};
      render();
      toast("已取消自动重连");
      return;
    }
    if (client.jwt.empty()) {
      present();
      switchPage(0);
      gtk_widget_grab_focus(email);
      return;
    }
    if (connected()) {
      work("断开连接", [this] { client.stop(); });
      return;
    }
    work("一键连接", [this] { client.connectPreferred(); });
  }
  Client client;
  ResumeDetector resume;
  NetworkChange network;
  bool offline = false;
  Reconnect reconnect;
  RouteWatch watch;
  future<int> routeTest;
  bool staleRouteTest = false, recovering = false;
  long long lastRouteScan = -1;
  static long long monotonicSeconds() { return g_get_monotonic_time() / G_USEC_PER_SEC; }
  void monitorRoute(long long now) {
    if (network.poll(now)) {
      staleRouteTest = true;
      watch = {};
      if (!offline && reconnect.pending()) reconnect.next = now;
      if (client.pid && connected()) {
        if (offline) {
          displayConnection();
          log("网络暂时不可用，等待恢复", "WARN");
        } else {
          log("网络已变化，重新检查出站和当前线路");
          checkConnection();
          watch.track(client.watchedNode(), client.generation, now);
          watch.next = now;
        }
      }
    }
    if (network.due || offline) return;
    if (reconnect.pending()) {
      if (now != lastCountdown) {
        lastCountdown = now;
        displayConnection();
      }
      if (client.pid || client.jwt.empty() || !client.automatic() ||
          client.options.mode == "direct" || !client.relayGroup.empty()) {
        reconnect = {};
        render();
        return;
      }
      if (now >= reconnect.next) {
        auto previous = reconnect;
        recovering = true;
        work("自动重连", [this, previous] {
          client.connectProxy(previous.tun, previous.desktop);
        });
      }
      return;
    }
    // Watch deadlines use whole seconds. Rescan immediately after a job
    // or when a probe finishes, even within the same second.
    if (lastRouteScan == now && watch.generation == client.generation &&
        (!routeTest.valid() || routeTest.wait_for(0ms) != future_status::ready))
      return;
    lastRouteScan = now;
    auto node = client.watchedNode();
    if (node != watch.node || watch.generation != client.generation) {
      watch.track(node, client.generation, now);
      staleRouteTest = true;
    }
    if (routeTest.valid()) {
      if (routeTest.wait_for(0ms) != future_status::ready) return;
      int delay = 0;
      try { delay = routeTest.get(); }
      catch (const Error &e) {
        if (!staleRouteTest && !node.empty()) {
          watch.next = now + 10;
          log(string("测速控制器请求失败，10 秒后重试 · ") + e.what(), "WARN");
        }
        return;
      }
      if (staleRouteTest || node.empty()) return;
      int target = watch.confirming ? 1 : 0;
      Client::Measurements sample{{node, delay}};
      sample.targets[target][node] = delay;
      auto [level, message] = sample.report(target, client.options.net);
      log("线路检测 · " + message, level);
      if (watch.confirming) sample.targets[0][node] = watch.primaryFailure;
      if (watch.confirming || delay > 0) {
        client.recordDelays(sample);
        resizePending = true;
      } else watch.primaryFailure = delay;
      if (watch.result(delay > 0, now)) {
        recovering = true;
        work("节点连续两次检测失败，重新选线", [this] { client.autoPick(true, true); });
      } else if (delay <= 0)
        log("节点检测失败，" + to_string(RouteWatch::confirmSeconds) + " 秒后更换测速地址复查", "WARN");
      return;
    }
    if (node.empty() || testNodes.count(node) || now < watch.next) return;
    staleRouteTest = false;
    auto provider = [this](const string &name) {
      auto it = client.providerByNode.find(name);
      return it == client.providerByNode.end() ? string{} : it->second;
    };
    routeTest = async(launch::async, Client::routeDelay, client.secret, node,
                      watch.confirming ? 1 : 0, client.options.net, provider);
  }
  W atLogin, autoConnect, diagnose, diagnosis;
  W relayBox, relayButton, exitStatus, autoRoute, retryRoute;
  future<Client::ExitChecks> exitTest;
  unsigned long exitGeneration = 0;
  string exitMode;
  bool exitPending = false;
  W recheck, exitDiagnose, exitPick, reconnectNow, overviewDiagnosis;
  bool diagnosingOverview = false;
  Client::ExitChecks lastExit;
  long long lastCountdown = -1;
  bool canPick() const {
    if (!client.pid || !client.automatic() || client.matched.empty() ||
        client.options.mode == "direct" || !client.relayGroup.empty()) return false;
    try { return !client.routeGroup(client.options.mode, client.matched).empty(); }
    catch (const Error &) { return false; }
  }
  void displayConnection(bool connecting = false) {
    bool enabled = connected() && client.pid;
    bool waiting = reconnect.pending() && !connecting;
    bool checking = lastExit.first.empty();
    bool both = lastExit.first == "通过" && lastExit.second == "通过";
    bool partial = Client::reachable(lastExit) && !both;
    bool problem = enabled && !connecting && (offline || (!checking && !both));
    string state = connecting ? "正在连接" : waiting ? "等待重连" :
        !client.pid && client.desktop.active ? "代理待恢复" :
        !enabled ? "未连接" : offline ? "网络不可用" : checking ? "检测出站中" :
        both ? "出站正常" : partial ? "部分出站异常" : "出站异常";
    string transport = !client.pid ? "内核已停止" :
        client.options.tun && client.desktop.active ? "TUN + 系统代理" :
        client.options.tun ? "TUN" : client.desktop.active ? "系统代理" : "内核运行中";
    string color = connecting ? "accent" : waiting || offline || partial ? "warn" :
        !enabled ? (client.desktop.active ? "bad" : "") : checking ? "accent" : both ? "good" : "bad";
    string detail = transport + " · " + state;
    if (waiting) detail = offline ? "网络恢复后重连" : "将在 " +
        to_string(max(0LL, reconnect.next - monotonicSeconds())) + " 秒后重连";
    if (problem && !offline) detail = state + " · " + (partial ?
        (lastExit.first == "通过" ? "Cloudflare 未通过" : "Google 未通过") : "两个测试均失败");
    caption(kernel, "●  " + state);
    tone(kernel, color);
    gtk_widget_set_tooltip_text(kernel, detail.c_str());
    gtk_menu_item_set_label(GTK_MENU_ITEM(trayState), ("自由猫 · " + state + " · " + transport).c_str());
    caption(exitStatus, detail);
    tone(exitStatus, color);
    string tip = checking ? detail : "混合端口 · Google " + lastExit.first + " · Cloudflare " + lastExit.second +
        "。仅反映这两个地址在当前规则下的连通性。";
    gtk_widget_set_tooltip_text(exitStatus, tip.c_str());
    gtk_widget_set_visible(recheck, enabled && !connecting && !waiting);
    gtk_widget_set_sensitive(recheck, !checking && !job.valid());
    gtk_widget_set_visible(exitDiagnose, problem);
    gtk_widget_set_visible(exitPick, problem && canPick());
    gtk_widget_set_visible(reconnectNow, waiting && !offline);
  }
  void checkConnection() {
    gtk_widget_hide(overviewDiagnosis);
    lastExit = {};
    exitPending = connected() && client.pid;
    displayConnection();
  }
  void finishConnectionCheck() {
    if (exitTest.valid() && exitTest.wait_for(0ms) == future_status::ready) {
      auto result = exitTest.get();
      if (!exitPending && connected() && client.pid &&
          exitGeneration == client.generation &&
          exitMode == client.options.mode) {
        bool ok = Client::reachable(result);
        string msg = "混合端口出站 · Google " + result.first +
                     " · Cloudflare " + result.second;
        lastExit = result;
        displayConnection();
        log(msg, result.first == "通过" && result.second == "通过" ? "INFO" : "WARN");
        if (!ok)
          toast("两个出站测试均失败，请检查节点或运行网络诊断", "WARN");
      }
    }
    if (exitPending && !exitTest.valid() && client.pid && connected()) {
      exitPending = false;
      exitGeneration = client.generation;
      exitMode = client.options.mode;
      exitTest =
          async(launch::async, Client::checkNetwork, client.options.port);
    }
  }
  string diagnosticResult;
  Client::ExitChecks diagnosticExit;
  W panel, win, mainBox, stack, top, title, status, spinner, login, email,
      password, gateway, logout, account, quota, usage, expiry, stamp,
      refreshBtn, power, system, tun, cap, portBtn, current, ping, modeTag,
      kernel, up, down;
  W group, search, sortBy, grid, batch, empty, emptyAction, emptyText;
  W routeStrip, routeName, routeLatency, routeAction, filters, nodeScroll;
  W nodeFilters[6], chooseNode, currentTitle;
  int nodeFilter = 0;
  W settingsStack, tunCheck, port, lan, cos, hosts, agent, capDetail, autoUpdate, tunPreference;
  W overrideSummary, overrideButton;
  W openaiNode, openaiButton, openaiSwitch, openaiStatus;
  string openaiResult;
  bool openaiFailed = false;
  long long nextOpenAI = 0;
  W probeNode, probeButton, probeHint, probeScope, probeState, probeWeb, probeDns;
  unsigned long probeGeneration = 0;
  string probeSelection;
  exitProbe::Result probeResult;
  W themeButtons[3];
  const string themeNames[3] = {"跟随系统", "浅色", "深色"};
  W logView, filter, level, pause, logScroll;
  W nav[5], modes[3], closeOldToggle;
  string pages[5] = {"概览", "节点", "设置", "日志", "连接"};
  string ids[3] = {"rule", "global", "direct"},
         modeNames[3] = {"规则", "全局", "直连"};
  int page = 0, columns = 2;
  deque<pair<string, string>> logs;
  string displayedLogs;
  bool hadSession = false;
  bool accountRevealed = false;
  GtkCssProvider *css = gtk_css_provider_new();
  bool drawing = false, capable = false;
  string nodeRenderKey;
  time_t clearAt = 0, next = 0;
  atomic<int> phase{0};
  string operation;
  W updates, updateStatus;
  future<string> components;
  bool updatingCore = false;
  time_t retryAfter[2] = {};
  time_t nextUpdatePoll = 0;
  void update(bool core) {
    if (components.valid() || job.valid() || quitting)
      return;
    updatingCore = core;
    gtk_widget_set_sensitive(updates, false);
    caption(updateStatus, core ? "正在检查 Mihomo…" : "正在检查四个 Geo 文件…");
    components =
        async(launch::async, [dir = client.data, core,
                              port = client.pid ? client.options.port : 0] {
          return updateComponents(
              dir, core, [port](string url) { return download(url, port); });
        });
  }
  void checkUpdates() {
    if (components.valid()) {
      if (components.wait_for(0ms) != future_status::ready)
        return;
      gtk_widget_set_sensitive(updates, true);
      try {
        auto msg = components.get();
        save(client.data / (updatingCore ? "core.checked" : "geo.checked"),
             to_string(time(nullptr)));
        caption(updateStatus, msg);
        toast(msg);
        gtk_widget_set_tooltip_text(updateStatus, msg.c_str());
      } catch (exception &e) {
        retryAfter[updatingCore] = time(nullptr) + 3600;
        caption(updateStatus, string(updatingCore ? "内核" : "规则库") +
                                  "更新失败 · " + e.what());
        gtk_widget_set_tooltip_text(updateStatus, e.what());
        toast(e.what(), "ERROR");
      }
      return;
    }
    if (client.interval && time(nullptr) >= nextUpdatePoll) {
      nextUpdatePoll = time(nullptr) + 60;
      for (bool core : {true, false}) {
        auto last = atoll(
            readFile(client.data / (core ? "core.checked" : "geo.checked"))
                .c_str());
        if (time(nullptr) >= retryAfter[core] &&
            time(nullptr) - last >= client.interval * 86400LL) {
          update(core);
          nextUpdatePoll = 0;
          break;
        }
      }
    }
  }
  W banner, bannerText;
  future<Services> upstream;
  future<void> job;
  future<Traffic::Sample> meter;

  string logText() {
    string out, q = fold(entry(filter)), lv = selected(level);
    for (auto &[l, text] : logs)
      if ((lv == "全部" || lv == l) && (q.empty() || fold(text).find(q) != string::npos))
        out.append(text).push_back('\n');
    return out;
  }
  void showLogs() {
    auto view = GTK_TEXT_VIEW(logView);
    auto text = logText();
    if (text.empty()) text = logs.empty() ? "暂无日志" : "没有匹配的日志";
    if (text == displayedLogs) return;
    displayedLogs = move(text);
    auto buf = gtk_text_view_get_buffer(view);
    gtk_text_buffer_set_text(buf, displayedLogs.c_str(), -1);
    GtkTextIter start, end;
    gtk_text_buffer_get_start_iter(buf, &start);
    do {
      auto line = gtk_text_iter_get_line(&start);
      if (gtk_text_iter_get_chars_in_line(&start) >= 14) {
        gtk_text_buffer_get_iter_at_line_offset(buf, &end, line, 10);
        auto prefix = gtk_text_buffer_get_text(buf, &start, &end, false);
        bool timestamp = strlen(prefix) == 10 && prefix[2] == ':' && prefix[5] == ':';
        g_free(prefix);
        if (timestamp) {
          gtk_text_buffer_apply_tag_by_name(buf, "time", &start, &end);
          auto tagStart = end;
          while (!gtk_text_iter_ends_line(&end) && gtk_text_iter_get_char(&end) != ' ')
            gtk_text_iter_forward_char(&end);
          auto token = gtk_text_buffer_get_text(buf, &tagStart, &end, false);
          string severity(token);
          g_free(token);
          if (severity == "WARNING") severity = "WARN";
          if (severity == "INFO" || severity == "WARN" || severity == "ERROR")
            gtk_text_buffer_apply_tag_by_name(buf, severity.c_str(), &tagStart, &end);
        }
      }
    } while (gtk_text_iter_forward_line(&start));
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_view_scroll_to_iter(view, &end, 0, false, 0, 0);
  }
  void log(string msg, string lv = "INFO") {
    if (!safeLogLine(msg)) msg = "已过滤日志内容";
    client.logArchive.append(lv, msg);
    logs.push_back(
        {lv, dateText(time(nullptr), "%H:%M:%S") + "  " + lv + "  " + msg});
    if (logs.size() > 500)
      logs.pop_front();
    if (page == 3 && !checked(pause) && gtk_widget_get_visible(win))
      showLogs();
  }
  void toast(string msg, string lv = "INFO") {
    caption(status, msg);
    gtk_widget_set_tooltip_text(status, msg.c_str());
    tone(status, lv == "ERROR" ? "bad" : lv == "WARN" ? "warn" : "accent");
    clearAt = time(nullptr) + 6;
    log(msg, lv);
  }
  bool checkedGeo = false;
  void handleCoreExit(long long now, Reconnect previous, bool restore) {
    if (restore) {
      reconnect = previous;
      reconnect.retry(now);
      toast("内核意外退出，3 秒后自动重连", "WARN");
    } else {
      reconnect = {};
      toast("内核意外退出", "ERROR");
    }
    if (client.desktop.active) {
      work("内核退出后恢复系统代理", [this] { client.desktop.set(0); });
      return;
    }
    render();
  }
  void busy(bool active) {
    for (auto w :
         {login, panel, logout, power, quick, trayConnect, trayPick,
          gtk_stack_get_child_by_name(GTK_STACK(stack), pages[1].c_str()),
          gtk_stack_get_child_by_name(GTK_STACK(stack), pages[4].c_str()),
          gtk_stack_get_child_by_name(GTK_STACK(stack), pages[2].c_str())})
      gtk_widget_set_sensitive(w, !active);
  }
  void work(string msg, Action action) {
    if (job.valid() || quitting)
      return;
    if (page == 1 && client.groups.empty()) {
      gtk_widget_hide(empty);
      gtk_widget_show(placeholders);
    }
    operation = msg;
    if (msg == "一键连接" || msg == "自动重连" || msg == "开启系统代理" || msg == "开启 TUN")
      displayConnection(true);
    clearAt = 0;
    caption(status, "正在" + msg + "…");
    tone(status, "accent");
    log(msg);
    gtk_spinner_start(GTK_SPINNER(spinner));
    busy(true);
    job = worker.submit(move(action), [ref = WindowRef(lifetime)] {
      g_idle_add(+[](gpointer data) -> gboolean {
        unique_ptr<WindowRef> ref(static_cast<WindowRef *>(data));
        if (auto owner = ref->lock()) {
          auto window = *owner;
          if (window->job.valid() && window->job.wait_for(0ms) == future_status::ready)
            window->tick();
        }
        return G_SOURCE_REMOVE;
      }, new WindowRef(ref));
    });
  }
  void switchPage(int p) {
    if (page == 4 && p != 4) loadingGeneration = 0;
    page = p;
    for (int i = 0; i < 5; i++)
      mark(nav[i], "active", i == page);
    if (p == 3 && !checked(pause)) showLogs();
    if (p == 4) nextConnections = 0;
    if (p == 2 && !job.valid()) permissions();
    caption(title, pages[p]);
    if (p == 1 && !job.valid())
      showNodes();
    gtk_stack_set_visible_child_name(GTK_STACK(stack), pages[p].c_str());
  }
  bool focusSearch() {
    W field = nullptr;
    switch (page) {
    case 1: field = search; break;
    case 3: field = filter; break;
    case 4: field = connectionSearch; break;
    default: return false;
    }
    if (!gtk_widget_is_sensitive(field)) return false;
    gtk_widget_grab_focus(field);
    gtk_editable_select_region(GTK_EDITABLE(field), 0, -1);
    return true;
  }
  void applyTheme() {
    auto preference = val(client.settings.get(), "theme");
    int index = preference == themeNames[1] ? 1 : preference == themeNames[2] ? 2 : 0;
    for (int i = 0; i < 3; ++i)
      mark(themeButtons[i], "active", index == i);
    gboolean prefer = false;
    gchar *name = nullptr;
    g_object_get(gtk_settings_get_default(),
                 "gtk-application-prefer-dark-theme", &prefer, "gtk-theme-name",
                 &name, nullptr);
    bool dark = index == 2 ||
                (index <= 0 && (prefer || fold(name ? name : "").find("dark") !=
                                              string::npos));
    g_free(name);
    gtk_css_provider_load_from_data(css, themeCSS(dark).c_str(), -1, nullptr);
    auto buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(logView));
    auto tag = [buf](const char *name, const char *color) {
      auto t = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buf), name);
      if (!t) t = gtk_text_buffer_create_tag(buf, name, nullptr);
      g_object_set(t, "foreground", color, nullptr);
    };
    tag("time", dark ? "#a6b1bc" : "#687887");
    tag("INFO", dark ? "#9baef8" : "#345fb5");
    tag("WARN", dark ? "#f3be67" : "#a85b00");
    tag("ERROR", dark ? "#ff928b" : "#bd3738");
  }
  int pendingMode = -1, requestedMode = -1;
  void highlightMode(int selected) {
    for (int i = 0; i < 3; i++)
      mark(modes[i], "active", i == selected);
    caption(modeTag, modeNames[selected]);
  }
  void setMode(int i) {
    if (quitting)
      return;
    if (pendingMode >= 0) {
      requestedMode = i;
      highlightMode(i);
      return;
    }
    if (job.valid() || client.options.mode == ids[i])
      return;
    pendingMode = requestedMode = i;
    highlightMode(i);
    work("切换到" + modeNames[i] + "模式",
         [this, i] { client.changeMode(ids[i]); });
    gtk_widget_set_sensitive(panel, true);
    for (auto w : {system, tun, refreshBtn, ping})
      gtk_widget_set_sensitive(w, false);
  }
  void powerAction() {
    if (client.jwt.empty()) {
      switchPage(0);
      gtk_widget_grab_focus(email);
      return;
    }
    work(client.pid ? "停止内核" : "启动内核", [this] {
      if (client.pid)
        client.stop();
      else
        client.startSession();
    });
  }
  void refresh() {
    work("刷新订阅", [this] { client.refresh(); });
  }
  void toggleTun() {
    if (drawing || job.valid())
      return;
    auto o = client.options;
    if (!o.tun) permissions();
    if (!o.tun && !capable) {
      switchPage(2);
      gtk_stack_set_visible_child_name(GTK_STACK(settingsStack), "network");
      gtk_widget_grab_focus(tunCheck);
      toast(gtk_label_get_text(GTK_LABEL(capDetail)), "WARN");
      return;
    }
    o.tun = !o.tun;
    work(o.tun ? "开启 TUN" : "关闭 TUN", [this, o] { client.setTun(o.tun); });
  }
  void permissions() {
    auto path = client.binary;
    if (path.empty())
      path =
          fs::exists(client.data / "managed.sha256") ? "" : findBin("mihomo");
    if (path.empty())
      path = client.data / "mihomo";
    auto problem = client.tunProblem(path);
    capable = problem.empty();
    caption(cap, !capable                           ? "检查权限 ›"
                 : client.pid && client.options.tun ? "运行中"
                 : client.preferTun                 ? "下次连接启用"
                                                    : "已授权");
    tone(cap, capable ? "good" : "warn");
    caption(capDetail, (capable ? "已授予 cap_net_admin" : problem) + " · " + path);
    gtk_widget_set_tooltip_text(capDetail, path.c_str());
  }
  void signIn() {
    if (job.valid())
      return;
    auto user = entry(email), pass = entry(password);
    if (user.empty() || pass.empty()) {
      toast("请填写邮箱和密码", "WARN");
      return;
    }
    gtk_entry_set_text(GTK_ENTRY(password), "");
    work("登录并同步", [this, user, pass] {
      if (client.host.empty()) {
        phase = 1;
        client.discover();
      }
      phase = 2;
      client.login(user, pass);
      phase = 3;
      client.refresh();
      phase = 4;
      client.start(true);
      if (client.autoConnect)
        client.connectPreferred();
    });
  }
  int latency(const string &n) {
    auto &d = client.delays;
    auto it = d.find(n);
    return it == d.end() ? -1 : it->second;
  }
  future<Client::Measurements> testing;
  static constexpr auto delayTip = "点击测量经此线路访问 HTTPS 204 地址的延迟，优先使用主地址";
  shared_ptr<atomic<gint64>> testDeadline;
  unsigned long testGeneration = 0;
  string testNode, testGroup;
  set<string> testNodes;
  bool ignoreHistory = false;
  void measure(string n) {
    if (job.valid() || testing.valid() || !client.pid)
      return;
    auto groupName = selected(group);
    if (n.empty() && !client.groups.count(groupName))
      return;
    auto members =
        n.empty() ? client.groups.at(groupName).names : vector<string>{};
    members.erase(remove_if(members.begin(), members.end(), subscriptionNotice), members.end());
    client.pendingBatch.insert(members.begin(), members.end());
    testNodes.clear();
    if (n.empty())
      testNodes.insert(members.begin(), members.end());
    else
      testNodes.insert(n);
    if (!watch.node.empty() && testNodes.count(watch.node))
      staleRouteTest = true;
    testGeneration = client.generation;
    testNode = n;
    testGroup = groupName;
    ignoreHistory = history.valid();
    testDeadline = make_shared<atomic<gint64>>(G_MAXINT64);
    testing = async(launch::async, [n, members = move(members), key = client.secret,
                                    net = client.options.net, providers = client.providerByNode,
                                    deadline = testDeadline] {
      return Client::probeDelay(n, members, Client::delayController(key, deadline.get()),
                                net, deadline.get(), &providers);
    });
    toast(n.empty() ? "整组测速中…" : "节点测速中…");
    resizePending = true;
  }
  void finishTest() {
    if (testing.valid() && testDeadline && (!client.pid || testGeneration != client.generation))
      *testDeadline = 0;
    if (!testing.valid() || testing.wait_for(0ms) != future_status::ready)
      return;
    bool cancelled = testDeadline && !testDeadline->load();
    testDeadline.reset();
    try {
      auto results = testing.get();
      testNodes.clear();
      if (testNode.empty()) client.finishBatch(cancelled);
      if (!cancelled && client.pid && testGeneration == client.generation) {
        int ok = 0;
        // A manual test can finish while a previous background check is pending.
        // Do not let that check replace a newer measurement or trigger failover.
        auto watched = results.find(watch.node);
        if (watched != results.end()) {
          staleRouteTest = true;
          if (watched->second > 0) watch.result(true, monotonicSeconds());
        }
        client.recordDelays(results);
        for (int target : {0, 1}) {
          if (results.targets[target].empty()) continue;
          auto [level, message] = results.report(target, client.options.net);
          log(message, level);
        }
        for (auto &[name, value] : results) ok += value > 0;
        if (testNode.empty()) {
          toast("整组测速完成 · " + to_string(ok) + " / " +
                    to_string(results.size()) + " 个可用",
                ok ? "INFO" : "WARN");
        } else {
          auto d = results.at(testNode);
          toast(d > 0 ? "节点延迟 · " + delayText(d)
                      : "两个测速地址均未成功 · " + delayText(d) +
                            "，请检查线路或更换节点",
                d > 0 ? "INFO" : "WARN");
        }
        nextHistory = time(nullptr) + 15;
      }
    } catch (const exception &e) {
      testNodes.clear();
      if (testNode.empty()) client.finishBatch(true);
      if (!cancelled && client.pid && testGeneration == client.generation)
        toast(string("测速请求失败 · ") + e.what(), "WARN");
    }
    resizePending = true;
  }
  string currentNode;
  void summary() {
    auto path = client.currentPath();
    string g = path.size() > 1 ? path.front() : "";
    string name = path.empty() ? "" : path.back();
    string chain;
    for (auto &part : path) chain += (chain.empty() ? "" : " → ") + ui::routeLabel(part).text();
    caption(currentTitle, g.empty() ? "当前线路" : "策略组 · " + ui::routeLabel(g).text() +
            (path.size() > 2 ? " → " + ui::routeLabel(path[1]).text() : ""));
    if (currentNode != name) nextHistory = 0;
    currentNode = name;
    caption(current, !client.pid    ? "内核未启动"
                     : name.empty() && client.options.mode == "rule" ? "按规则分流"
                     : name.empty() ? "未选择节点"
                                    : ui::routeLabel(name).text());
    if (client.options.mode == "rule") chain += "  按规则分流，实际路径见连接页";
    gtk_widget_set_tooltip_text(current, chain.c_str());
    gtk_widget_set_tooltip_text(currentTitle, chain.c_str());
    int n = latency(name);
    string trayText = gtk_label_get_text(GTK_LABEL(current));
    if (!name.empty()) trayText += " · " + delayText(n);
    gtk_menu_item_set_label(GTK_MENU_ITEM(trayNode), trayText.c_str());
    gtk_widget_set_visible(trayNode, client.pid && !client.jwt.empty());
    gtk_widget_set_visible(trayPick, canPick());
    gtk_widget_set_sensitive(trayPick, !testing.valid());
    gtk_button_set_label(
        GTK_BUTTON(ping),
        testing.valid() &&
                (testNode.empty() ? g == testGroup : testNode == name)
            ? "测速中…"
            : delayText(n).c_str());
    tone(ping, quality(n));
    gtk_widget_set_sensitive(ping,
                             client.pid && !name.empty() && !testing.valid());
  }
  bool resizePending = false;
  W placeholders = nullptr;
  void showHistory(string name) {
    if (job.valid()) return;
    auto samples = client.quality.recent(name, time(nullptr));
    if (samples.empty()) return;
    auto stats = RouteHistory::summarize(samples);
    auto dlg = gtk_dialog_new_with_buttons("延迟记录", GTK_WINDOW(win),
        GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        "关闭", GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 510, 505);
    auto body = style(add(gtk_dialog_get_content_area(GTK_DIALOG(dlg)),
                          box(nullptr, false, 10), true), "history");
    auto head = box(body, true);
    auto title = style(label(head, ui::routeLabel(name).text(), true), "sub");
    gtk_widget_set_tooltip_text(title, name.c_str());
    style(fixed(head, to_string(stats.score) + " 分"), "accent");
    string summary = "成功 " + to_string(stats.successes) + " / " + to_string(samples.size());
    if (stats.successes) summary += "    平均 " + delayText(stats.average);
    if (stats.successes > 1) summary += "    波动 " + to_string(stats.jitter) + " ms";
    label(body, summary);
    for (int i : {0, 1}) {
      auto series = client.quality.recent(name, time(nullptr), i);
      auto byUrl = RouteHistory::summarize(series);
      string detail = client.options.net.url(i);
      if (series.empty()) detail += "    暂无记录";
      else {
        detail += "    " + to_string(byUrl.score) + " 分    成功 " +
                  to_string(byUrl.successes) + " / " + to_string(series.size());
        if (byUrl.successes) detail += "    平均 " + delayText(byUrl.average);
      }
      style(label(body, detail), "small");
    }
    style(label(body, "最近 7 天 · 最多 20 次 · 新记录在上方"), "small");
    auto scroll = add(body, gtk_scrolled_window_new(nullptr, nullptr), true);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    auto rows = box(nullptr, false, 9);
    gtk_widget_set_margin_end(rows, 12);
    gtk_container_add(GTK_CONTAINER(scroll), rows);
    int peak = 100;
    for (auto s : samples) peak = max(peak, s.ms);
    for (auto it = samples.rbegin(); it != samples.rend(); ++it) {
      auto row = box(rows, true, 12);
      style(fixed(row, dateText(it->at, "%m-%d %H:%M:%S")), "mono");
      auto bar = add(row, gtk_progress_bar_new(), true);
      gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
      gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), max(0, it->ms) / double(peak));
      auto value = style(fixed(row, delayText(it->ms)), "mono");
      gtk_widget_set_size_request(value, 82, -1);
      gtk_label_set_xalign(GTK_LABEL(value), 1);
      tone(value, quality(it->ms));
    }
    style(label(body, "评分按成功率 50%、延迟 35%、波动 15% 计算"), "small");
    gtk_widget_show_all(dlg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
  }
  void resetNodes(int start = 0) {
    offset = start;
    auto scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(nodeScroll));
    gtk_adjustment_set_value(scroll, 0);
    showNodes();
  }
  void showNodes() {
    if (job.valid())
      return;
    summary();
    if (page != 1)
      return;
    string g = selected(group), query = fold(entry(search));
    gtk_widget_set_tooltip_text(group, g.empty() ? nullptr : g.c_str());
    auto it = client.groups.find(g);
    bool hasGroup = it != client.groups.end();
    gtk_widget_set_visible(routeStrip, hasGroup);
    gtk_widget_set_visible(filters, hasGroup);
    struct NodeRow {
      const string *name;
      int delay;
      pair<bool, int> score;
      bool favorite;
      size_t recent;
    };
    vector<NodeRow> names;
    int counts[6]{};
    if (hasGroup) {
      string active = it->second.current;
      if (subscriptionNotice(active)) active.clear();
      auto displayName = active.empty() ? "尚未选择" : ui::routeLabel(active).text();
      caption(routeName, displayName);
      gtk_widget_set_tooltip_text(routeName, displayName.c_str());
      int ms = latency(active);
      caption(routeLatency, delayText(ms));
      tone(routeLatency, quality(ms));
      gtk_widget_set_visible(routeLatency, !active.empty());
      bool automatic = client.automatic();
      bool eligible = false;
      if (automatic && client.options.mode != "direct" && client.relayGroup.empty()) {
        try { eligible = client.routeGroup(client.options.mode, client.matched) == g; }
        catch (const Error &) {} // Cannot pick an ambiguous selector.
      }
      gtk_button_set_label(GTK_BUTTON(routeAction), eligible ? "重新优选" : "启用自动选线");
      gtk_widget_set_visible(routeAction, eligible || (!automatic && !client.externalSnapshot &&
          client.relayGroup.empty() && client.options.mode != "direct" && it->second.selectable));
      gtk_widget_set_sensitive(routeAction, !testing.valid());
      for (auto &n : it->second.names) {
        if (subscriptionNotice(n)) continue;
        if (!query.empty() && fold(n).find(query) == string::npos &&
            fold(ui::routeLabel(n).text()).find(query) == string::npos) continue;
        int delay = latency(n);
        int category = delay > 0 ? 1 : delay == -1 ? 2 : 3;
        ++counts[0];
        ++counts[category];
        auto id = client.memberId(n);
        bool favorite = client.favorites.count(id);
        auto &recent = client.recentNodes;
        auto pos = find(recent.begin(), recent.end(), id);
        counts[4] += favorite;
        counts[5] += pos != recent.end();
        if (!nodeFilter || category == nodeFilter || (nodeFilter == 4 && favorite) ||
            (nodeFilter == 5 && pos != recent.end()))
          names.push_back({&n, delay, {}, favorite, size_t(pos - recent.begin())});
      }
      const char *labels[] = {"全部", "可用", "未测", "失败", "收藏", "最近使用"};
      for (int i = 0; i < 6; ++i) {
        string text = string(labels[i]) + "  " + to_string(counts[i]);
        gtk_button_set_label(GTK_BUTTON(nodeFilters[i]), text.c_str());
        mark(nodeFilters[i], "active", i == nodeFilter);
      }
    }
    int sort = gtk_combo_box_get_active(GTK_COMBO_BOX(sortBy));
    auto now = time(nullptr);
    auto score = [&](NodeRow &row) {
      auto samples = client.quality.recent(*row.name, now);
      int last = row.delay;
      if (last == -1 && !samples.empty()) last = samples.back().ms;
      row.score = {last > 0 || last == -1, RouteHistory::summarize(samples).score};
    };
    if (nodeFilter == 5) {
      stable_sort(names.begin(), names.end(), [](auto &a, auto &b) { return a.recent < b.recent; });
      sort = 0;
    } else if (sort == 2) {
      for (auto &row : names) score(row);
      stable_sort(names.begin(), names.end(), [](const auto &a, const auto &b) {
        return a.score > b.score;
      });
    } else if (sort == 1)
      stable_sort(names.begin(), names.end(), [](const auto &a, const auto &b) {
        auto rank = [](int d) {
          return d > 0 ? d : d == -1 ? INT_MAX - 1 : INT_MAX;
        };
        return rank(a.delay) < rank(b.delay);
      });
    gtk_widget_set_sensitive(sortBy, nodeFilter != 5);
    if (!nodeFilter)
      stable_partition(names.begin(), names.end(), [](auto &row) { return row.favorite; });
    constexpr int perPage = 30;
    int count = static_cast<int>(names.size());
    offset = min(offset, max(0, count - 1) / perPage * perPage);
    gtk_widget_set_visible(pager, count > perPage);
    gtk_widget_set_sensitive(earlier, offset > 0);
    gtk_widget_set_sensitive(later, offset + perPage < count);
    caption(pageLabel, to_string(offset + 1) + " – " +
                           to_string(min(count, offset + perPage)) + " / " +
                           to_string(count));
    gtk_widget_set_visible(empty, names.empty());
    gtk_widget_set_visible(nodeScroll, !names.empty());
    bool batching = testing.valid() && testNode.empty();
    gtk_widget_set_sensitive(batch, batching || (it != client.groups.end() && !testing.valid()));
    gtk_button_set_label(GTK_BUTTON(batch), batching ? "取消测速" : "整组测速");
    gtk_widget_set_sensitive(group, !client.groups.empty());
    if (names.empty()) {
      nodeRenderKey.clear();
      auto kids = gtk_container_get_children(GTK_CONTAINER(grid));
      for (auto l = kids; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
      g_list_free(kids);
      bool auth = !client.jwt.empty();
      caption(emptyText, !auth           ? "登录后同步节点"
                         : !client.pid   ? "启动内核后查看策略组"
                         : nodeFilter == 4 && query.empty() ? "点击节点旁的 ☆ 添加收藏"
                         : nodeFilter == 5 && query.empty() ? "手动切换过的节点会显示在这里"
                         : nodeFilter    ? "当前筛选下没有节点"
                         : query.empty() ? "订阅中暂无节点"
                                         : "没有匹配的节点");
      gtk_button_set_label(GTK_BUTTON(emptyAction), !auth         ? "前往登录"
                                                    : !client.pid ? "启动内核"
                                                    : nodeFilter  ? "查看全部"
                                                    : query.empty()
                                                        ? "刷新订阅"
                                                        : "清除搜索");
      return;
    }
    string renderKey = to_string(client.generation) + "|" + g + "|" + query + "|" +
        to_string(sort) + "|" + to_string(offset) + "|" + to_string(columns) + "|" +
        it->second.current + "|" + to_string(it->second.selectable) + "|" +
        to_string(testing.valid()) + "|" + testNode + "|" + testGroup;
    for (int index = offset; index < min(count, offset + perPage); ++index) {
      auto &row = names[index];
      if (sort != 2) score(row);
      renderKey += "\n" + *row.name + "|" + to_string(row.delay) + "|" +
                   to_string(row.score.first) + "|" + to_string(row.score.second) + "|" +
                   to_string(row.favorite) + "|" + client.protocols[*row.name];
    }
    if (renderKey == nodeRenderKey) return;
    nodeRenderKey = move(renderKey);
    auto kids = gtk_container_get_children(GTK_CONTAINER(grid));
    for (auto l = kids; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(kids);
    int i = 0;
    for (int index = offset; index < min(count, offset + perPage); index++) {
      auto &row = names[index];
      auto n = *row.name;
      bool active = n == it->second.current;
      auto tile = style(box(nullptr, true, 4), "tile");
      mark(tile, "selected", active);
      auto select = style(add(tile, gtk_button_new(), true), "flat");
      auto b = box(nullptr, false, 2);
      gtk_container_add(GTK_CONTAINER(select), b);
      auto display = ui::routeLabel(n);
      auto title = style(label(b, display.name.empty() ? display.text() : display.name), "sub");
      if (active) style(title, "accent");
      gtk_widget_set_tooltip_text(select, display.text().c_str());
      auto proto = client.protocols[n];
      if (proto == "Shadowsocks")
        proto = "SS";
      if (proto == "Hysteria2")
        proto = "Hy2";
      auto tags = box(b, true, 5);
      if (!display.region.empty() && !display.name.empty()) fixed(tags, display.region, "region");
      fixed(tags, proto.empty() ? "Proxy" : proto, "chip");
      if (active) fixed(tags, "当前", "accent");
      gtk_widget_set_sensitive(select, it->second.selectable && !active);
      listen(select, "clicked", [this, g, n] {
        work("切换节点", [this, g, n] { client.chooseNode(g, n); });
      });
      auto star = style(button(tile, row.favorite ? "★" : "☆", [this, n] {
        if (job.valid()) return;
        try {
          client.toggleFavorite(n);
          showNodes();
        } catch (const exception &e) { toast(e.what(), "ERROR"); }
      }), "flat");
      gtk_widget_set_valign(star, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(star, row.favorite ? "取消收藏" : "添加收藏");
      if (row.favorite) style(star, "accent");
      int d = row.delay;
      auto metrics = box(tile, false, 0);
      gtk_widget_set_valign(metrics, GTK_ALIGN_CENTER);
      auto test =
          style(button(metrics, delayText(d).c_str(), [this, n] { measure(n); }),
                "mono");
      gtk_widget_set_tooltip_text(test, delayTip);
      gtk_widget_set_sensitive(test, !testing.valid());
      if (testing.valid() &&
          (testNode.empty() ? g == testGroup : n == testNode))
        gtk_button_set_label(GTK_BUTTON(test), "测速中");
      style(test, "pill");
      tone(test, quality(d));
      gtk_widget_set_valign(test, GTK_ALIGN_CENTER);
      int points = row.score.second;
      if (points >= 0) {
        string text = to_string(points) + " 分 ›";
        auto details = style(button(metrics, text.c_str(), [this, n] { showHistory(n); }), "flat");
        style(details, "score");
        gtk_widget_set_tooltip_text(details, "查看质量评分与历史延迟");
      }
      gtk_grid_attach(GTK_GRID(grid), tile, i % columns, i / columns, 1, 1);
      i++;
    }
    gtk_widget_show_all(grid);
  }
  void refreshOpenAI() {
    Overrides saved;
    string note;
    try { saved = client.savedOverrides(); }
    catch (const Error &e) { note = e.what(); }
    auto &sync = saved.sync;
    vector<string> names;
    for (const auto &p : saved.proxies) names.push_back(p.name);
    choices(openaiNode, names, sync.target.empty() ? selected(openaiNode) : sync.target);
    switchState(openaiSwitch, sync.enabled);
    gtk_widget_set_sensitive(openaiSwitch, sync.enabled || !names.empty());
    gtk_widget_set_sensitive(openaiNode, !names.empty() && !sync.enabled);
    if (note.empty()) {
      if (names.empty()) note = "请先添加自定义 SOCKS5 节点";
      else if (!client.pid) note = "启动内核后可更新";
      else if (!client.relayGroup.empty()) note = "临时转发期间暂停更新";
      else if (!client.overrideWarning.empty() || !client.options.overrides) note = "请先修复自定义覆写";
    }
    gtk_widget_set_sensitive(openaiButton, note.empty());
    if (note.empty()) {
      note = to_string(openaiRules::countManaged(saved)) + " 条同步规则 · " +
          (sync.checked ? "上次成功检查 " + dateText(sync.checked, "%m-%d %H:%M") : "尚未检查");
      if (!openaiResult.empty()) note += "\n" + openaiResult;
      if (!client.options.net.protectDns()) note += "\n开启 DNS 防泄漏后，加密 DNS 也会走目标节点。";
      if (client.options.mode != "rule") note += "\n切换到规则模式后域名分流才会生效。";
    }
    caption(openaiStatus, note);
    tone(openaiStatus, openaiFailed ? "warn" : "");
  }
  void runOpenAI(const string &target) {
    if (target.empty() || job.valid() || quitting) return;
    work("更新 OpenAI 域名规则", [this, target] {
      try {
        openaiResult = client.updateOpenAI(target);
        openaiFailed = false;
      } catch (const exception &e) {
        openaiFailed = true;
        openaiResult = string("更新失败 · ") + e.what();
        if (client.savedOverrides().sync.enabled) openaiResult += " · 1 小时后重试";
      }
    });
  }
  void checkOpenAI(long long now) {
    if (now < nextOpenAI || job.valid() || startupDownload.valid() || reconnect.pending() ||
        !client.pid || !client.options.overrides || !client.overrideWarning.empty() ||
        !client.relayGroup.empty() || gtk_main_level() > 1) return;
    nextOpenAI = now + 60;
    auto sync = client.savedOverrides().sync;
    if (sync.due(time(nullptr))) runOpenAI(sync.target);
  }
  void buildOpenAI(W parent) {
    openaiSwitch = optionSwitch(row(parent, "每 24 小时自动更新", "关闭后保留已同步的规则"), false, [this](bool on) {
      if (drawing || job.valid()) return;
      try {
        client.enableOpenAI(on, selected(openaiNode));
        nextOpenAI = 0;
        openaiFailed = false;
        openaiResult.clear();
      } catch (const exception &e) { toast(e.what(), "ERROR"); }
      refreshOpenAI();
    });
    auto controls = box(parent, true, 8);
    openaiNode = add(controls, gtk_combo_box_text_new(), true);
    atk_object_set_name(gtk_widget_get_accessible(openaiNode), "OpenAI 目标节点");
    fitCombo(openaiNode);
    openaiButton = button(controls, "立即更新", [this] { runOpenAI(selected(openaiNode)); });
    OverrideEditor::message(parent, "从 MetaCubeX 社区清单同步已识别的专用域名，保留手动规则。切换节点前请关闭自动更新。");
    openaiStatus = OverrideEditor::message(parent, "");
  }
  void resetProbe() {
    caption(probeState, "");
    caption(probeWeb, "");
    caption(probeDns, "");
    for (W w : {probeState, probeWeb, probeDns}) gtk_widget_hide(w);
  }
  void refreshProbe(bool rebuild = true) {
    auto active = client.options.overrides;
    vector<string> names;
    if (client.pid && active && client.overrideWarning.empty())
      for (const auto &p : active->proxies) names.push_back(p.name);
    if (rebuild) choices(probeNode, names, selected(probeNode));
    auto name = selected(probeNode);
    if (name != probeSelection || client.generation != probeGeneration || name.empty()) resetProbe();
    probeGeneration = client.generation;
    probeSelection = name;
    gtk_widget_set_sensitive(probeNode, !names.empty());
    gtk_widget_set_sensitive(probeButton, !name.empty());
    string hint = !client.pid ? "请先启动内核" : !client.overrideWarning.empty() ? "自定义覆写未生效，请先修复配置" :
      name.empty() ? "请先添加并应用自定义 SOCKS5 节点" :
      "通过所选节点访问 Cloudflare 网页和加密 DNS，比较两次请求的来源 IP。";
    caption(probeHint, hint);
    string scope;
    if (active && !name.empty()) {
      if (client.options.mode != "rule") scope = "当前不是规则模式，域名分流未启用";
      else {
        for (const auto &rule : active->rules) {
          if (rule.target != name) continue;
          if (!scope.empty()) scope += "、";
          scope += (rule.type == "DOMAIN-SUFFIX" ? "后缀 " : rule.type == "DOMAIN" ? "完整域名 " : "关键词 ") + rule.value;
          if (rule.dnsViaTarget && client.options.net.protectDns()) scope += "（含 DNS）";
        }
        scope = scope.empty() ? "没有指向该节点的自定义规则" : "已配置规则 · " + scope;
      }
    }
    caption(probeScope, scope);
    gtk_widget_set_visible(probeScope, !scope.empty());
  }
  void showProbe(const exitProbe::Result &result) {
    caption(probeWeb, "网页出口    " + (result.web.empty() ? result.webError : result.web));
    caption(probeDns, "DNS 出口    " + (result.dns.empty() ? result.dnsError : result.dns));
    caption(probeState, result.summary() + " · " + dateText(time(nullptr), "%H:%M:%S"));
    tone(probeState, result.same() ? "good" : "warn");
    for (W w : {probeState, probeWeb, probeDns}) gtk_widget_show(w);
  }
  void runProbe() {
    if (job.valid() || quitting || !client.pid || !client.options.overrides) return;
    const auto &nodes = client.options.overrides->proxies;
    auto name = selected(probeNode);
    auto node = find_if(nodes.begin(), nodes.end(), [&](const auto &p) { return p.name == name; });
    if (node == nodes.end()) return;
    resetProbe();
    caption(probeState, "正在检测网页与加密 DNS 出口…");
    tone(probeState, "accent");
    gtk_widget_show(probeState);
    work("检测住宅 IP 与 DNS 出口", [this, name] {
      auto proxies = client.api("/proxies");
      for (const auto &p : client.options.overrides->proxies) if (p.name == name) {
        probeResult = exitProbe::measure(client.data, client.binary, readFile(client.run), p,
                                         field(proxies.get(), "proxies"));
        return;
      }
      throw Error("所选节点已失效");
    });
  }
  void buildProbe(W parent) {
    auto controls = box(parent, true, 8);
    probeNode = add(controls, gtk_combo_box_text_new(), true);
    atk_object_set_name(gtk_widget_get_accessible(probeNode), "检测节点");
    fitCombo(probeNode);
    probeButton = button(controls, "检测出口", [this] { runProbe(); });
    probeHint = OverrideEditor::message(parent, "");
    probeScope = OverrideEditor::message(parent, "");
    probeState = label(parent, "");
    probeWeb = label(parent, "");
    probeDns = label(parent, "");
    for (W w : {probeWeb, probeDns}) gtk_label_set_selectable(GTK_LABEL(w), true);
    listen(probeNode, "changed", [this] { if (!drawing && !job.valid()) refreshProbe(false); });
  }
  void render() {
    drawing = true;
    string summary = client.overrideWarning;
    if (summary.empty()) {
      try {
        auto saved = client.savedOverrides();
        summary = saved.empty() ? "添加 SOCKS5 节点，按域名指定出口" :
          to_string(saved.proxies.size()) + " 个节点 · " + to_string(saved.rules.size()) + " 条优先规则";
      } catch (const Error &e) { summary = e.what(); }
    }
    caption(overrideSummary, summary);
    refreshOpenAI();
    refreshProbe();
    tone(overrideSummary, client.overrideWarning.empty() ? "" : "warn");
    gtk_widget_hide(placeholders);
    gtk_widget_hide(pager);
    auto &c = client;
    bool auth = !c.jwt.empty();
    if (hadSession && !auth) {
      accountRevealed = false;
      logs.clear();
      gtk_entry_set_text(GTK_ENTRY(filter), "");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pause), false);
      gtk_combo_box_set_active(GTK_COMBO_BOX(level), 0);
      showLogs();
      caption(diagnosis, "");
      gtk_widget_hide(diagnosis);
      gtk_entry_set_text(GTK_ENTRY(email), "");
      gtk_entry_set_text(GTK_ENTRY(search), "");
      nodeFilter = offset = 0;
    }
    hadSession = auth;
    if (!c.pid && !available.empty()) {
      available.clear();
      choices(providerList, {"启动内核后读取节点和规则提供者"}, "");
    }
    if (!auth && !entry(connectionSearch).empty())
      gtk_entry_set_text(GTK_ENTRY(connectionSearch), "");
    if (c.pid || !auth || !c.automatic() || c.options.mode == "direct")
      reconnect = {};
    showServices(auth);
    gtk_widget_set_visible(login, !auth);
    gtk_widget_set_visible(panel, auth);
    gtk_widget_set_visible(logout, auth);
    auto action = reconnect.pending() ? "取消重连" : connected() ? "断开连接" : "一键连接";
    gtk_menu_item_set_label(GTK_MENU_ITEM(trayConnect), !auth ? "登录" : action);
    gtk_widget_set_sensitive(trayConnect, true);
    gtk_widget_set_visible(power, auth && !connected() && !reconnect.pending());
    gtk_widget_set_visible(quick, auth);
    gtk_button_set_label(GTK_BUTTON(quick), action);
    mark(quick, "primary", !connected());
    gtk_widget_set_sensitive(relayButton, c.pid != 0);
    gtk_button_set_label(GTK_BUTTON(autoRoute), c.externalSnapshot ? "外部快照" :
                         c.automatic() ? "关闭自动选线" : "启用自动选线");
    auto retry = c.automatic() && c.pid
        ? string("重新优选（") + (c.resumedRoute ? "缓存 " : c.options.preferOriginal ? "原始 " :
                                c.options.fallbackVersion.empty() ? "内置 " : "文件 ") +
          to_string(c.matched.size()) + "）" : "重新优选";
    gtk_button_set_label(GTK_BUTTON(retryRoute), retry.c_str());
    gtk_widget_set_sensitive(autoRoute, !c.externalSnapshot && c.relayGroup.empty());
    gtk_widget_set_sensitive(retryRoute, c.automatic() && c.pid && !c.matched.empty() &&
                             c.options.mode != "direct" && c.relayGroup.empty());
    gtk_button_set_label(GTK_BUTTON(relayButton),
                         c.relayGroup.empty() ? "临时启用" : "恢复订阅线路");
    if (!connected() || !c.pid)
      checkConnection();
    else displayConnection();
    if (traffic.owner != c.pid) {
      traffic.owner = c.pid;
      traffic.samples.clear();
      next = nextHistory = 0;
      caption(up, "↑  -- KiB/s");
      caption(down, "↓  -- KiB/s");
      gtk_widget_queue_draw(chart);
      caption(chartUp, "↑ -- KiB/s");
      caption(chartDown, "↓ -- KiB/s");
    }
    caption(gateway, c.host.empty() ? "尚未连接网关" : c.host);
    showAccount();
    gtk_button_set_label(GTK_BUTTON(power), c.pid ? "停止内核" : "启动内核");
    switchState(system, c.desktop.active);
    switchState(tun, c.pid && c.options.tun);
    switchState(tunPreference, c.preferTun);
    switchState(closeOldToggle, c.closeOld);
    gtk_widget_set_sensitive(system, c.pid || c.desktop.active);
    bool hasProfile = fs::exists(c.raw);
    gtk_widget_set_sensitive(tun, hasProfile);
    if (page == 2) permissions();
    for (int i = 0; i < 3; i++) {
      bool active = c.options.mode == ids[i];
      mark(modes[i], "active", active);
      if (active)
        caption(modeTag, modeNames[i]);
      gtk_widget_set_sensitive(modes[i], hasProfile);
    }
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(port), c.options.port);
    switchState(lan, c.options.lan);
    gtk_button_set_label(GTK_BUTTON(portBtn),
                         ("127.0.0.1:" + to_string(c.options.port)).c_str());
    bool metered = c.hasPlan && c.totalBytes > 0;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(quota),
                                  metered ? 1 - c.fraction : 0);
    bool exhausted = metered && c.fraction == 0;
    string details = "暂无套餐数据";
    if (c.hasPlan) {
      details = "已用 " + amount(c.usedBytes);
      if (metered)
        details = (exhausted ? "流量已耗尽"
                             : "剩余 " + amount(c.totalBytes - c.usedBytes)) +
                  "   ·   " + details + " / " + amount(c.totalBytes);
      else
        details += "   ·   总额度未知";
    }
    caption(usage, details);
    gtk_widget_set_tooltip_text(usage, details.c_str());
    tone(usage, exhausted ? "bad" : metered && c.fraction <= .1 ? "warn" : "");
    auto days = (long long)ceil(difftime(c.expires, time(nullptr)) / 86400.);
    caption(expiry,
            !c.hasPlan       ? "请刷新订阅"
            : !c.expiryKnown ? "到期时间未知"
            : !c.expires
                ? "不限时"
                : dateText(c.expires, "%Y-%m-%d") +
                      (days <= 0 ? " 已到期"
                                 : " · 剩余 " + to_string(days) + " 天"));
    tone(expiry, c.hasPlan && c.expires && days <= 7
                     ? (days <= 0 ? "bad" : "warn")
                     : "");
    caption(stamp, c.lastRefresh
                       ? "上次同步 " + dateText(c.lastRefresh, "%m-%d %H:%M")
                       : "尚未同步");
    vector<string> names;
    for (auto &[name, g] : c.groups)
      names.push_back(name);
    auto prev = selected(group);
    if (prev.empty())
      for (auto &[name, g] : c.groups)
        if (name != "GLOBAL" && g.selectable) {
          prev = name;
          break;
        }
    choices(group, names, prev, true);
    drawing = false;
    showNodes();
  }
  void showNotice(string msg) {
    if (msg.empty())
      return;
    gtk_label_set_text(GTK_LABEL(bannerText), msg.c_str());
    auto scroll = gtk_widget_get_ancestor(bannerText, GTK_TYPE_SCROLLED_WINDOW);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)), 0);
    gtk_widget_show(banner);
  }
  struct RouteSample {
    vector<string> path;
    map<string, string> choices;
    Client::LatencySample latency;
  };
  future<RouteSample> history;
  unsigned long historyGeneration = 0;
  time_t nextHistory = 0;
  void observeLatency() {
    const auto &node = currentNode;
    if (history.valid() && history.wait_for(0ms) == future_status::ready) {
      try {
        auto sample = history.get();
        if (!ignoreHistory && client.pid && historyGeneration == client.generation &&
            sample.path == client.currentPath() && !sample.path.empty()) {
          auto name = sample.path.back();
          if (!watch.confirming && !routeTest.valid()) client.acceptLatency(name, sample.latency);
          for (auto &[groupName, choice] : sample.choices) {
            auto &g = client.groups.at(groupName);
            if (find(g.names.begin(), g.names.end(), choice) != g.names.end())
              g.current = choice;
          }
          showNodes();
          if (name != currentNode && connected()) checkConnection();
        }
      } catch (...) {
      }
    }
    if (!client.pid || node.empty() || testing.valid() || page != 0 || history.valid() ||
        !gtk_widget_get_visible(win) ||
        time(nullptr) < nextHistory)
      return;
    historyGeneration = client.generation;
    nextHistory = time(nullptr) + 15;
    ignoreHistory = false;
    history = async(launch::async, [path = client.currentPath(), key = client.secret] {
      RouteSample sample{path, {}, {}};
      for (size_t i = 0; i < path.size(); ++i) {
        auto j = parse(request(local + "/proxies/" + escape(path[i]), "GET", "",
                               "Authorization: Bearer " + key).data);
        if (i + 1 < path.size()) {
          auto now = val(j.get(), "now");
          if (now != path[i + 1]) {
            sample.choices[path[i]] = now;
            break;
          }
        } else {
          sample.latency = Client::latestLatency(j.get());
        }
      }
      return sample;
    });
  }
  future<Client::Subscription> startupDownload;
  unsigned long downloadRevision = 0;
  string downloadHost;
  void checkSubscription(time_t now) {
    if (startupDownload.valid()) {
      if (startupDownload.wait_for(0ms) != future_status::ready) return;
      if (downloadRevision != client.refreshRevision || downloadHost != client.host ||
          client.jwt.empty()) {
        startupDownload = {};
        return;
      }
      work("自动同步订阅", [this] { client.refresh(&startupDownload); });
      return;
    }
    if (client.jwt.empty() || !client.due || now < client.due) return;
    if (client.pid && !client.lastRefresh && client.password.empty()) {
      downloadRevision = client.refreshRevision;
      downloadHost = client.host;
      startupDownload = client.prefetchSubscription();
    } else {
      work("自动同步订阅", [this] { client.refresh(); });
    }
  }
  void tick() {
    size_t lost = 0;
    auto lines = atomic_load(&client.coreLog)->take(&lost);
    if (!lines.empty()) {
      auto prefix = dateText(time(nullptr), "%H:%M:%S") + "  内核  ";
      for (auto &line : lines) {
        logs.push_back({"内核", prefix + line});
        if (logs.size() > 500) logs.pop_front();
      }
    }
    if (client.logArchive.writeFailed.exchange(false)) {
      caption(status, "日志写入失败，请检查数据目录权限和可用空间");
      clearAt = time(nullptr) + 6;
    }
    if (lost) log("内核日志显示缓冲区已满，跳过了 " + to_string(lost) + " 条较早记录", "WARN");
    else if (!lines.empty() && page == 3 && !checked(pause) && gtk_widget_get_visible(win)) showLogs();
    if (clearAt && time(nullptr) > clearAt) {
      caption(status, "");
      gtk_widget_set_tooltip_text(status, nullptr);
      clearAt = 0;
    }
    if (job.valid()) {
      const char *stages[] = {"", "正在探测可用网关…", "正在验证账号…",
                              "正在同步订阅…", "正在启动内核…"};
      int step = phase.load();
      if (step)
        caption(status, stages[step]);
      if (job.wait_for(0ms) != future_status::ready)
        return;
      try {
        job.get();
        if (operation == "检测住宅 IP 与 DNS 出口") {
          showProbe(probeResult);
          probeResult = {};
        }
        if (operation.find("提供者") != string::npos) {
          vector<string> labels;
          for (auto &item : available) labels.push_back(item.title);
          if (labels.empty()) labels.push_back("没有外部提供者");
          choices(providerList, labels, "");
        }
        if (connected() &&
            (exitGeneration != client.generation ||
             exitMode != client.options.mode ||
             lastExit.first.empty() || operation == "切换节点" ||
             operation == "节点连续两次检测失败，重新选线" ||
             operation == "开启系统代理" || operation == "测速并选择节点" || recovering))
          checkConnection();
        if (onResult)
          onResult(serviceResult.get());
        if (!diagnosticResult.empty()) {
          if (operation == "下载测速") log(diagnosticResult);
          if (connected() && !diagnosticExit.first.empty()) {
            lastExit = diagnosticExit;
            displayConnection();
          }
          if (diagnosingOverview) {
            caption(overviewDiagnosis, diagnosticResult);
            gtk_widget_show(overviewDiagnosis);
          }
          caption(diagnosis, diagnosticResult);
          gtk_widget_show(diagnosis);
          diagnosticResult.clear();
        }
        if (operation == "更新 OpenAI 域名规则") {
          nextOpenAI = monotonicSeconds() + (openaiFailed ? 3600 : 60);
          toast("OpenAI 域名规则 · " + openaiResult.substr(0, openaiResult.find('\n')), openaiFailed ? "WARN" : "INFO");
        } else if (operation == "退出账号") {
          openaiResult.clear();
          openaiFailed = false;
          nextOpenAI = 0;
          caption(status, "退出账号完成");
          clearAt = time(nullptr) + 4;
        } else if (!client.selectionWarning.empty()) {
          toast(exchange(client.selectionWarning, {}), "WARN");
        } else if (operation == "测速并选择节点") {
          auto target = client.routeGroup(client.options.mode, client.matched);
          auto ms = latency(client.groups.at(target).current);
          toast("已完成优选 · 节点延迟 " + delayText(ms));
        } else
          toast(operation + "完成");
      } catch (exception &e) {
        string m = e.what();
        if (operation == "检测住宅 IP 与 DNS 出口") {
          caption(probeState, "检测失败 · " + m);
          tone(probeState, "bad");
        }
        if (diagnosingOverview) caption(overviewDiagnosis, "诊断未完成，请重试");
        auto transport = dynamic_cast<const TransportError *>(&e);
        if (operation == "下载测速") {
          m = "下载测速失败 · " + m;
          caption(diagnosis, m);
        } else if (transport && transport->code == CURLE_OPERATION_TIMEDOUT && phase == 2)
          m = "登录请求超时，未重复提交。请重新选择网关后再登录";
        else if (transport && transport->code == CURLE_OPERATION_TIMEDOUT && phase == 3)
          m = "登录成功，订阅同步超时，请刷新订阅";
        else if (m == "请求失败 · HTTP 567")
          m = "网关限制了本次访问（567），请联系服务商";
        else if (m.find("401") != string::npos || m.find("422") != string::npos)
          m = phase == 2 ? "请检查邮箱和密码"
                         : "登录已过期，请退出账号后重新登录";
        else if (m == "请求失败 · HTTP 403")
          m = "服务器拒绝访问，请检查账号权限";
        if (!recovering && !gtk_widget_get_visible(win))
          present();
        toast(m, "ERROR");
      }
      if (recovering && reconnect.pending() && !client.pid)
        reconnect.retry(monotonicSeconds());
      diagnosingOverview = false;
      recovering = false;
      lastRouteScan = -1;
      onResult = {};
      serviceResult.reset();
      phase = 0;
      gtk_spinner_stop(GTK_SPINNER(spinner));
      busy(false);
      if (pendingMode >= 0) {
        int desired = requestedMode, sent = pendingMode;
        pendingMode = requestedMode = -1;
        if (desired != sent && client.options.mode != ids[desired]) {
          setMode(desired);
          return;
        }
        for (int i = 0; i < 3; ++i)
          if (client.options.mode == ids[i])
            highlightMode(i);
        gtk_widget_set_sensitive(system, client.pid || client.desktop.active);
        gtk_widget_set_sensitive(tun, fs::exists(client.raw));
        gtk_widget_set_sensitive(refreshBtn, true);
        nextHistory = 0;
        showNodes();
      } else
        render();
    }
    if (quitting) {
      gtk_main_quit();
      return;
    }
    try {
      finishTest();
      finishConnectionCheck();
      pollConnections();
      if (upstream.valid() && upstream.wait_for(0ms) == future_status::ready) {
        services = upstream.get();
        showServices(!client.jwt.empty());
        if (!services.update.empty())
          showNotice(services.update);
        gtk_widget_set_tooltip_text(customer, services.customer.c_str());
      }
      if (resizePending) {
        resizePending = false;
        showNodes();
      }
      checkUpdates();
      if (!checkedGeo && client.pid && !components.valid()) {
        checkedGeo = true;
        if (client.missingGeo())
          update(false);
      }
      bool woke = resume.poll();
      auto now = monotonicSeconds();
      bool restore = client.watchEnabled();
      Reconnect previous{client.options.tun, client.desktop.active};
      if (client.reapExited()) {
        // Record the retry before desktop commands can fail or block.
        handleCoreExit(now, previous, restore);
        if (job.valid()) return;
      } else if (woke && client.pid && !client.jwt.empty()) {
        work("唤醒后检查网络",
             [this, t = client.options.tun, d = client.desktop.active] {
               client.resumeSession(t, d);
             });
        return;
      }
      monitorRoute(now);
      if (job.valid()) return;
      observeLatency();
      if (meter.valid() && meter.wait_for(0ms) == future_status::ready) {
        try {
          auto sample = meter.get();
          if (client.pid && sampling == client.pid) {
            traffic.push(sample);
            auto u = "↑ " + Traffic::speed(sample.up),
                 d = "↓ " + Traffic::speed(sample.down);
            caption(up, u);
            caption(down, d);
            caption(chartUp, u);
            caption(chartDown, d);
            gtk_widget_queue_draw(chart);
          }
        } catch (...) {
          if (client.pid && sampling == client.pid) {
            caption(up, "↑  -- KiB/s");
            caption(down, "↓  -- KiB/s");
            caption(chartUp, "↑ -- KiB/s");
            caption(chartDown, "↓ -- KiB/s");
            gtk_widget_queue_draw(chart);
          }
        }
      }
      checkSubscription(time(nullptr));
      checkOpenAI(now);
      if (job.valid()) return;
      if (client.pid && !meter.valid() && time(nullptr) >= next) {
        next = time(nullptr) + 2;
        sampling = client.pid;
        meter = async(launch::async, [secret = client.secret] {
          auto j = parse(request(local + "/traffic", "GET", "",
                                 "Authorization: Bearer " + secret)
                             .data);
          return Traffic::Sample{Traffic::now(), double(num(j.get(), "up")),
                                 double(num(j.get(), "down"))};
        });
      }
    } catch (exception &e) {
      toast(e.what(), "ERROR");
      render();
    }
  }

  W pageBox(int index, bool scroll = true) {
    W content = style(box(nullptr, false, 12), "page"), outer = content;
    if (scroll) {
      outer = gtk_scrolled_window_new(nullptr, nullptr);
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(outer),
                                     GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
      gtk_container_add(GTK_CONTAINER(outer), content);
    }
    gtk_stack_add_named(GTK_STACK(stack), outer, pages[index].c_str());
    return content;
  }
  void showAccount() {
    auto identity = (client.planName.empty() ? "" : client.planName + " · ") +
                    (accountRevealed ? client.email : maskEmail(client.email));
    caption(account, identity);
    gtk_widget_set_tooltip_text(gtk_widget_get_parent(account),
        (identity + (accountRevealed ? " · 点击隐藏" : " · 点击显示邮箱")).c_str());
  }
  void dashboard() {
    W p = pageBox(0);
    login = style(card(p), "login");
    gtk_widget_set_size_request(login, 340, -1);
    gtk_widget_set_halign(login, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(login, 38);
    style(label(login, "登录自由猫"), "title");
    style(label(login, "同步套餐与节点，登录后启动内核"), "small");
    label(login, "邮箱");
    email = input(login, "name@example.com");
    label(login, "密码");
    password = input(login, "输入密码");
    gtk_entry_set_visibility(GTK_ENTRY(password), false);
    for (auto w : {email, password})
      listen(w, "activate", [this] { signIn(); });
    style(button(login, "登录并同步", [this] { signIn(); }), "primary");
    auto footer = box(login, true);
    gateway = style(label(footer, "", true), "small");
    style(button(footer, "重选网关",
                 [this] { work("探测网关", [this] { client.discover(); }); }),
          "flat");
    auto backup = button(login, "尝试备用网关", [this] {
      work("检测备用网关", [this] { client.tryBackupGateway(); });
    });
    gtk_widget_set_tooltip_text(backup,
        "跳过网关列表下载，只检测公开接口。请核对显示的网关域名后再登录。");
    panel = style(box(p, false, 8), "overview");
    auto c = card(panel), r = box(c, true, 12);
    gtk_box_set_spacing(GTK_BOX(c), 6);
    auto cell = [&](string name) {
      auto b = add(r, box(nullptr, true, 8), true);
      auto t = add(b, box(nullptr, false, 4), true);
      style(label(t, name), "sub");
      return pair<W, W>{b, t};
    };
    auto a = cell("系统代理");
    style(label(a.second, "仅系统代理时 DNS 可能直连"), "small");
    system = sw(a.first, [this] {
      if (!drawing && !job.valid())
        work(client.desktop.active ? "关闭系统代理" : "开启系统代理", [this] {
          if (!client.desktop.active) client.autoPick();
          client.desktop.set(client.desktop.active ? 0 : client.options.port, client.options.net.list("bypass"));
        });
    });
    auto b = cell("TUN 模式");
    cap = style(label(b.second, ""), "small");
    tun = sw(b.first, [this] { toggleTun(); });
    auto exitRow = style(box(c, true, 6), "exit-row");
    exitStatus = style(label(exitRow, "", true), "small");
    recheck = style(button(exitRow, "重新检测", [this] {
      if (!job.valid()) checkConnection();
    }), "flat");
    exitDiagnose = button(exitRow, "网络诊断", [this] {
      if (job.valid()) return;
      diagnosingOverview = true;
      caption(overviewDiagnosis, "正在检查网络…");
      gtk_widget_show(overviewDiagnosis);
      gtk_button_clicked(GTK_BUTTON(diagnose));
    });
    exitPick = button(exitRow, "重新优选", [this] {
      if (!job.valid() && canPick()) gtk_button_clicked(GTK_BUTTON(retryRoute));
    });
    reconnectNow = button(exitRow, "立即重试", [this] {
      if (!job.valid() && reconnect.pending()) reconnect.next = monotonicSeconds();
    });
    overviewDiagnosis = style(label(c, ""), "small");
    gtk_label_set_selectable(GTK_LABEL(overviewDiagnosis), true);
    line(c);
    r = box(c, true);
    fixed(r, "代理模式");
    auto seg = style(add(r, box(nullptr, true, 3), true), "segments");
    gtk_box_set_homogeneous(GTK_BOX(seg), true);
    for (int i = 0; i < 3; i++)
      modes[i] =
          style(button(
                    seg, modeNames[i].c_str(), [this, i] { setMode(i); }, true),
                "flat");
    c = card(panel);
    r = box(c, true);
    style(fixed(r, "套餐流量"), "sub");
    auto reveal = style(add(r, gtk_button_new(), true), "flat");
    account = style(gtk_label_new(""), "small");
    gtk_label_set_xalign(GTK_LABEL(account), 0);
    gtk_label_set_ellipsize(GTK_LABEL(account), PANGO_ELLIPSIZE_END);
    gtk_container_add(GTK_CONTAINER(reveal), account);
    listen(reveal, "clicked", [this] {
      accountRevealed = !accountRevealed;
      showAccount();
    });
    refreshBtn = button(r, "刷新订阅", [this] { refresh(); });
    usage = style(label(c, ""), "mono");
    quota = add(c, gtk_progress_bar_new());
    r = box(c, true);
    expiry = style(style(label(r, "", true), "small"), "mono");
    stamp = style(style(label(r, "", true), "small"), "mono");
    gtk_label_set_xalign(GTK_LABEL(stamp), 1);
    c = card(panel);
    r = box(c, true);
    auto info = add(r, box(nullptr, false, 6), true);
    currentTitle = style(label(info, "当前线路"), "small");
    current = style(label(info, ""), "sub");
    chooseNode = button(r, "选节点", [this] {
      if (job.valid()) return;
      auto target = client.groups.find(client.primaryGroup());
      if (target != client.groups.end())
        gtk_combo_box_set_active(GTK_COMBO_BOX(group), distance(client.groups.begin(), target));
      switchPage(1);
    });
    gtk_widget_set_valign(chooseNode, GTK_ALIGN_CENTER);
    ping = style(
        button(r, "测速",
               [this] { measure(currentNode); }),
        "mono");
    gtk_widget_set_tooltip_text(ping, delayTip);
    portBtn = style(button(r, "",
                           [this] {
                             auto p =
                                 "127.0.0.1:" + to_string(client.options.port);
                             copyText("export http_proxy=http://" + p +
                                      " https_proxy=http://" + p +
                                      " all_proxy=socks5://" + p);
                             toast("终端代理命令已复制");
                           }),
                    "mono");
    style(portBtn, "pill");
    gtk_widget_set_valign(portBtn, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(ping, GTK_ALIGN_CENTER);
    style(ping, "pill");
    gtk_button_set_image(
        GTK_BUTTON(portBtn),
        ui::icon(ui::Icon::Copy, 14));
    gtk_button_set_image_position(GTK_BUTTON(portBtn), GTK_POS_RIGHT);
    gtk_button_set_always_show_image(GTK_BUTTON(portBtn), true);
    gtk_widget_set_tooltip_text(portBtn, "复制终端代理命令");
    c = card(panel);
    r = box(c, true);
    fixed(r, "实时流量", "sub");
    style(label(r, "最近 60 秒", true), "small");
    chartUp = style(fixed(r, "↑ -- KiB/s", "mono"), "upload");
    chartDown = style(fixed(r, "↓ -- KiB/s", "mono"), "accent");
    chart = add(c, gtk_drawing_area_new());
    gtk_widget_set_size_request(chart, -1, 54);
    g_signal_connect(
        chart, "draw",
        G_CALLBACK(+[](W area, cairo_t *cr, gpointer p) -> gboolean {
          static_cast<Traffic *>(p)->draw(area, cr);
          return TRUE;
        }),
        &traffic);
  }
  W pager, earlier, later, pageLabel;
  int offset = 0;
  void proxies() {
    auto p = pageBox(1, false);
    routeStrip = style(box(p, true, 12), "route-strip");
    style(fixed(routeStrip, "本组选中"), "small");
    routeName = style(label(routeStrip, "", true), "sub");
    routeLatency = style(label(routeStrip, ""), "mono");
    routeAction = style(button(routeStrip, "重新优选", [this] {
      if (job.valid() || testing.valid()) return;
      gtk_button_clicked(GTK_BUTTON(client.automatic() ? retryRoute : autoRoute));
    }), "primary");
    auto r = box(p, true, 8);
    group = add(r, gtk_combo_box_text_new(), true);
    fitCombo(group);
    search = searchInput(r, "搜索节点", "按节点名称或地区搜索", 10);
    sortBy = add(r, gtk_combo_box_text_new());
    choices(sortBy, {"默认顺序", "延迟优先", "评分优先"}, "延迟优先");
    batch = button(r, "整组测速", [this] {
      if (testing.valid() && testDeadline && testNode.empty()) {
        *testDeadline = 0;
        toast("已取消整组测速");
      } else measure("");
    });
    filters = style(add(p, gtk_flow_box_new()), "filters");
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(filters), GTK_SELECTION_NONE);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(filters), 2);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(filters), 6);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(filters), 2);
    gtk_widget_set_halign(filters, GTK_ALIGN_START);
    for (int i = 0; i < 6; ++i) {
      auto slot = box(nullptr, true);
      gtk_flow_box_insert(GTK_FLOW_BOX(filters), slot, -1);
      gtk_widget_set_can_focus(gtk_widget_get_parent(slot), false);
      nodeFilters[i] = style(button(slot, "", [this, i] {
        if (job.valid()) return;
        nodeFilter = i;
        resetNodes();
      }), "flat");
    }
    auto redraw = [this] {
      if (!drawing && !job.valid()) {
        resetNodes();
      }
    };
    listen(group, "changed", [this, redraw] {
      if (!drawing) nodeFilter = 0;
      redraw();
    });
    listen(search, "search-changed", redraw);
    listen(sortBy, "changed", redraw);
    empty = card(p);
    emptyText = label(empty, "");
    gtk_label_set_xalign(GTK_LABEL(emptyText), 0.5);
    emptyAction = button(empty, "", [this] {
      if (client.jwt.empty() || !client.pid)
        powerAction();
      else if (nodeFilter) {
        nodeFilter = 0;
        gtk_entry_set_text(GTK_ENTRY(search), "");
        resetNodes();
      } else if (!entry(search).empty())
        gtk_entry_set_text(GTK_ENTRY(search), "");
      else
        refresh();
    });
    gtk_widget_set_halign(emptyAction, GTK_ALIGN_CENTER);
    placeholders = box(p);
    for (int i = 0; i < 3; i++) {
      auto r = box(placeholders, true);
      for (int j = 0; j < 2; j++) {
        auto tile = style(add(r, box(nullptr, false, 10), true), "tile");
        style(label(tile, ""), "skeleton");
        style(label(tile, ""), "skeleton");
      }
    }
    nodeScroll = add(p, gtk_scrolled_window_new(nullptr, nullptr), true);
    pager = box(p, true, 12);
    gtk_widget_set_halign(pager, GTK_ALIGN_CENTER);
    earlier = button(pager, "上一页", [this] {
      resetNodes(max(0, offset - 30));
    });
    pageLabel = fixed(pager, "", "mono");
    later = button(pager, "下一页", [this] {
      resetNodes(offset + 30);
    });
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(nodeScroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    grid = gtk_grid_new();
    gtk_widget_set_valign(grid, GTK_ALIGN_START);
    gtk_widget_set_margin_end(grid, 8);
    gtk_container_add(GTK_CONTAINER(nodeScroll), grid);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), true);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    g_signal_connect(nodeScroll, "size-allocate",
                     G_CALLBACK(+[](W, GtkAllocation *a, gpointer v) {
                       auto w = static_cast<Window *>(v);
                       int cols = a->width >= 880 ? 3 : a->width >= 610 ? 2 : 1;
                       if (w->columns != cols) {
                         w->columns = cols;
                         w->resizePending = true;
                       }
                     }),
                     this);
  }
  void saveProtocol() {
    string url = entry(cos), ua = entry(agent);
    if (!trusted(url) || ua.empty()) {
      toast("请填写有效的 HTTPS 地址及 UA", "WARN");
      return;
    }
    vector<string> hs;
    auto arr = own(json_object_new_array());
    auto parts = g_strsplit(entry(hosts).c_str(), ",", -1);
    for (auto p = parts; *p; p++) {
      string h = g_strstrip(*p);
      if (h.empty())
        continue;
      if (!trusted(h, true)) {
        g_strfreev(parts);
        toast("网关需使用 HTTPS 域名", "WARN");
        return;
      }
      hs.push_back(h);
      json_object_array_add(arr.get(), json_object_new_string(h.c_str()));
    }
    g_strfreev(parts);
    auto j = client.settings.get();
    json_object_object_add(j, "cos_config_url",
                           json_object_new_string(url.c_str()));
    json_object_object_add(j, "subscribe_user_agent",
                           json_object_new_string(ua.c_str()));
    json_object_object_add(j, "custom_hosts", json_object_get(arr.get()));
    try {
      client.preferred.clear();
      client.lastLoginFailure.clear();
      client.persist();
      client.cos = url;
      client.ua = ua;
      client.custom = hs;
      ++client.refreshRevision;
      client.host.clear();
      client.bootstrap = {};
      toast("协议设置已保存，下次请求生效");
    } catch (exception &e) {
      toast(e.what(), "ERROR");
    }
  }
  W support, serviceView, ticketBox, ticketChoice, ticketTitle, ticketMessage,
      ticketSend;
  W notices, tickets, customer, invite, trafficDetails, serviceScroll;
  vector<int64_t> ticketIds;
  Services services;
  Json serviceResult;
  function<void(J)> onResult;
  void display(string s) {
    auto buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(serviceView));
    gtk_text_buffer_set_text(buf, s.c_str(), -1);
    gtk_widget_set_visible(serviceScroll, !s.empty());
  }
  void showServices(bool auth) {
    gtk_widget_set_visible(customer, !services.customer.empty());
    gtk_widget_set_visible(notices, auth && services.notices);
    gtk_widget_set_visible(tickets, auth && services.tickets);
    gtk_widget_set_visible(invite, auth && !services.invite.empty());
    gtk_widget_set_visible(trafficDetails, auth && services.traffic);
    if (!auth) {
      display("");
      ticketIds.clear();
      gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(ticketChoice));
      gtk_entry_set_text(GTK_ENTRY(ticketTitle), "");
      gtk_entry_set_text(GTK_ENTRY(ticketMessage), "");
    }
    if (!auth || !services.tickets)
      gtk_widget_hide(ticketBox);
    gtk_widget_set_visible(
        support, !services.customer.empty() ||
                     (auth && (services.notices || services.tickets ||
                               services.traffic || !services.invite.empty())));
  }
  void fetchService(string title, string path, function<void(J)> done,
                    string body = "") {
    if (job.valid() || quitting)
      return;
    onResult = move(done);
    work(title,
         [this, path, body] { serviceResult = client.service(path, body); });
  }
  int64_t selectedTicket() {
    int i = gtk_combo_box_get_active(GTK_COMBO_BOX(ticketChoice));
    return i > 0 && size_t(i) <= ticketIds.size() ? ticketIds[i - 1] : 0;
  }
  void buildSupport(W c) {
    support = c;
    auto r = style(box(c, true, 6), "support-actions");
    notices = button(r, "公告", [this] {
      fetchService("读取公告", "notice/fetch", [this](J j) {
        auto a = Services::list(j);
        string out;
        for (size_t i = 0; i < json_object_array_length(a); ++i) {
          auto item = json_object_array_get_idx(a, i);
          out += Services::text(item, "title") + "\n" +
                 Services::text(item, "content") + "\n\n";
        }
        gtk_widget_hide(ticketBox);
        display(out.empty() ? "暂无公告" : out);
      });
    });
    tickets = button(r, "我的工单", [this] {
      fetchService("读取工单", "ticket/fetch", [this](J j) {
        auto a = Services::list(j);
        vector<string> names = {"新建工单"};
        ticketIds.clear();
        for (size_t i = 0; i < json_object_array_length(a); ++i) {
          auto t = json_object_array_get_idx(a, i);
          auto id = num(t, "id");
          if (id <= 0)
            continue;
          names.push_back("#" + to_string(id) + " " +
                          Services::text(t, "subject"));
          ticketIds.push_back(id);
        }
        choices(ticketChoice, names, names[0]);
        gtk_widget_show(ticketBox);
        display(ticketIds.empty() ? "暂无工单，可填写主题和内容新建。"
                                  : "选择已有工单查看对话或回复。");
      });
    });
    customer = button(r, "联系客服 ↗", [this] {
      if (trusted(services.customer) &&
          !gtk_show_uri_on_window(GTK_WINDOW(win), services.customer.c_str(),
                                  GDK_CURRENT_TIME, nullptr))
        toast("未能打开客服链接", "ERROR");
    });
    invite = button(r, "邀请链接", [this] {
      fetchService("查询邀请链接", "invite/fetch", [this](J j) {
        auto codes = field(field(j, "data"), "codes");
        string out;
        if (json_object_is_type(codes, json_type_array))
          for (size_t i = 0; i < json_object_array_length(codes); ++i) {
            auto code = val(json_object_array_get_idx(codes, i), "code");
            if (!code.empty())
              out += services.invite + escape(code) + "\n";
          }
        gtk_widget_hide(ticketBox);
        display(out.empty() ? "暂无邀请码" : out);
      });
    });
    trafficDetails = button(r, "流量明细", [this] {
      fetchService("读取流量明细", "stat/getTrafficLog", [this](J j) {
        auto a = Services::list(j);
        string out;
        for (size_t i = 0; i < json_object_array_length(a); ++i) {
          auto t = json_object_array_get_idx(a, i);
          out += dateText(num(t, "record_at"), "%Y-%m-%d") + "    ↑ " +
                 amount(num(t, "u")) + "    ↓ " + amount(num(t, "d")) + "\n";
        }
        gtk_widget_hide(ticketBox);
        display(out.empty() ? "暂无流量记录" : out);
      });
    });
    serviceScroll = add(c, gtk_scrolled_window_new(nullptr, nullptr));
    gtk_widget_set_size_request(serviceScroll, -1, 146);
    serviceView = gtk_text_view_new();
    style(serviceScroll, "text-frame");
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(serviceView), 10);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(serviceView), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(serviceView), 8);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(serviceView), 8);
    gtk_container_add(GTK_CONTAINER(serviceScroll), serviceView);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(serviceView), false);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(serviceView), GTK_WRAP_WORD_CHAR);
    ticketBox = box(c);
    ticketChoice = add(ticketBox, gtk_combo_box_text_new());
    fitCombo(ticketChoice);
    ticketTitle = input(ticketBox, "新工单主题");
    listen(ticketChoice, "changed", [this] {
      auto id = selectedTicket();
      gtk_widget_set_visible(ticketTitle, !id);
      gtk_entry_set_text(GTK_ENTRY(ticketMessage), "");
      display("");
      if (!id)
        return;
      fetchService("查看工单", "ticket/fetch?id=" + to_string(id), [this](J j) {
        auto messages = field(field(j, "data"), "message");
        string out;
        if (json_object_is_type(messages, json_type_array))
          for (size_t i = 0; i < json_object_array_length(messages); ++i) {
            auto m = json_object_array_get_idx(messages, i);
            out += (num(m, "is_me") ? "我　" : "客服　") +
                   Services::text(m, "message") + "\n\n";
          }
        display(out.empty() ? "暂无对话" : out);
      });
    });
    auto form = box(ticketBox, true);
    ticketMessage = input(form, "工单内容，请勿填写密码或令牌", true);
    ticketSend = button(form, "发送工单", [this] {
      auto id = selectedTicket();
      try {
        auto body =
            Services::messageBody(id, entry(ticketTitle), entry(ticketMessage));
        fetchService(
            "发送工单", id ? "ticket/reply" : "ticket/save",
            [this](J) {
              gtk_entry_set_text(GTK_ENTRY(ticketMessage), "");
              gtk_entry_set_text(GTK_ENTRY(ticketTitle), "");
              display("已发送，点击「我的工单」刷新列表。");
            },
            body);
      } catch (exception &e) {
        toast(e.what(), "WARN");
      }
    });
  }
  bool approve(const char *message, const char *action = nullptr) {
    auto dialog = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_WARNING, GTK_BUTTONS_OK_CANCEL, "%s", message);
    if (action) {
      auto accept = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
      gtk_button_set_label(GTK_BUTTON(accept), action);
      style(accept, "destructive-action");
    }
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    bool ok = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK;
    gtk_widget_destroy(dialog);
    return ok;
  }
  map<string, W> advancedFields;
  void advancedSettings(W parent) {
    auto expander = add(parent, gtk_expander_new("高级网络 · DNS、TUN、测速与绕过"));
    auto body = box(nullptr, false, 8);
    gtk_container_add(GTK_CONTAINER(expander), body);
    for (auto &f : Network::schema()) {
      auto r = row(body, f.title, f.hint);
      auto &widget = advancedFields[f.key];
      auto current = client.options.net.get(f.key);
      if (f.values.empty()) {
        widget = input(r, "留空使用默认值", true);
        gtk_entry_set_text(GTK_ENTRY(widget), current.c_str());
      } else {
        widget = add(r, gtk_combo_box_text_new());
        auto items = f.values;
        items.insert(items.begin(), "默认");
        choices(widget, items, current);
      }
    }
    auto actions = box(body, true, 8);
    button(actions, "清空选项", [this] {
      for (auto &[key, widget] : advancedFields)
        if (GTK_IS_ENTRY(widget)) gtk_entry_set_text(GTK_ENTRY(widget), "");
        else gtk_combo_box_set_active(GTK_COMBO_BOX(widget), 0);
    });
    button(actions, "应用高级网络", [this] {
      Network net;
      for (auto &[key, widget] : advancedFields) {
        auto value = GTK_IS_ENTRY(widget) ? entry(widget) : selected(widget);
        if (!value.empty() && value != "默认") net.values[key] = value;
      }
      work("应用高级网络", [this, net] { client.configureNetwork(net); });
    });
  }
  W providerList;
  vector<Client::Provider> available;
  void providerSettings(W parent) {
    providerList = add(parent, gtk_combo_box_text_new());
    fitCombo(providerList);
    choices(providerList, {"启动内核后读取节点和规则提供者"}, "");
    auto buttons = box(parent, true, 6);
    button(buttons, "读取列表", [this] {
      work("读取提供者", [this] { available = client.providers(); });
    });
    button(buttons, "更新所选", [this] {
      auto i = gtk_combo_box_get_active(GTK_COMBO_BOX(providerList));
      if (i < 0 || size_t(i) >= available.size()) return toast("请先读取提供者列表", "WARN");
      work("更新提供者", [this, path = available[i].path] {
        client.api(path, "PUT");
        client.list();
        available = client.providers();
      });
    });
    button(buttons, "导入本地 YAML", [this] {
      auto dialog = gtk_file_chooser_dialog_new("选择可信的 proxies 文件", GTK_WINDOW(win),
          GTK_FILE_CHOOSER_ACTION_OPEN, "取消", GTK_RESPONSE_CANCEL, "导入", GTK_RESPONSE_ACCEPT, nullptr);
      auto path = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT ?
        gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)) : nullptr;
      gtk_widget_destroy(dialog);
      if (!path) return;
      string file(path);
      g_free(path);
      work("导入本地提供者", [this, file] { client.importProvider(file); available = client.providers(); });
    });
    button(buttons, "停用本地", [this] {
      work("停用本地提供者", [this] { client.importProvider(""); available = client.providers(); });
    });
    style(label(parent, "本地节点加入各手动策略组，停用后保留本地副本。"), "small");
  }
  void settings() {
    auto p = pageBox(2, false);
    auto tabs = style(add(p, gtk_stack_switcher_new()), "settings-tabs");
    gtk_box_set_homogeneous(GTK_BOX(tabs), false);
    settingsStack = add(p, gtk_stack_new(), true);
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(tabs), GTK_STACK(settingsStack));
    auto category = [&](const char *id, const char *title) {
      auto scroll = gtk_scrolled_window_new(nullptr, nullptr);
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
      auto content = style(box(nullptr), "settings-content");
      gtk_container_add(GTK_CONTAINER(scroll), content);
      gtk_stack_add_titled(GTK_STACK(settingsStack), scroll, id, title);
      return content;
    };
    auto general = category("general", "常规");
    auto network = category("network", "网络");
    auto protocol = category("protocol", "协议与网关");
    auto components = category("components", "组件");
    auto accountPage = category("account", "账号与支持");
    auto section = [](W parent, const char *title) {
      auto c = card(parent);
      style(label(c, title), "sub");
      return c;
    };
    auto c = section(general, "界面主题");
    auto themes = box(c, true, 10);
    gtk_box_set_homogeneous(GTK_BOX(themes), true);
    for (int i = 0; i < 3; ++i) {
      auto choice = themeButtons[i] = style(add(themes, gtk_button_new(), true), "theme-choice");
      auto content = box(nullptr, false, 5);
      gtk_container_add(GTK_CONTAINER(choice), content);
      add(content, ui::themePreview(i));
      fixed(content, themeNames[i]);
      atk_object_set_name(gtk_widget_get_accessible(choice), themeNames[i].c_str());
      listen(choice, "clicked", [this, i] {
        auto previous = val(client.settings.get(), "theme");
        if (previous == themeNames[i]) return;
        json_object_object_add(client.settings.get(), "theme", json_object_new_string(themeNames[i].c_str()));
        try {
          client.persist();
          applyTheme();
        } catch (exception &e) {
          json_object_object_add(client.settings.get(), "theme", json_object_new_string(previous.c_str()));
          toast(e.what(), "ERROR");
        }
      });
    }
    c = section(general, "启动与连接");
    auto trayRow = row(c, "关闭窗口时收至托盘", "无托盘时最小化到任务栏");
    closeToTray = optionSwitch(trayRow, client.closeToTray, [this](bool on) {
      if (drawing || job.valid()) return;
      bool previous = client.closeToTray;
      client.closeToTray = on;
      try { client.persist(); }
      catch (const exception &e) {
        client.closeToTray = previous;
        drawing = true;
        switchState(closeToTray, previous);
        drawing = false;
        toast(e.what(), "ERROR");
        return;
      }
      toast(client.closeToTray ? "已启用后台运行，可从托盘或设置退出程序" : "关闭窗口将退出程序");
    });
    line(c);
    auto toggles = box(c, false, 10);
    atLogin = optionSwitch(row(toggles, "登录桌面时启动"), client.autostart.enabled(), [this](bool on) {
        try {
          client.autostart.set(on);
          toast("启动设置已保存");
        } catch (exception &e) {
          switchState(atLogin, !on);
          toast(e.what(), "ERROR");
        }
      });
    line(toggles);
    autoConnect = optionSwitch(row(toggles, "启动后自动连接", "订阅同步成功后启用系统代理或 TUN"), client.autoConnect, [this](bool on) {
      try { client.autoConnect = on; client.persist(); toast("启动设置已保存"); }
      catch (exception &e) { client.autoConnect = !on; switchState(autoConnect, !on); toast(e.what(), "ERROR"); }
    });
    c = section(network, "网络与端口");
    auto r = row(c, "混合端口", "HTTP 与 SOCKS 共用端口");
    port =
        style(add(r, gtk_spin_button_new_with_range(1024, 65535, 1)), "mono");
    lan = optionSwitch(row(c, "允许局域网访问", "更改后点击上方的应用按钮"),
                       client.options.lan, [](bool) {});
    button(r, "应用", [this] {
      auto o = client.options;
      o.port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(port));
      o.lan = checked(lan);
      work("应用网络设置", [this, o] {
        client.apply(o);
        if (client.pid)
          client.list();
      });
    });
    line(c);
    r = row(c, "TUN 权限", "需要 /dev/net/tun 和 cap_net_admin");
    tunCheck = button(r, "重新检测", [this] {
      permissions();
      toast(capable ? "已授权" : gtk_label_get_text(GTK_LABEL(capDetail)),
            capable ? "INFO" : "WARN");
    });
    capDetail = style(label(c, ""), "small");
    tunPreference = optionSwitch(row(c, "一键连接优先使用 TUN"), client.preferTun, [this](bool on) {
      if (drawing || job.valid()) return;
      bool prev = client.preferTun;
      client.preferTun = on;
      try { client.persist(); permissions(); }
      catch (exception &e) { client.preferTun = prev; switchState(tunPreference, prev); toast(e.what(), "ERROR"); }
    });
    closeOldToggle = optionSwitch(row(c, "切换节点后关闭该策略组的旧连接"), client.closeOld, [this](bool on) {
      if (drawing || job.valid()) return;
      bool prev = client.closeOld;
      client.closeOld = on;
      try { client.persist(); }
      catch (exception &e) { client.closeOld = prev; switchState(closeOldToggle, prev); toast(e.what(), "ERROR"); }
    });
    gtk_widget_set_tooltip_text(closeOldToggle, "可能中断下载和通话。仅清理切换前经过原节点的连接。");
    line(c);
    advancedSettings(c);
    c = section(network, "自定义覆写");
    auto overrides = box(c, true, 8);
    overrideSummary = OverrideEditor::message(overrides, "");
    gtk_box_set_child_packing(GTK_BOX(overrides), overrideSummary, true, true, 0, GTK_PACK_START);
    overrideButton = button(overrides, "管理节点与规则", [this] {
      if (job.valid()) return;
      try {
        OverrideEditor editor;
        if (editor.run(win, client, job))
          work("保存自定义覆写", [this, draft = move(editor.draft)] { client.configureOverrides(draft); });
      } catch (const exception &e) { toast(e.what(), "ERROR"); }
    });
    buildOpenAI(section(network, "OpenAI 域名规则"));
    buildProbe(section(network, "住宅 IP 与 DNS 出口检测"));
    c = section(protocol, "网关与订阅");
    auto edit = [&](string k, string hint, string v) {
      auto fields = row(c, k, hint);
      gtk_box_set_homogeneous(GTK_BOX(fields), true);
      auto w = input(fields, "", true);
      gtk_entry_set_text(GTK_ENTRY(w), v.c_str());
      return w;
    };
    cos = edit("COS 配置地址", "HTTPS 动态配置入口", client.cos);
    string h;
    for (auto &s : client.custom)
      h += (h.empty() ? "" : ",") + s;
    hosts = edit("自定义网关", "仅填写可信域名，使用英文逗号分隔", h);
    agent = edit("订阅 UA", "仅用于下载订阅", client.ua);
    r = box(c, true);
    button(r, "保存协议设置", [this] { saveProtocol(); });
    button(r, "重选网关",
           [this] { work("探测网关", [this] { client.discover(); }); });
    diagnose = button(r, "网络诊断", [this] {
      caption(diagnosis, "正在检查网络…");
      gtk_widget_show(diagnosis);
      work("网络诊断", [this] {
        diagnosticExit = {};
        diagnosticResult = client.diagnostics(&diagnosticExit);
      });
    });
    diagnosis = style(label(c, ""), "small");
    gtk_widget_set_tooltip_text(
        diagnose,
        "检查网关、订阅和内核，并通过混合端口访问 Google 与 Cloudflare");
    c = section(protocol, "线路与测速");
    r = row(c, "下载测速", "按当前规则通过混合端口从 Cloudflare 下载 1 MiB");
    button(r, "开始测速", [this] {
      if (job.valid()) return;
      if (!client.pid) return toast("请先启动内核", "WARN");
      if (testing.valid()) return toast("请等待节点测速完成", "WARN");
      caption(diagnosis, "正在从 Cloudflare 下载 1 MiB…");
      gtk_widget_show(diagnosis);
      work("下载测速", [this] {
        diagnosticExit = {};
        diagnosticResult = Traffic::downloadTest(client.options.port);
      });
    });
    r = row(c, "自动选线", "优先用订阅入口，复测近期可用线路");
    retryRoute = button(r, "重新优选", [this] {
      if (job.valid()) return;
      if (testing.valid()) {
        toast("请等待当前测速完成", "WARN");
        return;
      }
      gtk_button_set_label(GTK_BUTTON(routeAction), "优选中…");
      gtk_button_set_label(GTK_BUTTON(retryRoute), "优选中…");
      work("测速并选择节点", [this] { client.autoPick(true); });
    });
    autoRoute = button(r, "启用自动选线", [this] {
      if (job.valid()) return;
      bool enable = !client.automatic();
      if (enable) {
        auto dlg = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
            GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "信任内置的自由猫 3.1.0 入口清单？");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s",
            "订阅入口测速失败时，匹配的 Trojan 节点将使用清单中的域名，并向这些入口发送认证信息。"
            "订阅可能关闭证书校验。请仅在信任入口来源时启用。\n\n"
            "连接后每分钟检测节点。内核异常退出时自动重连，可在概览或托盘取消。"
            "此选择会保存。关闭后恢复原订阅入口。");
        gtk_dialog_add_buttons(GTK_DIALOG(dlg), "取消", GTK_RESPONSE_CANCEL,
                               "信任并启用", GTK_RESPONSE_ACCEPT, nullptr);
        gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
        int reply = gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
        if (reply != GTK_RESPONSE_ACCEPT) return;
      }
      work(enable ? "启用自动选线" : "恢复订阅入口",
           [this, enable] { client.setAutomatic(enable); });
    });
    relayBox = row(c, "WSL 临时转发",
                   "仅信任本机 Windows 自由猫 7892 时启用，刷新订阅后失效");
    relayButton = button(relayBox, "临时启用", [this] {
      auto g = selected(group);
      work(client.relayGroup.empty() ? "启用 Windows 转发" : "恢复订阅线路",
           [this, g] { client.toggleRelay(g); });
    });
    c = section(components, "组件更新");
    updates = box(c, false, 8);
    auto componentsRow = row(updates, "内核与 Geo 库", "更新后重新启动内核生效");
    button(componentsRow, "更新内核", [this] { update(true); });
    button(componentsRow, "更新规则库", [this] { update(false); });
    autoUpdate = optionSwitch(row(updates, "每 7 天自动更新"), client.interval > 0, [this](bool on) {
      auto previous = client.interval;
      client.interval = on ? 7 : 0;
      nextUpdatePoll = 0;
      try {
        client.persist();
        toast(client.interval ? "每 7 天自动更新" : "已关闭定期更新");
      } catch (exception &e) {
        client.interval = previous;
        switchState(autoUpdate, previous > 0);
        toast(e.what(), "ERROR");
      }
    });
    updateStatus = style(label(c, ""), "small");
    providerSettings(section(components, "提供者管理"));
    c = section(accountPage, "账号与程序");
    style(label(c, "退出账号会清除本地订阅、自定义覆写、收藏、选线记录和日志。"), "small");
    style(label(c, "退出程序会断开代理并保留登录状态。"), "small");
    auto actions = box(c, true, 8);
    power = button(actions, "启动内核", [this] { powerAction(); });
    logout = style(button(actions, "退出账号", [this] {
      if (!job.valid() && approve("确认退出账号？\n将断开代理，清除登录信息、本地订阅、自定义覆写、选线记录、收藏、最近使用和日志。再次使用需要重新登录。", "退出账号"))
        work("退出账号", [this] { client.logout(); });
    }), "danger");
    style(button(actions, "退出程序", [] { quitting = true; }), "danger");
    buildSupport(section(accountPage, "服务与支持"));
  }
  W connectionRows, connectionScroll, connectionSummary, connectionSearch, connectionPause,
      connectionPrev, connectionNext, connectionCount, connectionCloseAll, connectionReset, connectionHint;
  W connectionStats[4]{};
  ConnectionList activeConnections;
  future<ConnectionList> loadingConnections;
  unsigned long connectionGeneration = 0, loadingGeneration = 0;
  long long nextConnections = 0;
  int connectionOffset = 0;
  static constexpr int connectionsPerPage = 30;
  static string volume(int64_t bytes) {
    if (bytes < 1024) return to_string(bytes) + " B";
    if (bytes < 1048576) return to_string(bytes / 1024) + " KiB";
    return amount(bytes);
  }
  struct ConnectionTile {
    string id, target, ip, path;
    W root, totals, speed;
  };
  vector<ConnectionTile> tiles;
  W connectionEmpty = nullptr, connectionMessage = nullptr;
  unsigned long tileGeneration = 0;
  void refreshAfterClose() {
    loadingGeneration = nextConnections = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(connectionPause), false);
  }
  void updateConnectionHint() {
    if (!connectionGeneration) {
      caption(connectionHint, "");
      return;
    }
    caption(connectionHint, checked(connectionPause) ?
            "已暂停刷新 · 关闭连接可能中断下载或通话" :
            "每 2 秒刷新 · 关闭连接可能中断下载或通话");
  }
  void setConnectionPage(int start) {
    connectionOffset = max(0, start);
    auto scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(connectionScroll));
    gtk_adjustment_set_value(scroll, 0);
    drawConnections();
  }
  void drawConnections() {
    auto query = fold(entry(connectionSearch));
    const auto &rows = activeConnections.rows;
    gtk_widget_set_sensitive(connectionCloseAll, !rows.empty());
    gtk_widget_set_sensitive(connectionReset, connectionGeneration != 0);
    gtk_widget_set_sensitive(connectionPause, activeConnections.sampledAt > 0);
    vector<const Connection *> matches;
    if (!query.empty()) {
      for (const auto &item : rows) {
        if (fold(item.target).find(query) != string::npos ||
            (!item.ip.empty() && fold(item.ip).find(query) != string::npos))
          matches.push_back(&item);
      }
    }
    auto visible = [&](int i) -> const Connection & {
      return query.empty() ? rows[i] : *matches[i];
    };
    int total = query.empty() ? rows.size() : matches.size();
    int lastPage = max(0, total - 1) / connectionsPerPage * connectionsPerPage;
    connectionOffset = min(connectionOffset, lastPage);
    int end = min(total, connectionOffset + connectionsPerPage);
    gtk_widget_set_sensitive(connectionPrev, connectionOffset > 0);
    gtk_widget_set_sensitive(connectionNext, connectionOffset < lastPage);
    caption(connectionCount, total ? to_string(connectionOffset + 1) + "–" +
            to_string(end) + " / " + to_string(total) : "0");
    auto pathFor = [](const Connection &item) {
      string path = item.network;
      for (auto it = item.chain.rbegin(); it != item.chain.rend(); ++it)
        path += "  ›  " + ui::routeLabel(*it).text();
      return path;
    };
    // A close button must never be reused across core generations.
    if (tileGeneration != connectionGeneration || !total) {
      for (auto &tile : tiles) gtk_widget_destroy(tile.root);
      tiles.clear();
      tileGeneration = connectionGeneration;
    }
    if (!total) {
      if (!connectionEmpty) {
        connectionEmpty = add(connectionRows, box(nullptr, false, 8), true);
        gtk_widget_set_valign(connectionEmpty, GTK_ALIGN_CENTER);
        style(add(connectionEmpty, ui::icon(ui::Icon::Connections, 36)), "small");
        connectionMessage = style(label(connectionEmpty, ""), "small");
        gtk_label_set_xalign(GTK_LABEL(connectionMessage), 0.5);
        gtk_widget_show_all(connectionEmpty);
      }
      if (!connectionGeneration)
        caption(connectionMessage, "启动内核后查看活动连接");
      else if (!activeConnections.sampledAt)
        caption(connectionMessage, "等待读取连接列表");
      else
        caption(connectionMessage, query.empty() ? "暂无活动连接" : "没有匹配的连接");
      return;
    }
    if (connectionEmpty) {
      gtk_widget_destroy(connectionEmpty);
      connectionEmpty = connectionMessage = nullptr;
    }
    // Both pages are sorted by ID. Keep surviving rows and insert only newcomers.
    for (int i = connectionOffset; i < end; ++i) {
      const auto &item = visible(i);
      int pos = i - connectionOffset;
      string path = pathFor(item);
      auto at = tiles.begin() + pos;
      while (at != tiles.end() && at->id < item.id) {
        gtk_widget_destroy(at->root);
        at = tiles.erase(at);
      }
      if (at != tiles.end() && at->id == item.id) {
        if (at->target == item.target && at->ip == item.ip && at->path == path) continue;
        gtk_widget_destroy(at->root);
        at = tiles.erase(at);
      }
      auto tile = style(box(connectionRows, true, 12), "tile");
      if (at != tiles.end()) gtk_box_reorder_child(GTK_BOX(connectionRows), tile, pos);
      auto details = add(tile, box(nullptr, false, 4), true);
      auto target = style(label(details, item.target), "sub");
      string tip = item.target;
      if (!item.ip.empty() && tip.find(item.ip) == string::npos)
        tip += "\n目标 IP · " + item.ip;
      gtk_widget_set_tooltip_text(target, tip.c_str());
      auto route = style(label(details, path), "small");
      gtk_widget_set_tooltip_text(route, path.c_str());
      auto stats = box(tile, false, 4);
      tiles.insert(at, ConnectionTile{item.id, item.target, item.ip, path, tile,
                   style(fixed(stats, ""), "mono"), style(fixed(stats, ""), "small")});
      auto close = button(tile, "关闭", [this, id = item.id, version = connectionGeneration] {
        if (job.valid() || version != client.generation || !client.pid) return;
        refreshAfterClose();
        work("关闭连接", [this, id] { client.closeConnection(id); });
      });
      gtk_widget_set_valign(close, GTK_ALIGN_CENTER);
      gtk_widget_show_all(tile);
    }
    while (int(tiles.size()) > end - connectionOffset) {
      gtk_widget_destroy(tiles.back().root);
      tiles.pop_back();
    }
    for (int i = connectionOffset; i < end; ++i) {
      const auto &item = visible(i);
      auto &tile = tiles[i - connectionOffset];
      caption(tile.totals, "↑ " + volume(item.up) + "    ↓ " + volume(item.down));
      caption(tile.speed, item.upRate < 0 ? "等待下一次采样" :
              "↑ " + Traffic::speed(item.upRate) + "    ↓ " + Traffic::speed(item.downRate));
    }
  }
  void updateConnections(ConnectionList list) {
    list.sampleRates(activeConnections, list.sampledAt - activeConnections.sampledAt);
    activeConnections = move(list);
    caption(connectionSummary, "活动连接");
    caption(connectionStats[0], to_string(activeConnections.rows.size()));
    caption(connectionStats[1], volume(activeConnections.rss * 1024));
    caption(connectionStats[2], "↑ " + volume(activeConnections.up));
    caption(connectionStats[3], "↓ " + volume(activeConnections.down));
    drawConnections();
  }
  void pollConnections() {
    auto generation = page == 4 && client.pid ? client.generation : 0;
    if (connectionGeneration != generation) {
      connectionGeneration = generation;
      activeConnections = {};
      for (auto metric : connectionStats) caption(metric, "—");
      nextConnections = loadingGeneration = 0;
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(connectionPause), false);
      caption(connectionSummary, generation ? "正在读取活动连接…" : "活动连接");
      updateConnectionHint();
      setConnectionPage(0);
    }
    if (!generation) return;
    if (loadingConnections.valid()) {
      if (loadingConnections.wait_for(0ms) != future_status::ready) return;
      bool accept = loadingGeneration == connectionGeneration && !checked(connectionPause);
      try {
        auto list = loadingConnections.get();
        if (accept) updateConnections(move(list));
      } catch (const exception &) {
        if (accept) caption(connectionSummary, activeConnections.sampledAt ?
            "读取失败，稍后重试 · 列表为上次结果" : "读取失败，稍后重试");
      }
    }
    if (!gtk_widget_get_visible(win) || checked(connectionPause) ||
        monotonicSeconds() < nextConnections) return;
    nextConnections = monotonicSeconds() + 2;
    loadingGeneration = connectionGeneration;
    loadingConnections = async(launch::async, ConnectionList::inspect, client.secret, client.pid, client.data / "geoip.metadb");
  }
  void connectionPage() {
    auto p = pageBox(4, false);
    auto head = box(p, true, 6);
    connectionSummary = style(label(head, "活动连接", true), "sub");
    connectionCloseAll = button(head, "关闭全部", [this] {
      if (client.pid && approve("关闭全部活动连接？\n搜索范围外的连接也会关闭，下载和通话会中断。")) {
        refreshAfterClose();
        work("关闭全部连接", [this] { client.api("/connections", "DELETE"); });
      }
    });
    connectionReset = button(head, "重置连接", [this] {
      if (client.pid && approve("重启内核并恢复当前代理模式？现有连接会中断。"))
        work("重置连接", [this] { client.resetConnections(); });
    });
    auto metrics = box(p, true, 6);
    gtk_box_set_homogeneous(GTK_BOX(metrics), true);
    const char *metricNames[] = {"连接数", "内存", "累计上传", "累计下载"};
    for (int i = 0; i < 4; ++i) {
      auto m = style(add(metrics, box(nullptr, false, 2), true), "metric-card");
      style(label(m, metricNames[i]), "small");
      connectionStats[i] = style(label(m, "—"), "sub");
    }
    auto controls = box(p, true, 8);
    connectionSearch = searchInput(controls, "搜索域名或 IP", "按域名或目标 IP 搜索");
    listen(connectionSearch, "changed", [this] { setConnectionPage(0); });
    connectionPause = add(controls, gtk_check_button_new_with_label("暂停刷新"));
    listen(connectionPause, "toggled", [this] {
      loadingGeneration = nextConnections = 0;
      updateConnectionHint();
    });
    connectionPrev = button(controls, "上一页", [this] {
      setConnectionPage(connectionOffset - connectionsPerPage);
    });
    connectionCount = fixed(controls, "0", "small");
    connectionNext = button(controls, "下一页", [this] {
      setConnectionPage(connectionOffset + connectionsPerPage);
    });
    connectionScroll = add(p, gtk_scrolled_window_new(nullptr, nullptr), true);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(connectionScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    connectionRows = box(nullptr, false, 8);
    gtk_widget_set_margin_end(connectionRows, 10);
    gtk_container_add(GTK_CONTAINER(connectionScroll), connectionRows);
    connectionHint = style(label(p, ""), "small");
    drawConnections();
  }
  void exportLogs() {
    auto dialog = gtk_file_chooser_dialog_new("导出全部本地日志", GTK_WINDOW(win),
        GTK_FILE_CHOOSER_ACTION_SAVE, "取消", GTK_RESPONSE_CANCEL, "导出", GTK_RESPONSE_ACCEPT, nullptr);
    auto name = dateText(time(nullptr), "freecat-%Y%m%d-%H%M%S.log");
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), name.c_str());
    auto path = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT ?
        gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)) : nullptr;
    gtk_widget_destroy(dialog);
    if (!path) return;
    try {
      client.logArchive.exportTo(path);
      caption(status, "日志已导出，分享前请检查域名、地址和节点名");
    } catch (const exception &e) {
      caption(status, e.what());
    }
    g_free(path);
    clearAt = time(nullptr) + 6;
  }
  void logPage() {
    auto p = pageBox(3, false), r = style(box(p, true, 6), "support-actions");
    level = add(r, gtk_combo_box_text_new());
    choices(level, {"全部", "INFO", "WARN", "ERROR", "内核"}, "全部");
    filter = searchInput(r, "搜索日志", "搜索客户端和内核日志");
    pause = add(r, gtk_check_button_new_with_label("暂停滚动"));
    button(r, "复制", [this] {
      auto text = logText();
      if (!text.empty()) copyText(text);
      caption(status, text.empty() ? "没有可复制的日志" : "日志已复制");
      clearAt = time(nullptr) + 4;
    });
    button(r, "导出", [this] { exportLogs(); });
    button(r, "清空", [this] {
      bool ok = atomic_load(&client.coreLog)->clear(client.logArchive);
      logs.clear();
      showLogs();
      caption(status, ok ? "日志已清空" : "日志文件未完全清除，请检查目录权限");
      clearAt = time(nullptr) + 4;
    });
    logScroll = style(add(p, gtk_scrolled_window_new(nullptr, nullptr), true), "text-frame");
    logView = style(gtk_text_view_new(), "mono");
    gtk_container_add(GTK_CONTAINER(logScroll), logView);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(logView), false);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(logView), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(logView), 14);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(logView), 14);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(logView), 12);
    gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(logView), 6);
    constexpr auto archiveMiB = 2 * LogArchive::limit / (1 << 20);
    style(label(p, "最近 500 条 · 复制筛选结果 · 导出或清空全部日志（最多 " +
                   to_string(archiveMiB) + " MiB）"), "small");
    listen(level, "changed", [this] { showLogs(); });
    listen(filter, "changed", [this] { showLogs(); });
    listen(pause, "toggled", [this] { showLogs(); });
  }
  void maximize() {
    if (gtk_window_is_maximized(GTK_WINDOW(win)))
      gtk_window_unmaximize(GTK_WINDOW(win));
    else
      gtk_window_maximize(GTK_WINDOW(win));
  }
  explicit Window(bool connectBoth = false) {
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), false);
    gtk_window_set_title(GTK_WINDOW(win), "自由猫 · FreeCat");
    gtk_window_set_icon_name(GTK_WINDOW(win), "freecat");
    gtk_window_set_default_size(GTK_WINDOW(win), 900, 600);
    gtk_container_set_border_width(GTK_CONTAINER(win), 0);
    g_signal_connect(win, "key-press-event",
                     G_CALLBACK(+[](W, GdkEventKey *event, gpointer data) -> gboolean {
                       if (gdk_keyval_to_lower(event->keyval) != GDK_KEY_f ||
                           (event->state & gtk_accelerator_get_default_mod_mask()) != GDK_CONTROL_MASK)
                         return FALSE;
                       return static_cast<Window *>(data)->focusSearch();
                     }), this);
    g_signal_connect(win, "delete-event",
                     G_CALLBACK(+[](W, GdkEvent *, gpointer data) -> gboolean {
                       auto self = static_cast<Window *>(data);
                       if (checked(self->closeToTray) && !quitting) {
                         if (!self->trayReady) self->toast("托盘不可用，已最小化到任务栏");
                         if (gtk_widget_get_visible(self->win)) self->toggleWindow();
                         return TRUE;
                       }
                       quitting = true;
                       return TRUE;
                     }),
                     this);

    mainBox = box(nullptr, true, 0);
    gtk_container_add(GTK_CONTAINER(win), mainBox);
    auto side = style(box(mainBox, false, 7), "side");
    auto brand = box(side, true, 6);
    gtk_widget_set_margin_bottom(brand, 22);
    string logo =
        fs::exists("/usr/share/icons/hicolor/scalable/apps/freecat.svg")
            ? "/usr/share/icons/hicolor/scalable/apps/freecat.svg"
            : "assets/freecat.svg";
    auto pix =
        gdk_pixbuf_new_from_file_at_scale(logo.c_str(), 32, 32, true, nullptr);
    if (pix) {
      add(brand, gtk_image_new_from_pixbuf(pix));
      g_object_unref(pix);
    }
    fixed(brand, "FreeCat", "brand");
    const ui::Icon icons[] = {ui::Icon::Overview, ui::Icon::Nodes, ui::Icon::Settings,
                              ui::Icon::Logs, ui::Icon::Connections};
    for (int i : {0, 1, 4, 2, 3}) {
      auto n = nav[i] =
          style(style(add(side, gtk_button_new()), "flat"), "nav");
      auto r = box(nullptr, true, 12);
      gtk_container_add(GTK_CONTAINER(n), r);
      add(r, ui::icon(icons[i]));
      fixed(r, pages[i]);
      listen(n, "clicked", [this, i] { switchPage(i); });
    }
    add(side, box(nullptr), true);
    line(side);
    kernel = label(side, "");
    modeTag = style(label(side, ""), "chip");
    up = style(label(side, "↑  -- KiB/s"), "mono");
    down = style(label(side, "↓  -- KiB/s"), "mono");
    auto root = add(mainBox, box(nullptr, false, 0), true);
    banner = style(box(root, true), "banner");
    auto scroll = add(banner, gtk_scrolled_window_new(nullptr, nullptr), true);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 96);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), true);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    bannerText = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(bannerText), true);
    gtk_label_set_line_wrap_mode(GTK_LABEL(bannerText), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(bannerText), true);
    gtk_label_set_xalign(GTK_LABEL(bannerText), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(bannerText), 52);
    gtk_container_add(GTK_CONTAINER(scroll), bannerText);
    auto dismiss = button(banner, "关闭", [this] { gtk_widget_hide(banner); });
    gtk_widget_set_valign(dismiss, GTK_ALIGN_START);

    top = style(box(root, true, 10), "top");
    auto drag = add(top, gtk_event_box_new(), true);
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(drag), false);
    gtk_widget_add_events(drag, GDK_BUTTON_PRESS_MASK);
    title = style(gtk_label_new(""), "title");
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_container_add(GTK_CONTAINER(drag), title);
    g_signal_connect(
        drag, "button-press-event",
        G_CALLBACK(+[](W, GdkEventButton *ev, gpointer data) -> gboolean {
          if (ev->button != 1)
            return FALSE;
          auto w = static_cast<Window *>(data);
          if (ev->type == GDK_2BUTTON_PRESS)
            w->maximize();
          else
            gtk_window_begin_move_drag(GTK_WINDOW(w->win), 1, ev->x_root,
                                       ev->y_root, ev->time);
          return TRUE;
        }),
        this);
    setupTray(brand);
    quick = button(top, "一键连接", [this] { connectAction(); });
    gtk_widget_set_tooltip_text(
        quick,
        "启动内核并启用系统代理；已配置 TUN 时使用 TUN。断开时停止内核。");
    auto control = [&](ui::Icon icon, const char *tip, Action f) {
      auto w = style(add(top, gtk_button_new()), "flat");
      gtk_container_add(GTK_CONTAINER(w), ui::icon(icon, 16));
      atk_object_set_name(gtk_widget_get_accessible(w), tip);
      gtk_widget_set_tooltip_text(w, tip);
      listen(w, "clicked", move(f));
    };
    control(ui::Icon::Minimize, "最小化",
            [this] { gtk_window_iconify(GTK_WINDOW(win)); });
    control(ui::Icon::Maximize, "最大化或还原", [this] { maximize(); });
    control(ui::Icon::Close, "关闭窗口（可在设置中更改关闭行为）",
            [this] { gtk_window_close(GTK_WINDOW(win)); });
    stack = add(root, gtk_stack_new(), true);
    gtk_stack_set_hhomogeneous(GTK_STACK(stack), false);
    gtk_stack_set_transition_type(GTK_STACK(stack),
                                  GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 160);
    dashboard();
    proxies();
    settings();
    logPage();
    connectionPage();
    auto foot = style(box(root, true, 6), "foot");
    spinner = add(foot, gtk_spinner_new());
    status = style(label(foot, "", true), "small");
    auto resize = add(foot, gtk_event_box_new());
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(resize), false);
    gtk_container_add(
        GTK_CONTAINER(resize),
        gtk_image_new_from_icon_name("view-more-symbolic", GTK_ICON_SIZE_MENU));
    gtk_widget_set_tooltip_text(resize, "拖动调整窗口大小");
    g_signal_connect(
        resize, "button-press-event",
        G_CALLBACK(+[](W, GdkEventButton *e, gpointer p) -> gboolean {
          if (e->button != 1)
            return FALSE;
          gtk_window_begin_resize_drag(GTK_WINDOW(p),
                                       GDK_WINDOW_EDGE_SOUTH_EAST, 1, e->x_root,
                                       e->y_root, e->time);
          return TRUE;
        }),
        win);
    applyTheme();
    switchPage(0);
    for (auto name : {"notify::gtk-theme-name",
                      "notify::gtk-application-prefer-dark-theme"})
      g_signal_connect(gtk_settings_get_default(), name,
                       G_CALLBACK(+[](GObject *, GParamSpec *, gpointer p) {
                         static_cast<Window *>(p)->applyTheme();
                       }),
                       this);
    gtk_widget_show_all(mainBox);
    gtk_widget_hide(banner);
    gtk_widget_hide(diagnosis);
    gtk_widget_set_visible(
        relayBox,
        fold(readFile("/proc/sys/kernel/osrelease")).find("microsoft") !=
            string::npos);
    resume.poll();
    g_signal_connect(g_network_monitor_get_default(), "network-changed",
                     G_CALLBACK(+[](GNetworkMonitor *, gboolean available, gpointer p) {
                       auto window = static_cast<Window *>(p);
                       window->offline = !available;
                       window->network.signal(monotonicSeconds());
                     }), this);
    upstream = client.monitor();
    render();
    gtk_widget_show(win);
    scheduleTick();
    // monitor() already preloads the gateway list. signIn() probes on demand.
    if (!client.jwt.empty())
      work("恢复登录并启动内核", [this, connectBoth] {
        client.due = time(nullptr) + 5;
        client.startSession();
        if (connectBoth || client.autoConnect) {
          if (!client.lastRefresh)
            client.refresh();
          if (connectBoth) client.connectProxy(true, true);
          else client.connectPreferred();
        }
      });
  }
};
int main(int argc, char **argv) {
  if (argc > 1 && string(argv[1]) == "--inspect-profile") {
    if (argc != 3) {
      cerr << "用法：freecat --inspect-profile <文件路径或 ->\n";
      return 2;
    }
    try {
      ifstream file;
      if (string(argv[2]) != "-") {
        file.open(argv[2], ios::binary);
        if (!file) throw Error("无法打开配置文件");
      }
      istream &input = file.is_open() ? file : cin;
      string raw((8 << 20) + 1, '\0');
      input.read(raw.data(), raw.size());
      if (input.bad()) throw Error("无法读取配置文件");
      raw.resize(input.gcount());
      auto summary = ProfileYaml(raw).inventory();
      cout << json_object_to_json_string_ext(summary.get(), JSON_C_TO_STRING_PRETTY) << endl;
      return 0;
    } catch (const Error &error) {
      cerr << error.what() << endl;
      return 1;
    } catch (const exception &) {
      cerr << "读取配置失败，请检查文件、YAML 格式和大小（上限 8 MiB）\n";
      return 1;
    }
  }
  umask(0077);
  signal(SIGPIPE, SIG_IGN);
  curl_global_init(CURL_GLOBAL_DEFAULT);
  gtk_init(&argc, &argv);
  for (int sig : {SIGINT, SIGTERM, SIGHUP})
    g_unix_signal_add(
        sig,
        +[](gpointer) -> gboolean {
          quitting = true;
          return TRUE;
        },
        nullptr);
  try {
    Window w(argc == 2 && string(argv[1]) == "--connect-tun-and-proxy");
    gtk_main();
    w.client.stop();
  } catch (exception &e) {
    cerr << e.what() << endl;
    if (!quitting) {
      auto dlg =
          gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                 GTK_BUTTONS_CLOSE, "%s", e.what());
      gtk_dialog_run(GTK_DIALOG(dlg));
    }
    return 1;
  }
  curl_global_cleanup();
  return 0;
}
