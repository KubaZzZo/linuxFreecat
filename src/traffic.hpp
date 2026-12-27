#pragma once
#include "io.hpp"
#include <cmath>
#include <deque>

struct Traffic {
  struct Sample {
    double time, up, down;
  };
  deque<Sample> samples;
  pid_t owner = 0;
  static double now() { return g_get_monotonic_time() / 1000000.; }
  static string speed(double bytes) {
    char buf[64];
    const char *unit = "KiB/s";
    double divisor = 1024;
    if (bytes >= 1048576) {
      unit = "MiB/s";
      divisor = 1048576;
    }
    if (bytes >= 1073741824) {
      unit = "GiB/s";
      divisor = 1073741824;
    }
    snprintf(buf, sizeof buf, "%.1f %s", bytes / divisor, unit);
    return buf;
  }
  static string downloadTest(int port) {
    constexpr size_t bytes = 1 << 20;
    auto started = now();
    auto response = request("https://speed.cloudflare.com/__down?bytes=" + to_string(bytes),
                            "GET", "", "", false, "FreeCat", port);
    auto elapsed = now() - started;
    if (response.status != 200 || response.data.size() != bytes || elapsed <= 0)
      throw Error("下载测速响应异常，未收到完整的 1 MiB 数据");
    return "混合端口 · Cloudflare 下载均速 " + speed(bytes / elapsed) + "（含建连时间）";
  }
  void push(Sample s) {
    while (!samples.empty() && s.time - samples.front().time > 60)
      samples.pop_front();
    samples.push_back(s);
  }
  void draw(GtkWidget *area, cairo_t *cr) {
    auto ctx = gtk_widget_get_style_context(area);
    auto color = [&](const char *name, double opacity) {
      GdkRGBA c{};
      gtk_style_context_lookup_color(ctx, name, &c);
      cairo_set_source_rgba(cr, c.red, c.green, c.blue, opacity);
    };
    double w = gtk_widget_get_allocated_width(area) - 2,
           h = gtk_widget_get_allocated_height(area) - 5;
    if (w < 1 || h < 1)
      return;
    cairo_translate(cr, 1, 2.5);
    color("line", 1);
    cairo_set_line_width(cr, 1);
    for (int i = 0; i < 3; i++) {
      double y = round(i * h / 2);
      cairo_move_to(cr, 0, y);
      cairo_line_to(cr, w, y);
    }
    cairo_stroke(cr);
    double maxRate = 1024, end = now();
    for (auto s : samples)
      if (end - s.time <= 60)
        maxRate = max({maxRate, s.up, s.down});
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    for (bool down : {true, false}) {
      const char *key = down ? "accent" : "upload";
      double prev = -1, x = 0, y = 0;
      for (auto s : samples) {
        if (end - s.time > 60)
          continue;
        x = w * (1 - (end - s.time) / 60);
        y = h * (1 - .94 * (down ? s.down : s.up) / maxRate);
        if (prev < 0 || s.time - prev > 5)
          cairo_move_to(cr, x, y);
        else
          cairo_line_to(cr, x, y);
        prev = s.time;
      }
      color(key, 1);
      cairo_set_line_width(cr, 1.9);
      cairo_stroke(cr);
      if (prev >= 0) {
        cairo_arc(cr, x, y, 2.5, 0, 6.284);
        cairo_fill(cr);
      }
    }
  }
};
