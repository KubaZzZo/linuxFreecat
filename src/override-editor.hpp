#pragma once

// The dialog owns a draft. Only the outer Save button triggers a core reload.
struct OverrideEditor {
  Overrides draft;
  Catalog catalog;
  W dialog, nodes, rules, error;

  static W create(W parent, const char *title, const char *accept, int height) {
    auto dlg = gtk_dialog_new_with_buttons(title, GTK_WINDOW(parent), GTK_DIALOG_MODAL,
        "取消", GTK_RESPONSE_CANCEL, accept, GTK_RESPONSE_OK, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 540, height);
    style(gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK), "primary");
    return dlg;
  }
  static W content(W dlg) {
    auto body = add(gtk_dialog_get_content_area(GTK_DIALOG(dlg)), box(nullptr, false, 10), true);
    gtk_container_set_border_width(GTK_CONTAINER(body), 14);
    return body;
  }
  static W message(W parent, const string &value) {
    auto w = style(label(parent, value), "small");
    gtk_label_set_ellipsize(GTK_LABEL(w), PANGO_ELLIPSIZE_NONE);
    gtk_label_set_line_wrap(GTK_LABEL(w), true);
    gtk_label_set_line_wrap_mode(GTK_LABEL(w), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(w), 50);
    return w;
  }
  static W control(W body, const char *title) {
    auto r = box(body, true, 8);
    gtk_widget_set_size_request(label(r, title), 126, -1);
    return r;
  }
  static W edit(W body, const char *title, const string &value, const char *hint = "", bool masked = false) {
    auto w = input(control(body, title), hint, true);
    atk_object_set_name(gtk_widget_get_accessible(w), title);
    if (masked) {
      gtk_entry_set_visibility(GTK_ENTRY(w), false);
      gtk_entry_set_input_purpose(GTK_ENTRY(w), GTK_INPUT_PURPOSE_PASSWORD);
    }
    gtk_entry_set_text(GTK_ENTRY(w), value.c_str());
    return w;
  }
  static W combo(W body, const char *title, const vector<string> &items, const string &value) {
    auto w = add(control(body, title), gtk_combo_box_text_new(), true);
    atk_object_set_name(gtk_widget_get_accessible(w), title);
    fitCombo(w);
    choices(w, items, value);
    return w;
  }
  W destination(W body, bool dialer, const string &current) {
    vector<string> items;
    if (dialer) items.push_back("直连（不使用前置代理）");
    else for (auto &p : draft.proxies) items.push_back(p.name);
    items.insert(items.end(), catalog.groups.begin(), catalog.groups.end());
    for (auto &n : catalog.nodes) if (!subscriptionNotice(n)) items.push_back(n);
    auto w = combo(body, dialer ? "前置代理" : "目标节点", items, current);
    // Never silently change a stale reference to the first item or direct.
    if (!current.empty() && find(items.begin() + int(dialer), items.end(), current) == items.end()) {
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(w), current.c_str(), ("已失效 · " + current).c_str());
      gtk_combo_box_set_active(GTK_COMBO_BOX(w), items.size());
    }
    return w;
  }
  static bool accept(W dlg, W body, Action commit) {
    auto problem = style(message(body, ""), "bad");
    gtk_widget_show_all(dlg);
    bool done = false;
    while (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
      try {
        commit();
        done = true;
        break;
      } catch (const Error &e) { caption(problem, e.what()); }
    }
    gtk_widget_destroy(dlg);
    return done;
  }
  void proxy(size_t index) {
    bool adding = index == draft.proxies.size();
    auto p = adding ? Overrides::Proxy{} : draft.proxies[index];
    auto dlg = create(dialog, adding ? "添加节点" : "编辑节点", "确定", -1);
    auto body = content(dlg);
    auto name = edit(body, "名称", p.name, "例如 示例出口");
    auto type = combo(body, "类型", {"socks5"}, p.type);
    auto server = edit(body, "服务器", p.server, "IP 地址或域名");
    auto port = edit(body, "端口", to_string(p.port));
    gtk_entry_set_input_purpose(GTK_ENTRY(port), GTK_INPUT_PURPOSE_DIGITS);
    auto user = edit(body, "用户名", p.username, "可选");
    auto password = edit(body, "密码", p.password, "可选", true);
    auto dialer = destination(body, true, p.dialer);
    message(body, "选择前置代理（dialer-proxy）后，先经过该订阅组或节点，再从此 SOCKS5 节点出站。");
    if (accept(dlg, body, [&] {
      auto digits = entry(port);
      if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != string::npos)
        throw Error("请填写 1–65535 之间的端口号");
      Overrides::Proxy next{entry(name), selected(type), entry(server), stoi(digits), entry(user), entry(password),
        gtk_combo_box_get_active(GTK_COMBO_BOX(dialer)) == 0 ? "" : selected(dialer)};
      Overrides{{next}, {}}.validate(catalog.nodes, catalog.groups);
      for (size_t i = 0; i < draft.proxies.size(); ++i)
        if (i != index && draft.proxies[i].name == next.name) throw Error("自定义节点名称重复");
      if (adding) draft.proxies.push_back(next);
      else {
        draft.proxies[index] = next;
        if (draft.sync.target == p.name) draft.sync.target = next.name;
        for (auto &rule : draft.rules) if (rule.target == p.name) rule.target = next.name;
      }
    })) refresh();
  }
  void rule(size_t index) {
    bool adding = index == draft.rules.size();
    auto r = adding ? Overrides::Rule{} : draft.rules[index];
    auto dlg = create(dialog, adding ? "添加规则" : "编辑规则", "确定", -1);
    auto body = content(dlg);
    auto type = combo(body, "规则类型", {"DOMAIN-SUFFIX", "DOMAIN", "DOMAIN-KEYWORD"}, r.type);
    auto value = edit(body, "域名或关键词", r.value, "例如 example.com");
    auto target = destination(body, false, r.target);
    auto dns = add(body, gtk_check_button_new_with_label("加密 DNS 也走目标节点（需开启 DNS 防泄漏）"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dns), r.dnsViaTarget);
    message(body, "DOMAIN-SUFFIX 匹配主域和子域，DOMAIN 只匹配完整域名，DOMAIN-KEYWORD 匹配包含关键词的域名。");
    if (accept(dlg, body, [&] {
      Overrides::Rule next{selected(type), entry(value), selected(target), checked(dns)};
      if (next.target.empty()) throw Error("请先同步订阅或添加自定义节点");
      Overrides{draft.proxies, {next}}.validate(catalog.nodes, catalog.groups);
      if (adding) draft.addManual(next);
      else {
        const auto &old = draft.rules[index];
        if (old.text() != next.text() || old.dnsViaTarget != next.dnsViaTarget) {
          draft.detach(index);
          draft.rules[index] = next;
        }
      }
    })) refresh();
  }
  void refresh() {
    caption(error, "");
    for (auto parent : {nodes, rules})
      gtk_container_foreach(GTK_CONTAINER(parent), +[](W w, gpointer) { gtk_widget_destroy(w); }, nullptr);
    if (draft.proxies.empty()) message(nodes, "尚未添加自定义节点");
    for (size_t i = 0; i < draft.proxies.size(); ++i) {
      auto &p = draft.proxies[i];
      auto r = row(nodes, p.name, p.type + " · " + p.server + ":" + to_string(p.port) +
                   (p.dialer.empty() ? " · 直连" : " · 经 " + p.dialer));
      button(r, "编辑", [this, i] { proxy(i); });
      button(r, "删除", [this, i] {
        auto &name = draft.proxies[i].name;
        if (any_of(draft.rules.begin(), draft.rules.end(), [&](auto &rule) { return rule.target == name; })) {
          caption(error, "请先删除或修改指向此节点的规则");
          return;
        }
        if (draft.sync.target == name) draft.sync = {};
        draft.proxies.erase(draft.proxies.begin() + i);
        refresh();
      });
    }
    if (draft.rules.empty()) message(rules, "尚未添加优先规则");
    for (size_t i = 0; i < draft.rules.size(); ++i) {
      auto &rule = draft.rules[i];
      auto r = row(rules, rule.value, rule.type + " → " + rule.target + (rule.dnsViaTarget ? " · 含 DNS" : "") +
                   (rule.managed ? " · OpenAI 同步" : ""));
      if (i) button(r, "上移", [this, i] {
        swap(draft.rules[i], draft.rules[i - 1]);
        refresh();
      });
      button(r, "编辑", [this, i] { this->rule(i); });
      button(r, "删除", [this, i] { draft.detach(i); draft.rules.erase(draft.rules.begin() + i); refresh(); });
    }
    gtk_widget_show_all(nodes);
    gtk_widget_show_all(rules);
  }
  bool run(W parent, Client &client, const future<void> &job) {
    catalog = client.subscriptionCatalog();
    string warning = client.overrideWarning;
    try { draft = client.savedOverrides(); }
    catch (const Error &e) { warning = string(e.what()) + "，保存将替换损坏的覆写。"; }
    dialog = create(parent, "自定义覆写", "保存并应用", 500);
    auto body = content(dialog);
    message(body, "仅规则模式按以下顺序匹配，未命中时继续使用订阅规则。");
    if (!warning.empty()) style(message(body, warning), "warn");
    auto scroll = add(body, gtk_scrolled_window_new(nullptr, nullptr), true);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    auto list = box(nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    auto section = [&](const char *title, const char *action, Action addItem) {
      auto panel = card(list);
      auto head = box(panel, true);
      style(label(head, title, true), "sub");
      button(head, action, move(addItem));
      return box(panel, false, 8);
    };
    nodes = section("自定义节点", "添加节点", [this] { proxy(draft.proxies.size()); });
    rules = section("优先规则", "添加规则", [this] { rule(draft.rules.size()); });
    error = style(message(body, ""), "bad");
    refresh();
    gtk_widget_show_all(dialog);
    bool save = false;
    while (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
      if (job.valid()) { caption(error, "正在处理网络操作，请稍后再保存"); continue; }
      try {
        catalog = client.subscriptionCatalog();
        draft.validate(catalog.nodes, catalog.groups);
        save = true;
        break;
      } catch (const exception &e) { caption(error, e.what()); }
    }
    gtk_widget_destroy(dialog);
    return save;
  }
};
