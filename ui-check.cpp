#define main desktopMain
#include "freecat.cpp"
#include <cassert>
#undef main
int main(int argc, char **argv) {
  umask(0077);
  curl_global_init(CURL_GLOBAL_DEFAULT);
  gtk_init(&argc, &argv);
  if (!getenv("FREECAT_TEST_HOME") ||
      string(getenv("FREECAT_TEST_HOME")) != g_get_user_config_dir() ||
      string(getenv("FREECAT_TEST_HOME")) != g_get_user_data_dir())
    return 2;
  Window w;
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
    gdk_pixbuf_save(image, filename, "png", nullptr, nullptr);
    g_object_unref(image);
  };
  while (w.job.valid()) {
    gtk_main_iteration();
  }
  cout << gtk_label_get_text(GTK_LABEL(w.status)) << endl;
  snapshot("login-check.png");
  w.client.email = "demo@example.invalid";
  w.client.jwt = "demo";
  w.client.due = time(nullptr) + 3600;
  w.client.plan = "剩余 78.23 GiB    已用 14.90 / 93.13 GiB    ·    不限时";
  w.client.fraction = .84;
  w.client.hasPlan = true;
  w.client.usedBytes = 16000000000;
  w.client.totalBytes = 100000000000;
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
  assert(app_indicator_get_status(w.indicator) == APP_INDICATOR_STATUS_ACTIVE);
  gtk_button_clicked(GTK_BUTTON(w.modes[0]));
  assert(w.job.valid());
  while (w.job.valid())
    gtk_main_iteration();
  assert(w.client.options.mode == "rule");
  assert(!w.client.exited());
  w.next = time(nullptr) + 60;
  while (w.meter.valid())
    gtk_main_iteration();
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
  snapshot("panel-check.png");
  assert(gtk_widget_get_allocated_width(w.win) == 900 &&
         gtk_widget_get_allocated_height(w.win) == 600);
  w.showNotice("上游版本变化 · "
               "3.2.0（测试）\n请关注接口变更。\nhttps://example.org/download");
  snapshot("notice-check.png");
  assert(gtk_widget_get_visible(w.banner));
  auto children = gtk_container_get_children(GTK_CONTAINER(w.banner));
  gtk_button_clicked(GTK_BUTTON(g_list_last(children)->data));
  g_list_free(children);
  assert(!gtk_widget_get_visible(w.banner));
  assert(gtk_window_get_title(GTK_WINDOW(w.win)));
  for (auto &[k, g] : w.client.groups) {
    for (int i = 0; i < 12; i++) {
      string n = "测试节点 • 0" + to_string(i) + " / 较长的节点名称";
      g.names.push_back(n);
      w.client.protocols[n] = "VLESS";
      w.client.delays[n] = i * 75;
    }
  }
  w.render();
  w.switchPage(1);
  assert(w.columns == 2);
  gtk_entry_set_text(GTK_ENTRY(w.search), "no-such-node");
  assert(gtk_widget_get_visible(w.empty));
  gtk_entry_set_text(GTK_ENTRY(w.search), "");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w.sortBy), true);
  assert(!gtk_widget_get_visible(w.empty));
  snapshot("nodes-check.png");
  gtk_combo_box_set_active(GTK_COMBO_BOX(w.theme), 2);
  w.switchPage(2);
  snapshot("settings-check.png");
  w.switchPage(3);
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
    gtk_menu_item_activate(GTK_MENU_ITEM(w.trayConnect));
    while (w.job.valid())
      gtk_main_iteration();
    assert(!w.client.pid && !w.connected());
    assert(command({"gsettings", "get", "org.gnome.system.proxy", "mode"})
               .find("none") != string::npos);
    cout << "Connection and tray disconnect passed" << endl;
  }
  // Simulate the desktop host attaching and disappearing on a headless display.
  g_signal_emit_by_name(w.indicator, APP_INDICATOR_SIGNAL_CONNECTION_CHANGED,
                        TRUE);
  gtk_button_clicked(GTK_BUTTON(w.trayButton));
  assert(!gtk_widget_get_visible(w.win));
  gtk_menu_item_activate(GTK_MENU_ITEM(w.trayToggle));
  assert(gtk_widget_get_visible(w.win));
  gtk_button_clicked(GTK_BUTTON(w.trayButton));
  g_signal_emit_by_name(w.indicator, APP_INDICATOR_SIGNAL_CONNECTION_CHANGED,
                        FALSE);
  assert(gtk_widget_get_visible(w.win));
  cout << "Tray visibility checks passed" << endl;
  gtk_window_close(GTK_WINDOW(w.win));
  gtk_main();
  w.client.stop();
}
