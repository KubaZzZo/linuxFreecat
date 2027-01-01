#define main desktopMain
#include "freecat.cpp"
#include <cassert>
#undef main
static W namedWidget(W root, const string &name, bool label = false) {
  auto text = atk_object_get_name(gtk_widget_get_accessible(root));
  if (text && name == text && bool(GTK_IS_LABEL(root)) == label) return root;
  if (!GTK_IS_CONTAINER(root)) return nullptr;
  auto children = gtk_container_get_children(GTK_CONTAINER(root));
  W found = nullptr;
  for (auto it = children; it && !found; it = it->next)
    found = namedWidget(GTK_WIDGET(it->data), name, label);
  g_list_free(children);
  return found;
}
static W openDialog(const string &title) {
  auto windows = gtk_window_list_toplevels();
  W found = nullptr;
  for (auto it = windows; it; it = it->next)
    if (GTK_IS_DIALOG(it->data) && gtk_window_get_title(GTK_WINDOW(it->data)) == title)
      found = GTK_WIDGET(it->data);
  g_list_free(windows);
  assert(found);
  return found;
}
static void checkExitPanel(Window &w) {
  auto prior = w.client.options;
  auto pid = w.client.pid;
  auto warning = w.client.overrideWarning;
  auto fixture = make_shared<Overrides>();
  fixture->proxies.push_back({"出口一", "socks5", "192.0.2.1", 1080, {}, {}, {}});
  fixture->proxies.push_back({"出口二", "socks5", "192.0.2.2", 1080, {}, {}, {}});
  fixture->rules.push_back({"DOMAIN-SUFFIX", "example.org", "出口一", true});
  w.client.options = Options{};
  w.client.options.overrides = fixture;
  w.client.pid = getpid(); // Only render state. Never start a request in this fixture.
  w.client.overrideWarning.clear();
  w.refreshProbe();
  json_object_object_add(w.client.settings.get(), "overrides", json_object_get(fixture->json().get()));
  w.refreshOpenAI();
  assert(gtk_widget_get_sensitive(w.openaiButton) && selected(w.openaiNode) == "出口一");
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.openaiNode), 1);
  gtk_switch_set_active(GTK_SWITCH(w.openaiSwitch), true);
  assert(w.client.savedOverrides().sync.enabled && w.client.savedOverrides().sync.target == "出口二");
  assert(!gtk_widget_get_sensitive(w.openaiNode));
  gtk_switch_set_active(GTK_SWITCH(w.openaiSwitch), false);
  assert(!w.client.savedOverrides().sync.enabled && gtk_widget_get_sensitive(w.openaiNode));
  json_object_object_del(w.client.settings.get(), "overrides");
  w.client.persist();
  w.refreshOpenAI();
  assert(!gtk_widget_get_sensitive(w.openaiButton));
  assert(gtk_widget_get_sensitive(w.probeButton));
  assert(selected(w.probeNode) == "出口一");
  auto text = [](W label) { return string(gtk_label_get_text(GTK_LABEL(label))); };
  assert(text(w.probeScope).find("example.org（含 DNS）") != string::npos);
  w.showProbe({"192.0.2.1", "192.0.2.1", {}, {}});
  assert(text(w.probeState).find("出口一致") != string::npos);
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.probeNode), 1);
  assert(!gtk_widget_get_visible(w.probeWeb) && text(w.probeDns).empty());
  w.showProbe({"192.0.2.1", "192.0.2.2", {}, {}});
  assert(text(w.probeState).find("出口不同") != string::npos);
  w.showProbe({"192.0.2.1", {}, {}, "超时"});
  assert(text(w.probeState).find("未完成") != string::npos && text(w.probeDns).find("超时") != string::npos);
  w.client.overrideWarning = "fallback";
  w.refreshProbe();
  assert(!gtk_widget_get_sensitive(w.probeButton) && text(w.probeWeb).empty());
  w.client.pid = pid;
  w.client.options = prior;
  w.client.overrideWarning = warning;
  w.refreshProbe();
}
static void checkOverrideEditor(Window &w) {
  checkExitPanel(w);
  g_idle_add(+[](gpointer) -> gboolean {
    auto editor = openDialog("自定义覆写");
    g_idle_add(+[](gpointer) -> gboolean {
      auto dlg = openDialog("添加节点");
      auto password = namedWidget(dlg, "密码");
      assert(password && !gtk_entry_get_visibility(GTK_ENTRY(password)));
      gtk_entry_set_text(GTK_ENTRY(namedWidget(dlg, "名称")), "示例出口");
      gtk_entry_set_text(GTK_ENTRY(namedWidget(dlg, "服务器")), "192.0.2.1");
      gtk_entry_set_text(GTK_ENTRY(namedWidget(dlg, "用户名")), "fixture");
      gtk_entry_set_text(GTK_ENTRY(password), "fixture-password");
      auto dialer = namedWidget(dlg, "前置代理");
      assert(gtk_combo_box_get_active(GTK_COMBO_BOX(dialer)) == 0);
      gtk_combo_box_set_active(GTK_COMBO_BOX(dialer), 1);
      assert(!selected(dialer).empty());
      gtk_dialog_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
      return G_SOURCE_REMOVE;
    }, nullptr);
    gtk_button_clicked(GTK_BUTTON(namedWidget(editor, "添加节点")));
    assert(namedWidget(editor, "示例出口", true));
    g_idle_add(+[](gpointer) -> gboolean {
      auto dlg = openDialog("添加规则");
      assert(selected(namedWidget(dlg, "目标节点")) == "示例出口");
      auto dns = namedWidget(dlg, "加密 DNS 也走目标节点（需开启 DNS 防泄漏）");
      assert(dns && !checked(dns));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dns), true);
      gtk_entry_set_text(GTK_ENTRY(namedWidget(dlg, "域名或关键词")), "example.com");
      gtk_dialog_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
      return G_SOURCE_REMOVE;
    }, nullptr);
    gtk_button_clicked(GTK_BUTTON(namedWidget(editor, "添加规则")));
    assert(namedWidget(editor, "example.com", true));
    assert(namedWidget(editor, "DOMAIN-SUFFIX → 示例出口 · 含 DNS", true));
    gtk_dialog_response(GTK_DIALOG(editor), GTK_RESPONSE_CANCEL);
    return G_SOURCE_REMOVE;
  }, nullptr);
  gtk_button_clicked(GTK_BUTTON(w.overrideButton));
  assert(!w.job.valid() && w.client.savedOverrides().empty());
}
int main(int argc, char **argv) {
  umask(0077);
  curl_global_init(CURL_GLOBAL_DEFAULT);
  gtk_init(&argc, &argv);
  if (!getenv("FREECAT_TEST_HOME") ||
      string(getenv("FREECAT_TEST_HOME")) != g_get_user_config_dir() ||
      string(getenv("FREECAT_TEST_HOME")) != g_get_user_data_dir())
    return 2;
  // The core suite leaves automatic selection disabled. Simulate a new preference.
  auto settings = fs::path(g_get_user_config_dir()) / "freecat-linux/settings.json";
  auto fixture = parse(readFile(settings));
  json_object_object_del(fixture.get(), "trusted_endpoint_version");
  save(settings, str(fixture.get()));
  Window w;
  assert(!w.job.valid() && gtk_widget_is_sensitive(w.email) &&
         gtk_widget_is_sensitive(w.password));
  assert(!gtk_widget_is_sensitive(w.connectionCloseAll) &&
         !gtk_widget_is_sensitive(w.connectionReset) && !gtk_widget_is_sensitive(w.connectionPause));
  g_object_set(gtk_settings_get_default(), "gtk-enable-tooltips", FALSE,
               nullptr);
  auto snapshot = [&](const char *filename) {
    for (int i = 0; i < 35; i++) {
      while (gtk_events_pending())
        gtk_main_iteration();
      usleep(20000);
    }
    auto g = gtk_widget_get_window(w.win);
    auto image = gdk_pixbuf_get_from_window(g, 0, 0, gdk_window_get_width(g),
                                            gdk_window_get_height(g));
    assert(image && gdk_pixbuf_save(image, filename, "png", nullptr, nullptr));
    cout << filename << " " << gdk_window_get_width(g) << "x" << gdk_window_get_height(g) << endl;
    g_object_unref(image);
  };
  while (w.job.valid()) {
    gtk_main_iteration();
  }
  cout << gtk_label_get_text(GTK_LABEL(w.status)) << endl;
  snapshot("login-check.png");
  assert(maskEmail("123456789@example.invalid") == "123****89@example.invalid");
  assert(maskEmail("a@example.invalid") == "****@example.invalid");
  assert(ui::routeLabel("🐾🇭🇰 香港 01").text() == "HK · 香港 01");
  assert(ui::routeLabel("🇯🇵 🐾").text() == "JP");
  assert(ui::routeLabel("美国 02").region == "US");
  w.client.email = "demo@example.invalid";
  w.client.jwt = "demo";
  w.client.due = time(nullptr) + 3600;
  assert(w.client.automatic());
  assert(string(gtk_button_get_label(GTK_BUTTON(w.autoRoute))) == "关闭自动选线");
  assert(!gtk_widget_is_sensitive(w.retryRoute));
  w.switchPage(2);
  gtk_stack_set_visible_child_name(GTK_STACK(w.settingsStack), "protocol");
  while (gtk_events_pending()) gtk_main_iteration();
  auto settingsScroll = gtk_widget_get_ancestor(w.autoRoute, GTK_TYPE_SCROLLED_WINDOW);
  auto scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(settingsScroll));
  gtk_adjustment_set_value(scroll, gtk_adjustment_get_upper(scroll));
  gtk_widget_grab_focus(w.autoRoute);
  snapshot("default-route-check.png");
  w.switchPage(0);
  w.reconnect = Reconnect{false, true};
  w.reconnect.retry(Window::monotonicSeconds());
  w.render();
  assert(string(gtk_button_get_label(GTK_BUTTON(w.quick))) == "取消重连");
  gtk_button_clicked(GTK_BUTTON(w.quick));
  assert(!w.reconnect.pending() && !w.job.valid());
  w.monitorRoute(Window::monotonicSeconds() + 120);
  assert(!w.job.valid() && !w.routeTest.valid());
  w.client.setAutomatic(false);
  w.client.readPlan(parse(R"({"transfer_enable":0})").get());
  w.render();
  assert(string(gtk_label_get_text(GTK_LABEL(w.usage))).find("总额度未知") !=
         string::npos);
  w.client.readPlan(
      parse(
          R"({"plan":{"name":"标准套餐"},"transfer_enable":100000000000,"u":6000000000,"d":10000000000,"expired_at":null})")
          .get());
  w.render();
  assert(
      string(gtk_label_get_text(GTK_LABEL(w.usage))).find("剩余 78.23 GiB") ==
      0);
  assert(string(gtk_label_get_text(GTK_LABEL(w.expiry))) == "不限时");
  w.client.lastRefresh = time(nullptr);
  w.client.expires = time(nullptr) + 86400 * 32;
  assert(quality(149) == "good" && quality(150) == "warn" &&
         quality(400) == "warn" && quality(401) == "bad" &&
         quality(0) == "bad");
  w.render();
  // Only exercise desktop integration with an isolated GSettings backend.
  if (getenv("FREECAT_TEST_PROXY")) {
    assert(string(g_getenv("GSETTINGS_BACKEND")) == "keyfile");
    assert(string(g_getenv("XDG_CURRENT_DESKTOP")) == "GNOME");
    command({"gsettings", "set", "org.gnome.system.proxy.http", "host",
             "'prior.example'"});
    command(
        {"gsettings", "set", "org.gnome.system.proxy.http", "port", "8123"});
    command({"gsettings", "set", "org.gnome.system.proxy", "ignore-hosts",
             "['prior.example']"});
    gtk_button_clicked(GTK_BUTTON(w.quick));
    while (w.job.valid())
      gtk_main_iteration();
    assert(w.connected() && w.client.pid);
    assert(command({"gsettings", "get", "org.gnome.system.proxy", "mode"})
               .find("manual") != string::npos);
  } else {
    w.client.start();
    w.render();
  }
  assert(app_indicator_get_menu(w.indicator));
  if (getenv("FREECAT_TEST_INPUT")) {
    // Run only on a dedicated Xvfb display (see README).
    auto window = GTK_WINDOW(w.win);
    auto pump = [] {
      for (int i = 0; i < 35; ++i) {
        while (gtk_events_pending()) gtk_main_iteration();
        usleep(10000);
      }
    };
    auto input = [&](vector<string> args) {
      args.insert(args.begin(), "xdotool");
      command(args);
      pump();
    };
    auto position = [&](W widget) {
      int x, y;
      assert(gtk_widget_translate_coordinates(widget, w.win, 0, 0, &x, &y));
      return make_pair(x, y);
    };
    auto rowPixels = [&](W widget, const string &filename) {
      auto [x, y] = position(widget);
      auto img = gdk_pixbuf_get_from_window(gtk_widget_get_window(w.win), x, y,
                                            gtk_widget_get_allocated_width(widget),
                                            gtk_widget_get_allocated_height(widget));
      assert(img);
      if (!filename.empty())
        assert(gdk_pixbuf_save(img, filename.c_str(), "png", nullptr, nullptr));
      vector<guchar> pixels;
      auto data = gdk_pixbuf_get_pixels(img);
      for (int row = 0; row < gdk_pixbuf_get_height(img); ++row) {
        auto start = data + row * gdk_pixbuf_get_rowstride(img);
        pixels.insert(pixels.end(), start,
                      start + gdk_pixbuf_get_width(img) * gdk_pixbuf_get_n_channels(img));
      }
      g_object_unref(img);
      return pixels;
    };
    auto windows = command({"xdotool", "search", "--onlyvisible", "--pid", to_string(getpid())});
    auto xid = windows.substr(0, windows.find('\n'));
    assert(!xid.empty());
    input({"windowfocus", xid});
    input({"mousemove", "1000", "700"});
    auto navFocus = [&](W target) {
      // Start at the preceding navigation button and move with the Tab key.
      gtk_widget_grab_focus(target == w.nav[1] ? w.nav[0] : w.nav[4]);
      input({"key", "Tab"});
      assert(gtk_window_get_focus(window) == target && gtk_widget_has_visible_focus(target));
    };
    int initialTheme = 0;
    for (int i : {1, 2})
      if (val(w.client.settings.get(), "theme") == w.themeNames[i]) initialTheme = i;
    for (int theme : {1, 2}) {
      gtk_button_clicked(GTK_BUTTON(w.themeButtons[theme]));
      w.switchPage(1);
      auto suffix = theme == 1 ? "-light.png" : "-dark.png";
      navFocus(w.nav[1]);
      auto currentFocused = rowPixels(w.nav[1], string("focus-current") + suffix);
      auto settingsIdle = rowPixels(w.nav[2], "");
      input({"key", "Tab", "Tab"});
      assert(gtk_window_get_focus(window) == w.nav[2] && w.page == 1);
      auto currentIdle = rowPixels(w.nav[1], string("focus-current-idle") + suffix);
      auto settingsFocused = rowPixels(w.nav[2], string("focus-settings") + suffix);
      assert(currentIdle != currentFocused && settingsIdle != settingsFocused);
      w.switchPage(0);
      navFocus(w.nav[2]);
      assert(rowPixels(w.nav[1], "") != currentIdle);
    }
    gtk_button_clicked(GTK_BUTTON(w.themeButtons[initialTheme]));
    for (auto [page, field] : vector<pair<int, W>>{{1, w.search}, {4, w.connectionSearch}, {3, w.filter}}) {
      w.switchPage(page);
      gtk_entry_set_text(GTK_ENTRY(field), "test");
      gtk_widget_grab_focus(w.nav[page]);
      input({"key", "ctrl+f"});
      assert(gtk_window_get_focus(window) == field);
      input({"key", "x"});
      assert(entry(field) == "x");
      input({"key", "Escape"});
      assert(entry(field).empty());
    }
    auto clip = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(clip, "keep", -1);
    gtk_entry_set_text(GTK_ENTRY(w.filter), "no-such-log-message");
    assert(w.displayedLogs == "没有匹配的日志");
    auto actions = gtk_container_get_children(GTK_CONTAINER(gtk_widget_get_parent(w.filter)));
    for (auto item = actions; item; item = item->next) {
      if (GTK_IS_BUTTON(item->data) && gtk_button_get_label(GTK_BUTTON(item->data)) == string("复制"))
        gtk_button_clicked(GTK_BUTTON(item->data));
    }
    g_list_free(actions);
    assert(string(gtk_label_get_text(GTK_LABEL(w.status))) == "没有可复制的日志");
    auto retained = gtk_clipboard_wait_for_text(clip);
    assert(retained && string(retained) == "keep");
    g_free(retained);
    gtk_entry_set_text(GTK_ENTRY(w.filter), "");
    w.switchPage(0);
    pump();
    auto [x, y] = position(w.portBtn);
    auto p = "127.0.0.1:" + to_string(w.client.options.port);
    auto expected = "export http_proxy=http://" + p + " https_proxy=http://" + p +
                    " all_proxy=socks5://" + p;
    auto verifyCopy = [&] {
      auto value = gtk_clipboard_wait_for_text(clip);
      assert(value && value == expected);
      g_free(value);
      assert(string(gtk_label_get_text(GTK_LABEL(w.status))) == "终端代理命令已复制");
    };
    gtk_clipboard_set_text(clip, "unset", -1);
    input({"mousemove", "--window", xid,
           to_string(x + 8), to_string(y + 8), "click", "1"});
    verifyCopy();
    // Keep the pointer away from tooltips while capturing the window on Xvfb.
    input({"mousemove", "1000", "700"});
    for (const char *key : {"Return", "space"}) {
      gtk_clipboard_set_text(clip, "unset", -1);
      gtk_widget_grab_focus(w.portBtn);
      assert(gtk_window_get_focus(window) == w.portBtn);
      input({"key", key});
      verifyCopy();
    }
    cout << "sidebar focus: light and dark pixels differ; proxy command: click, Return and Space" << endl;
  }
  if (w.connected()) {
    w.lastExit = {"通过", "失败"};
    w.displayConnection();
    assert(string(gtk_label_get_text(GTK_LABEL(w.kernel))).find("部分出站异常") != string::npos);
    assert(gtk_widget_get_visible(w.exitDiagnose) && !gtk_widget_get_visible(w.exitPick));
    w.lastExit = {"通过", "通过"};
    w.displayConnection();
    assert(!gtk_widget_get_visible(w.exitDiagnose));
    gtk_button_clicked(GTK_BUTTON(w.recheck));
    assert(w.exitPending && !gtk_widget_get_sensitive(w.recheck));
  }
  {
    auto originalSend = w.client.send;
    auto originalHost = w.client.host;
    auto originalRefresh = w.client.lastRefresh;
    auto originalDue = w.client.due;
    w.client.host = "https://gateway.invalid";
    w.client.lastRefresh = 0;
    w.client.due = time(nullptr);
    promise<void> release;
    auto wait = release.get_future().share();
    w.client.send = [wait](string, string, string, string, string) -> Response {
      wait.wait();
      throw Error("stale download must be ignored");
    };
    w.checkSubscription(w.client.due);
    assert(w.startupDownload.valid() && !w.job.valid() && gtk_widget_is_sensitive(w.panel));
    // A newer refresh invalidates the pending startup response.
    ++w.client.refreshRevision;
    release.set_value();
    w.startupDownload.wait();
    w.checkSubscription(w.client.due);
    assert(!w.startupDownload.valid() && !w.job.valid());
    w.client.send = originalSend;
    w.client.host = originalHost;
    w.client.lastRefresh = originalRefresh;
    w.client.due = originalDue;
  }
  assert(app_indicator_get_status(w.indicator) == APP_INDICATOR_STATUS_ACTIVE);
  promise<Client::Measurements> delayed;
  w.testing = delayed.get_future();
  w.testGeneration = w.client.generation;
  w.testNode = "Local";
  gtk_button_clicked(GTK_BUTTON(w.modes[2]));
  assert(gtk_style_context_has_class(gtk_widget_get_style_context(w.modes[2]),
                                     "active"));
  gtk_button_clicked(GTK_BUTTON(w.modes[1]));
  gtk_button_clicked(GTK_BUTTON(w.modes[0]));
  assert(gtk_style_context_has_class(gtk_widget_get_style_context(w.modes[0]),
                                     "active"));
  assert(w.job.valid());
  while (w.job.valid())
    gtk_main_iteration();
  assert(w.client.options.mode == "rule");
  assert(val(w.client.api("/configs").get(), "mode") == "rule");
  delayed.set_value({{"Local", 87}});
  w.finishTest();
  assert(w.client.delays.at("Local") == 87);
  {
    auto &current = w.client.groups.at("Test").current;
    auto priorNode = exchange(current, "Local");
    w.testNode.clear();
    w.testGroup = "Test";
    w.testDeadline = make_shared<atomic<gint64>>(G_MAXINT64);
    w.client.pendingBatch = {"Local", "DIRECT"};
    promise<Client::Measurements> batch;
    w.testing = batch.get_future();
    auto cached = g_get_real_time();
    gtk_button_clicked(GTK_BUTTON(w.batch));
    assert(!w.testDeadline->load());
    batch.set_exception(make_exception_ptr(TransportError(CURLE_ABORTED_BY_CALLBACK)));
    w.finishTest();
    assert(w.client.pendingBatch.empty());
    auto observe = [&](gint64 at) {
      promise<Window::RouteSample> history;
      w.history = history.get_future();
      w.ignoreHistory = false;
      w.historyGeneration = w.client.generation;
      w.nextHistory = time(nullptr) + 15;
      history.set_value({w.client.currentPath(), {}, {0, at}});
      w.observeLatency();
    };
    // A cancelled probe can still publish history during the grace period.
    const auto cancelledAt = w.client.measuredAt.at("Local");
    assert(w.client.blockedLatencyUntil.at("Local") > cancelledAt);
    observe(cancelledAt + 1);
    assert(w.client.delays.at("Local") == 87);
    // Simulate expiry without waiting for the full controller timeout.
    w.client.blockedLatencyUntil.at("Local") = g_get_real_time() - 1;
    observe(cached);
    assert(w.client.delays.at("Local") == 87);
    observe(cancelledAt + 1);
    assert(w.client.delays.at("Local") == 0);
    w.client.recordDelays({{"Local", 87}});
    current = priorNode;
  }
  {
    promise<Client::Measurements> stale;
    w.testing = stale.get_future();
    w.testGeneration = w.client.generation + 1;
    stale.set_exception(make_exception_ptr(Error("expired probe")));
    auto prior = w.logText();
    w.finishTest();
    assert(w.logText() == prior && w.client.delays.at("Local") == 87);
  }
  assert(!w.client.exited());
  w.next = time(nullptr) + 60;
  while (w.meter.valid())
    gtk_main_iteration();
  {
    promise<Traffic::Sample> oldMeter;
    w.meter = oldMeter.get_future();
    w.sampling = -1;
    oldMeter.set_exception(make_exception_ptr(Error("expired meter")));
    caption(w.up, "current sample");
    w.tick();
    assert(string(gtk_label_get_text(GTK_LABEL(w.up))) == "current sample");
    w.traffic.owner = -1;
    w.render();
    assert(!w.next && !w.nextHistory && w.traffic.samples.empty());
    assert(string(gtk_label_get_text(GTK_LABEL(w.up))) == "↑  -- KiB/s");
    w.next = time(nullptr) + 60;
  }
  w.traffic.samples.clear();
  for (int i = 0; i <= 30; i++) {
    double d =
        90000 + 750000 * pow(sin(i * .27), 4) + 270000 * pow(sin(i * .83), 2);
    w.traffic.push({Traffic::now() - 60 + 2 * i,
                    d * .18 + 120000 * pow(sin(i * .46), 4), d});
  }
  auto sample = w.traffic.samples.back();
  for (auto x : {w.chartUp, w.up})
    caption(x, "↑ " + Traffic::speed(sample.up));
  for (auto x : {w.chartDown, w.down})
    caption(x, "↓ " + Traffic::speed(sample.down));
  gtk_widget_queue_draw(w.chart);
  auto reveal = GTK_BUTTON(gtk_widget_get_parent(w.account));
  assert(string(gtk_label_get_text(GTK_LABEL(w.account))).find(w.client.email) == string::npos);
  gtk_button_clicked(reveal);
  assert(string(gtk_label_get_text(GTK_LABEL(w.account))).find(w.client.email) != string::npos);
  gtk_button_clicked(reveal);
  snapshot("panel-check.png");
  assert(gtk_widget_get_allocated_width(w.win) == 900 &&
         gtk_widget_get_allocated_height(w.win) == 600);
  w.showNotice("上游版本变化 · "
               "3.2.0（测试）\n请关注接口变更。\nhttps://example.org/download");
  snapshot("notice-check.png");
  assert(gtk_widget_get_visible(w.banner));
  auto children = gtk_container_get_children(GTK_CONTAINER(w.banner));
  auto noticeScroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(children->data));
  assert(gtk_adjustment_get_upper(noticeScroll) <= gtk_adjustment_get_page_size(noticeScroll));
  gtk_button_clicked(GTK_BUTTON(g_list_last(children)->data));
  g_list_free(children);
  assert(!gtk_widget_get_visible(w.banner));
  assert(gtk_window_get_title(GTK_WINDOW(w.win)));
  for (auto &[k, g] : w.client.groups) {
    g.names.push_back("剩余流量：20 GB");
    for (int i = 0; i < 12; i++) {
      string n = "测试节点 • 0" + to_string(i) + " / 较长的节点名称";
      g.names.push_back(n);
      w.client.protocols[n] = "VLESS";
      w.client.delays[n] = i * 75;
      auto id = sha(n);
      w.client.quality.ids[n] = id;
      auto &series = w.client.quality.records[id];
      series.clear();
      for (int j = 8; j >= 0; --j)
        series.push_back({time(nullptr) - j * 60, j == 4 ? 0 : i * 75 + j * 5,
                          {j == 4 ? 0 : i * 75 + j * 5, j == 4 ? 0 : j % 3 ? -1 : 90}});
    }
  }
  w.render();
  gtk_button_clicked(GTK_BUTTON(w.chooseNode));
  assert(w.page == 1 && gtk_widget_get_visible(w.routeStrip));
  assert(gtk_combo_box_get_active(GTK_COMBO_BOX(w.sortBy)) == 1);
  assert(delayText(0) == "不可用" && delayText(-2) == "不可用");
  assert(string(gtk_label_get_text(GTK_LABEL(w.routeName))) ==
         w.client.groups.at(selected(w.group)).current);
  assert(w.columns == 2);
  auto mainNode = w.currentNode;
  auto priorGroup = gtk_combo_box_get_active(GTK_COMBO_BOX(w.group));
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.group), priorGroup == 0 ? 1 : 0);
  assert(w.currentNode == mainNode);
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.group), priorGroup);
  assert(!gtk_window_get_decorated(GTK_WINDOW(w.win)));
  auto settle = [] {
    for (int i = 0; i < 25; i++) {
      while (gtk_events_pending())
        gtk_main_iteration();
      usleep(10000);
    }
  };
  gtk_entry_set_text(GTK_ENTRY(w.search), "剩余流量");
  settle();
  assert(gtk_widget_get_visible(w.empty));
  gtk_entry_set_text(GTK_ENTRY(w.search), "no-such-node");
  settle();
  assert(gtk_widget_get_visible(w.empty));
  gtk_entry_set_text(GTK_ENTRY(w.search), "");
  settle();
  gtk_button_clicked(GTK_BUTTON(w.nodeFilters[3]));
  auto tiles = gtk_container_get_children(GTK_CONTAINER(w.grid));
  assert(g_list_length(tiles) == 1);
  g_list_free(tiles);
  gtk_entry_set_text(GTK_ENTRY(w.search), "Local");
  settle();
  assert(gtk_widget_get_visible(w.empty));
  gtk_button_clicked(GTK_BUTTON(w.emptyAction));
  settle();
  assert(!w.nodeFilter && entry(w.search).empty());
  auto clickStar = [&] {
    auto tile = gtk_grid_get_child_at(GTK_GRID(w.grid), 0, 0);
    auto children = gtk_container_get_children(GTK_CONTAINER(tile));
    gtk_button_clicked(GTK_BUTTON(g_list_nth_data(children, 1)));
    g_list_free(children);
  };
  clickStar();
  assert(w.client.favorites.size() == 1);
  gtk_button_clicked(GTK_BUTTON(w.nodeFilters[4]));
  assert(!gtk_widget_get_visible(w.empty));
  clickStar();
  assert(w.client.favorites.empty() && gtk_widget_get_visible(w.empty));
  w.client.recentNodes = {w.client.memberId("Local")};
  gtk_button_clicked(GTK_BUTTON(w.nodeFilters[5]));
  assert(!gtk_widget_get_sensitive(w.sortBy) && !gtk_widget_get_visible(w.empty));
  gtk_button_clicked(GTK_BUTTON(w.nodeFilters[0]));
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.sortBy), 1);
  assert(!gtk_widget_get_visible(w.empty));
  auto reusedNode = gtk_grid_get_child_at(GTK_GRID(w.grid), 0, 0);
  w.showNodes();
  assert(gtk_grid_get_child_at(GTK_GRID(w.grid), 0, 0) == reusedNode);
  w.client.delays["Local"] = 123;
  w.showNodes();
  assert(gtk_grid_get_child_at(GTK_GRID(w.grid), 0, 0) != reusedNode);
  snapshot("latency-check.png");
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.sortBy), 2);
  assert(gtk_combo_box_get_active(GTK_COMBO_BOX(w.sortBy)) == 2);
  auto firstTile = gtk_grid_get_child_at(GTK_GRID(w.grid), 0, 0);
  auto components = gtk_container_get_children(GTK_CONTAINER(firstTile));
  auto tip = gtk_widget_get_tooltip_text(GTK_WIDGET(components->data));
  assert(tip && string(tip).find("01 /") != string::npos);
  g_free(tip);
  g_list_free(components);
  snapshot("nodes-check.png");
  bool viewed = false;
  g_timeout_add(250, +[](gpointer data) -> gboolean {
    auto windows = gtk_window_list_toplevels();
    for (auto p = windows; p; p = p->next) {
      if (!GTK_IS_DIALOG(p->data)) continue;
      auto win = gtk_widget_get_window(GTK_WIDGET(p->data));
      auto shot = gdk_pixbuf_get_from_window(win, 0, 0, gdk_window_get_width(win), gdk_window_get_height(win));
      gdk_pixbuf_save(shot, "history-check.png", "png", nullptr, nullptr);
      g_object_unref(shot);
      *static_cast<bool *>(data) = true;
      gtk_dialog_response(GTK_DIALOG(p->data), GTK_RESPONSE_CLOSE);
    }
    g_list_free(windows);
    return G_SOURCE_REMOVE;
  }, &viewed);
  w.showHistory("测试节点 • 01 / 较长的节点名称");
  assert(viewed);
  assert(gtk_widget_get_allocated_width(w.win) == 900 &&
         gtk_widget_get_allocated_height(w.win) == 600);
  auto &shown = w.client.groups.at(selected(w.group));
  auto originalSize = shown.names.size();
  for (int i = 0; i < 110; ++i)
    shown.names.push_back("分页测试 " + to_string(i));
  w.showNodes();
  settle();
  assert(gtk_widget_get_visible(w.pager) && gtk_widget_get_allocated_width(w.win) == 900);
  auto sampleName = string("🐾🇭🇰 香港 01");
  shown.names.push_back(sampleName);
  w.client.protocols[sampleName] = "Trojan";
  w.client.delays[sampleName] = 15;
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.sortBy), 1);
  w.showNodes();
  auto previousGroup = selected(w.group);
  const string flagGroup = "🐾🇯🇵 日本 · 长策略组名称测试 · 节点选择";
  w.client.groups[flagGroup] = shown;
  w.render();
  assert(gtk_combo_box_set_active_id(GTK_COMBO_BOX(w.group), flagGroup.c_str()));
  assert(selected(w.group) == flagGroup);
  auto checkBounds = [&](W widget, int width) {
    int x, y;
    assert(gtk_widget_get_mapped(widget));
    assert(gtk_widget_translate_coordinates(widget, w.win, 0, 0, &x, &y));
    assert(x >= 0 && x + gtk_widget_get_allocated_width(widget) <= width);
  };
  w.log("日志换行测试 " + string(140, 'a'), "WARN");
  w.log("连接失败示例", "ERROR");
  for (int width : {900, 680}) {
    gtk_window_resize(GTK_WINDOW(w.win), width, 600);
    for (int page : {0, 1, 4, 2, 3}) {
      gtk_button_clicked(GTK_BUTTON(w.nav[page]));
      if (page == 2) gtk_stack_set_visible_child_name(GTK_STACK(w.settingsStack), "general");
      if (page == 3) {
        settle();
        auto logsScroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w.logScroll));
        gtk_adjustment_set_value(logsScroll, gtk_adjustment_get_upper(logsScroll));
      }
      const char *names[] = {"overview", "nodes", "settings", "logs", "connections"};
      snapshot((string(names[page]) + "-" + to_string(width) + ".png").c_str());
      assert(gtk_widget_get_allocated_width(w.win) == width);
      auto controls = gtk_container_get_children(GTK_CONTAINER(w.top));
      checkBounds(GTK_WIDGET(g_list_last(controls)->data), width);
      g_list_free(controls);
      for (auto nav : w.nav) checkBounds(nav, width);
      if (page == 0) {
        checkBounds(w.refreshBtn, width);
        checkBounds(w.portBtn, width);
      } else if (page == 1) {
        assert(w.columns == (width == 900 ? 2 : 1));
        checkBounds(gtk_grid_get_child_at(GTK_GRID(w.grid), w.columns - 1, 0), width);
        checkBounds(w.later, width);
        checkBounds(w.batch, width);
        checkBounds(w.search, width);
        assert(!pango_layout_is_ellipsized(gtk_entry_get_layout(GTK_ENTRY(w.search))));
        checkBounds(w.nodeFilters[5], width);
      } else if (page == 4) {
        checkBounds(w.connectionNext, width);
        checkBounds(w.connectionStats[3], width);
      } else if (page == 3) {
        assert(!pango_layout_is_ellipsized(gtk_entry_get_layout(GTK_ENTRY(w.filter))));
        assert(gtk_text_view_get_wrap_mode(GTK_TEXT_VIEW(w.logView)) == GTK_WRAP_WORD_CHAR);
        checkBounds(w.logView, width);
      } else if (page == 2) {
        checkBounds(w.autoConnect, width);
        gtk_stack_set_visible_child_name(GTK_STACK(w.settingsStack), "network");
        settle();
        checkBounds(w.overrideButton, width);
        gtk_stack_set_visible_child_name(GTK_STACK(w.settingsStack), "protocol");
        settle();
        checkBounds(w.cos, width);
        assert(gtk_widget_get_allocated_width(w.cos) == gtk_widget_get_allocated_width(w.agent));
        gtk_stack_set_visible_child_name(GTK_STACK(w.settingsStack), "account");
        snapshot(("account-" + to_string(width) + ".png").c_str());
        checkBounds(w.logout, width);
      }
    }
  }
  assert(gtk_combo_box_set_active_id(GTK_COMBO_BOX(w.group), previousGroup.c_str()));
  w.client.groups.erase(flagGroup);
  w.render();
  gtk_window_resize(GTK_WINDOW(w.win), 900, 600);
  w.switchPage(1);
  settle();
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.sortBy), 2);
  gtk_button_clicked(GTK_BUTTON(w.later));
  assert(w.offset == 30);
  gtk_button_clicked(GTK_BUTTON(w.nodeFilters[1]));
  assert(!w.offset && !gtk_widget_get_visible(w.pager));
  shown.names.resize(originalSize);
  gtk_button_clicked(GTK_BUTTON(w.nodeFilters[0]));
  w.client.options.trojanHosts = snapshotHosts(bundledEndpoints);
  w.client.matched["Local"] = "local.invalid";
  w.render();
  assert(gtk_widget_get_visible(w.routeAction) &&
         string(gtk_button_get_label(GTK_BUTTON(w.routeAction))) == "重新优选");
  {
    auto &current = w.client.groups.at(w.client.primaryGroup()).current;
    auto priorNode = exchange(current, "Local");
    bool priorTun = exchange(w.client.options.tun, true);
    auto previousQuality = w.client.quality;
    w.client.quality.bind({{"Local", "fixture"}});
    w.watch.track("Local", w.client.generation, 100);
    w.staleRouteTest = false;
    auto probe = [&](int at, int delay) {
      promise<int> result;
      w.routeTest = result.get_future();
      if (delay == -1) result.set_exception(make_exception_ptr(TransportError(CURLE_OPERATION_TIMEDOUT)));
      else result.set_value(delay);
      w.monitorRoute(at);
      assert(!w.job.valid() && !w.routeTest.valid());
    };
    probe(160, -2);
    const int confirmAt = 160 + RouteWatch::confirmSeconds;
    assert(w.watch.confirming && w.watch.next == confirmAt);
    probe(confirmAt, -1);
    const int retryAt = confirmAt + 10;
    assert(w.watch.confirming && w.watch.next == retryAt);
    assert(w.client.quality.recent("Local", time(nullptr)).empty());
    probe(retryAt, 112);
    auto samples = w.client.quality.recent("Local", time(nullptr));
    assert(samples.size() == 1 && samples.front().ms == 112);
    assert(samples.front().target[0] == -2 && samples.front().target[1] == 112);
    assert(!w.watch.confirming && w.watch.next == retryAt + 60);
    probe(retryAt + 60, 0);
    assert(w.watch.confirming);
    promise<int> older;
    w.routeTest = older.get_future();
    promise<Client::Measurements> manual;
    w.testing = manual.get_future();
    w.testGeneration = w.client.generation;
    w.testNode = "Local";
    manual.set_value({{"Local", 96}});
    w.finishTest();
    older.set_value(0);
    w.monitorRoute(250);
    assert(!w.watch.confirming && !w.job.valid() && !w.routeTest.valid());
    assert(w.client.delays.at("Local") == 96);
    assert(w.client.quality.recent("Local", time(nullptr)).size() == 2);
    w.staleRouteTest = false;
    promise<int> olderFailure;
    w.routeTest = olderFailure.get_future();
    promise<Client::Measurements> failedManual;
    w.testing = failedManual.get_future();
    w.testGeneration = w.client.generation;
    w.testNode = "Local";
    failedManual.set_value({{"Local", 0}});
    w.finishTest();
    olderFailure.set_value(11);
    w.monitorRoute(251);
    assert(!w.routeTest.valid() && w.client.delays.at("Local") == 0);
    w.client.quality = move(previousQuality);
    w.client.options.tun = priorTun;
    current = priorNode;
    w.watch = {};
  }
  if (w.connected()) {
    auto original = w.lastExit;
    w.lastExit = {"连接超时", "连接超时"};
    w.displayConnection();
    assert(gtk_widget_get_visible(w.exitPick) && gtk_widget_get_visible(w.exitDiagnose));
    assert(string(gtk_menu_item_get_label(GTK_MENU_ITEM(w.trayState))).find("出站异常") != string::npos);
    w.switchPage(0);
    snapshot("failed-exit-check.png");
    gtk_button_clicked(GTK_BUTTON(w.exitDiagnose));
    assert(w.job.valid() && w.page == 0 && gtk_widget_get_visible(w.overviewDiagnosis));
    while (w.job.valid()) gtk_main_iteration();
    assert(string(gtk_label_get_text(GTK_LABEL(w.overviewDiagnosis))).find("混合端口") != string::npos);
    snapshot("diagnostic-check.png");
    gtk_widget_hide(w.overviewDiagnosis);
    w.lastExit = original;
    w.switchPage(1);
  }
  w.client.matched.clear();
  w.client.options.trojanHosts.reset();
  w.render();
  gtk_button_clicked(GTK_BUTTON(w.themeButtons[2]));
  w.switchPage(2);
  for (auto widget : {w.atLogin, w.autoConnect}) {
    gtk_switch_set_active(GTK_SWITCH(widget), true);
    assert(widget == w.atLogin
               ? w.client.autostart.enabled()
               : num(parse(readFile(w.client.cfg / "settings.json")).get(),
                     "auto_connect") == 1);
    gtk_switch_set_active(GTK_SWITCH(widget), false);
  }
  gtk_switch_set_active(GTK_SWITCH(w.tunPreference), true);
  assert(w.client.preferTun && !w.client.options.tun);
  gtk_switch_set_active(GTK_SWITCH(w.tunPreference), false);
  assert(!w.client.preferTun && !w.client.options.tun);
  assert(!w.client.closeOld);
  gtk_switch_set_active(GTK_SWITCH(w.closeOldToggle), true);
  assert(w.client.closeOld && num(parse(readFile(w.client.cfg / "settings.json")).get(),
                                  "close_old_connections"));
  gtk_switch_set_active(GTK_SWITCH(w.closeOldToggle), false);
  assert(!w.client.closeOld);
  // A regular file in place of the config directory forces a save error.
  auto originalConfig = w.client.cfg;
  w.client.cfg = settings;
  gtk_switch_set_active(GTK_SWITCH(w.closeOldToggle), true);
  assert(!w.client.closeOld && !checked(w.closeOldToggle));
  assert(!gtk_switch_get_state(GTK_SWITCH(w.closeOldToggle)));
  w.client.cfg = originalConfig;
  snapshot("settings-check.png");
  gtk_stack_set_visible_child_name(GTK_STACK(w.settingsStack), "network");
  checkOverrideEditor(w);
  auto advanced = gtk_widget_get_ancestor(w.advancedFields.at("nameserver"), GTK_TYPE_EXPANDER);
  assert(advanced && w.advancedFields.size() == Network::schema().size());
  gtk_expander_set_expanded(GTK_EXPANDER(advanced), true);
  auto scrolled = gtk_widget_get_ancestor(advanced, GTK_TYPE_SCROLLED_WINDOW);
  assert(scrolled);
  snapshot("expanded-check.png");
  auto adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled));
  gtk_adjustment_set_value(adjustment, 500);
  snapshot("advanced-check.png");
  gtk_adjustment_set_value(adjustment, 0);
  gtk_expander_set_expanded(GTK_EXPANDER(advanced), false);
  assert(!w.client.automatic() && !gtk_widget_is_sensitive(w.retryRoute));
  g_idle_add(+[](gpointer) -> gboolean {
    auto windows = gtk_window_list_toplevels();
    for (auto p = windows; p; p = p->next)
      if (GTK_IS_MESSAGE_DIALOG(p->data))
        gtk_dialog_response(GTK_DIALOG(p->data), GTK_RESPONSE_CANCEL);
    g_list_free(windows);
    return G_SOURCE_REMOVE;
  }, nullptr);
  gtk_button_clicked(GTK_BUTTON(w.autoRoute));
  assert(!w.client.automatic());
  gtk_widget_grab_focus(w.autoRoute);
  snapshot("auto-route-check.png");
  assert(!w.job.valid());
  gtk_button_clicked(GTK_BUTTON(w.nav[4]));
  settle();
  assert(w.connectionGeneration == w.client.generation);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.connectionPause), true);
  ConnectionList open;
  open.up = 1638400;
  open.down = 10485760;
  open.rows = {{"a", "files.example:443", "tcp", {"测试节点 A", "Test"}, 10240, 65536},
               {"b", "assets.example:443", "tcp", {"DIRECT"}, 2048, 8192}};
  open.rows.front().ip = "2001:db8::7";
  auto sampleConnections = [&](double when) {
    open.sampledAt = when;
    w.updateConnections(open);
  };
  sampleConnections(100);
  assert(gtk_widget_is_sensitive(w.connectionCloseAll) && gtk_widget_is_sensitive(w.connectionReset));
  assert(string(gtk_label_get_text(GTK_LABEL(w.connectionHint))).find("已暂停") != string::npos);
  auto speedLabel = w.tiles.front().speed;
  auto secondRoot = w.tiles.back().root;
  open.rows[0].down += 204800;
  // Deliver an old snapshot through the real polling path. Only its
  // acquisition time should affect the rate, regardless of GTK delay.
  open.sampledAt = 102;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.connectionPause), false);
  promise<ConnectionList> acquired;
  w.loadingConnections = acquired.get_future();
  w.loadingGeneration = w.connectionGeneration;
  w.nextConnections = Window::monotonicSeconds() + 60;
  acquired.set_value(open);
  w.pollConnections();
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.connectionPause), true);
  assert(w.tiles.front().speed == speedLabel);
  assert(string(gtk_label_get_text(GTK_LABEL(speedLabel))).find("100.0 KiB/s") != string::npos);
  open.rows[0].id = "a2";
  sampleConnections(104);
  assert(w.tiles.back().root == secondRoot);
  auto ordered = gtk_container_get_children(GTK_CONTAINER(w.connectionRows));
  assert(ordered->data == w.tiles.front().root && ordered->next->data == secondRoot);
  g_list_free(ordered);
  assert(w.tiles.front().id == "a2" && w.activeConnections.rows.front().upRate < 0);
  assert(string(gtk_label_get_text(GTK_LABEL(w.tiles.front().speed))) == "等待下一次采样");
  open.rows[0].id = "a";
  open.rows[0].down -= 204800;
  sampleConnections(106);
  open.rows[0].down += 204800;
  sampleConnections(108);
  assert(string(gtk_label_get_text(GTK_LABEL(w.tiles.front().speed))).find("100.0 KiB/s") != string::npos);
  gtk_entry_set_text(GTK_ENTRY(w.connectionSearch), "files");
  auto rows = gtk_container_get_children(GTK_CONTAINER(w.connectionRows));
  assert(g_list_length(rows) == 1);
  g_list_free(rows);
  gtk_entry_set_text(GTK_ENTRY(w.connectionSearch), "2001:DB8::7");
  assert(w.tiles.size() == 1 && w.tiles.front().id == "a");
  gtk_entry_set_text(GTK_ENTRY(w.connectionSearch), "");
  snapshot("connections-check.png");
  for (int i = 100; i < 131; ++i)
    open.rows.push_back({"c" + to_string(i), "other.example", "tcp", {}, 0, 0});
  sampleConnections(110);
  settle();
  auto connectionScroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w.connectionScroll));
  gtk_adjustment_set_value(connectionScroll, 120);
  open.rows.back().up = 4096;
  sampleConnections(112);
  assert(gtk_adjustment_get_value(connectionScroll) == 120);
  gtk_button_clicked(GTK_BUTTON(w.connectionNext));
  assert(gtk_adjustment_get_value(connectionScroll) == 0);
  assert(w.tiles.size() == 3 && w.tiles.back().id == "c130");
  assert(string(gtk_label_get_text(GTK_LABEL(w.tiles.back().speed))).find("2.0 KiB/s") != string::npos);
  open.rows.resize(2);
  sampleConnections(114);
  assert(w.connectionOffset == 0 && w.tiles.size() == 2);
  // Finish a stale read after a pause/resume cycle, before the next poll.
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.connectionPause), false);
  promise<ConnectionList> delayedList;
  w.loadingConnections = delayedList.get_future();
  w.loadingGeneration = w.connectionGeneration;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.connectionPause), true);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.connectionPause), false);
  w.nextConnections = Window::monotonicSeconds() + 60;
  delayedList.set_value(ConnectionList{});
  w.pollConnections();
  assert(w.tiles.size() == 2 && !w.loadingConnections.valid());
  string summary = gtk_label_get_text(GTK_LABEL(w.connectionSummary));
  promise<ConnectionList> failure;
  w.loadingConnections = failure.get_future();
  w.loadingGeneration = w.connectionGeneration;
  w.refreshAfterClose();
  assert(!w.nextConnections && !w.loadingGeneration);
  w.nextConnections = Window::monotonicSeconds() + 60;
  failure.set_exception(make_exception_ptr(Error("stale")));
  w.pollConnections();
  assert(summary == gtk_label_get_text(GTK_LABEL(w.connectionSummary)));
  gtk_entry_set_text(GTK_ENTRY(w.connectionSearch), "no-match");
  assert(w.tiles.empty() && w.connectionEmpty);
  assert(string(gtk_label_get_text(GTK_LABEL(w.connectionMessage))) == "没有匹配的连接");
  gtk_entry_set_text(GTK_ENTRY(w.connectionSearch), "");
  assert(w.tiles.size() == 2 && !w.connectionEmpty);
  open.rows.clear();
  sampleConnections(116);
  assert(!gtk_widget_is_sensitive(w.connectionCloseAll) && gtk_widget_is_sensitive(w.connectionReset));
  assert(string(gtk_label_get_text(GTK_LABEL(w.connectionMessage))) == "暂无活动连接");
  w.switchPage(2);
  settle();
  assert(w.activeConnections.rows.empty());
  g_signal_emit_by_name(g_network_monitor_get_default(), "network-changed", FALSE);
  auto offlineAt = w.network.due;
  w.monitorRoute(offlineAt);
  assert(w.offline && !w.job.valid());
  g_signal_emit_by_name(g_network_monitor_get_default(), "network-changed", TRUE);
  auto restoredAt = w.network.due;
  w.monitorRoute(restoredAt - 1);
  assert(w.network.due && !w.offline);
  w.monitorRoute(restoredAt);
  assert(!w.network.due && (!w.connected() || w.exitPending));
  w.services = Services::fromConfig(
      parse(
          R"({"notice":1,"OnlineTicket":1,"Customer":"https://help.example","InviteLink":"https://invite.example/?code=","TrafficDetails":0})")
          .get());
  w.client.host = "https://test.example";
  int submitted = 0;
  w.client.send = [&](string url, string method, string body, string auth,
                      string) -> Response {
    assert(auth == "Authorization: demo");
    if (method == "POST") {
      auto j = parse(body);
      assert(val(j.get(), "message") == "sample message");
      assert(url == "https://test.example/api/v1/user/ticket/reply" &&
             num(j.get(), "id") == 7);
      ++submitted;
      return Response{R"({"data":true})"};
    }
    if (url.find("notice/fetch") != string::npos)
      return Response{
          R"({"data":[{"title":"测试公告","content":"sample notice"}]})"};
    if (url.find("ticket/fetch?id=7") != string::npos)
      return Response{
          R"({"data":{"message":[{"message":"测试回复","is_me":0}]}})"};
    assert(url.find("ticket/fetch") != string::npos);
    return Response{R"({"data":[{"id":7,"subject":"测试工单"}]})"};
  };
  w.render();
  assert(gtk_widget_get_visible(w.support) &&
         !gtk_widget_get_visible(w.trafficDetails));
  auto waitForJob = [&] {
    while (w.job.valid())
      gtk_main_iteration();
  };
  gtk_button_clicked(GTK_BUTTON(w.notices));
  waitForJob();
  assert(gtk_widget_get_visible(w.serviceScroll));
  gtk_button_clicked(GTK_BUTTON(w.tickets));
  waitForJob();
  assert(w.ticketIds.size() == 1);
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.ticketChoice), 1);
  waitForJob();
  assert(w.selectedTicket() == 7 && !gtk_widget_get_visible(w.ticketTitle));
  gtk_widget_grab_focus(w.ticketMessage);
  snapshot("support-check.png");
  gtk_entry_set_text(GTK_ENTRY(w.ticketMessage), "sample message");
  gtk_button_clicked(GTK_BUTTON(w.ticketSend));
  waitForJob();
  assert(submitted == 1 && entry(w.ticketMessage).empty());
  assert(w.logText().find("sample message") == string::npos);
  cout << "Startup preferences and service checks passed" << endl;
  auto buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w.logView));
  auto length = gtk_text_buffer_get_char_count(buffer);
  w.log("Background log");
  assert(gtk_text_buffer_get_char_count(buffer) == length);
  w.switchPage(3);
  assert(gtk_text_buffer_get_char_count(buffer) == g_utf8_strlen(w.logText().c_str(), -1));
  w.log("未检测到 TUN 权限（测试）", "WARN");
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.level), 2);
  assert(w.logText().find("WARN") != string::npos &&
         w.logText().find("INFO") == string::npos);
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.level), 0);
  snapshot("logs-check.png");
  w.switchPage(0);
  snapshot("dark-check.png");
  gtk_window_resize(GTK_WINDOW(w.win), 1160, 700);
  w.switchPage(1);
  snapshot("wide-check.png");
  assert(w.columns == 3);
  if (getenv("FREECAT_TEST_PROXY")) {
    command({"gsettings", "set", "org.gnome.system.proxy.https", "host",
             "'edited.example'"});
    gtk_menu_item_activate(GTK_MENU_ITEM(w.trayConnect));
    while (w.job.valid())
      gtk_main_iteration();
    assert(!w.client.pid && !w.connected());
    assert(command({"gsettings", "get", "org.gnome.system.proxy", "mode"})
               .find("none") != string::npos);
    assert(command({"gsettings", "get", "org.gnome.system.proxy.http",
                    "host"}) == "'prior.example'\n");
    assert(command({"gsettings", "get", "org.gnome.system.proxy.http",
                    "port"}) == "8123\n");
    assert(command({"gsettings", "get", "org.gnome.system.proxy.https",
                    "host"}) == "'edited.example'\n");
    assert(command({"gsettings", "get", "org.gnome.system.proxy",
                    "ignore-hosts"}) == "['prior.example']\n");
    cout << "Connection and tray disconnect passed" << endl;
  }
  // Simulate the desktop host attaching and disappearing on a headless display.
  gtk_switch_set_active(GTK_SWITCH(w.closeToTray), true);
  assert(w.client.closeToTray);
  gtk_window_close(GTK_WINDOW(w.win));
  settle();
  assert(!quitting && gtk_widget_get_visible(w.win));
  w.present();
  g_signal_emit_by_name(w.indicator, APP_INDICATOR_SIGNAL_CONNECTION_CHANGED,
                        TRUE);
  gtk_window_close(GTK_WINDOW(w.win));
  settle();
  assert(!quitting && !gtk_widget_get_visible(w.win));
  w.present();
  gtk_switch_set_active(GTK_SWITCH(w.closeToTray), false);
  gtk_button_clicked(GTK_BUTTON(w.trayButton));
  assert(!gtk_widget_get_visible(w.win));
  settle();
  assert(w.scheduledInterval == 250);
  w.switchPage(3);
  auto beforeHidden = w.displayedLogs;
  w.log("hidden event");
  assert(w.displayedLogs == beforeHidden);
  w.work("后台任务测试", [] {});
  while (w.job.valid()) gtk_main_iteration();
  assert(gtk_widget_is_sensitive(w.panel));
  gtk_menu_item_activate(GTK_MENU_ITEM(w.trayToggle));
  assert(gtk_widget_get_visible(w.win));
  assert(w.displayedLogs.find("hidden event") != string::npos);
  settle();
  settle();
  assert(w.scheduledInterval == 40);
  gtk_button_clicked(GTK_BUTTON(w.trayButton));
  g_signal_emit_by_name(w.indicator, APP_INDICATOR_SIGNAL_CONNECTION_CHANGED,
                        FALSE);
  assert(gtk_widget_get_visible(w.win));
  cout << "Tray visibility checks passed" << endl;
  if (!w.client.pid) {
    gtk_button_clicked(GTK_BUTTON(w.power));
    w.switchPage(3);
    assert(gtk_widget_is_sensitive(w.logView));
    while (w.job.valid())
      gtk_main_iteration();
    assert(w.client.pid && !w.client.groups.empty());
    w.client.stop();
  }
  if (w.client.pid) w.client.stop();
  {
    auto originalExecute = w.client.desktop.execute;
    auto originalAutomatic = w.client.options.trojanHosts;
    w.client.options.trojanHosts = snapshotHosts(bundledEndpoints);
    w.client.desktop.active = true;
    w.client.desktop.changes = {{"", "mode", "none", "manual"}};
    w.client.desktop.execute = [](vector<string>) -> string { throw Error("isolated restore failure"); };
    w.handleCoreExit(Window::monotonicSeconds(), Reconnect{false, true}, true);
    assert(w.reconnect.pending() && !w.client.pid);
    waitForJob();
    assert(w.reconnect.pending());
    w.client.desktop.active = false;
    w.client.desktop.changes.clear();
    w.client.desktop.execute = move(originalExecute);
    w.client.options.trojanHosts = move(originalAutomatic);
  }
  auto previousLog = w.client.coreLog;
  caption(w.diagnosis, "old session");
  gtk_widget_show(w.diagnosis);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.pause), true);
  gtk_entry_set_text(GTK_ENTRY(w.filter), "hidden event");
  auto answerLogout = [&](int response) {
    g_idle_add(+[](gpointer data) -> gboolean {
      auto windows = gtk_window_list_toplevels();
      for (auto p = windows; p; p = p->next)
        if (GTK_IS_MESSAGE_DIALOG(p->data))
          gtk_dialog_response(GTK_DIALOG(p->data), GPOINTER_TO_INT(data));
      g_list_free(windows);
      return G_SOURCE_REMOVE;
    }, GINT_TO_POINTER(response));
    gtk_button_clicked(GTK_BUTTON(w.logout));
  };
  answerLogout(GTK_RESPONSE_CANCEL);
  assert(!w.client.jwt.empty() && !w.job.valid());
  answerLogout(GTK_RESPONSE_OK);
  waitForJob();
  previousLog->append("old core event");
  w.tick();
  assert(w.client.jwt.empty() && !w.client.pid && w.client.protocols.empty());
  assert(!w.client.usedBytes && !w.client.totalBytes && !w.client.expires && !w.client.expiryKnown);
  assert(w.logText().find("hidden event") == string::npos &&
         w.logText().find("old core event") == string::npos);
  assert(!checked(w.pause) && entry(w.filter).empty() && !gtk_widget_get_visible(w.diagnosis));
  assert(string(gtk_label_get_text(GTK_LABEL(w.diagnosis))).empty());
  gtk_window_close(GTK_WINDOW(w.win));
  gtk_main();
  w.client.stop();
}
