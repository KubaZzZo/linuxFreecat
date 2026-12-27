#pragma once
#include <gtk/gtk.h>
#include <string>

namespace ui {
// Theme-independent symbolic icons in a 20-unit coordinate system.
enum class Icon { Overview, Nodes, Settings, Logs, Connections, Tray, Minimize, Maximize, Close, Copy };

inline GtkWidget *icon(Icon kind, int size = 18) {
  auto area = gtk_drawing_area_new();
  gtk_widget_set_size_request(area, size, size);
  gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
  gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
  g_signal_connect(area, "draw", G_CALLBACK(+[](GtkWidget *w, cairo_t *cr, gpointer data) -> gboolean {
    auto ctx = gtk_widget_get_style_context(w);
    GdkRGBA color;
    gtk_style_context_get_color(ctx, gtk_style_context_get_state(ctx), &color);
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_scale(cr, gtk_widget_get_allocated_width(w) / 20., gtk_widget_get_allocated_height(w) / 20.);
    cairo_set_line_width(cr, 1.7);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    auto stroke = [&](int x, int y, int u, int v) {
      cairo_move_to(cr, x, y);
      cairo_line_to(cr, u, v);
    };
    auto circle = [&](int x, int y) {
      cairo_new_sub_path(cr);
      cairo_arc(cr, x, y, 2, 0, 2 * G_PI);
    };
    switch (static_cast<Icon>(GPOINTER_TO_INT(data))) {
    case Icon::Overview:
      for (int x = 3; x <= 11; x += 8)
        for (int y = 3; y <= 11; y += 8) cairo_rectangle(cr, x, y, 6, 6);
      break;
    case Icon::Nodes:
      circle(10, 4); circle(4, 15); circle(16, 15);
      stroke(9, 6, 5, 13); stroke(11, 6, 15, 13); stroke(6, 15, 14, 15);
      break;
    case Icon::Connections:
      stroke(3, 6, 17, 6); cairo_line_to(cr, 13, 2);
      stroke(17, 14, 3, 14); cairo_line_to(cr, 7, 18);
      break;
    case Icon::Settings:
      circle(7, 6); circle(13, 14);
      stroke(2, 6, 5, 6); stroke(9, 6, 18, 6);
      stroke(2, 14, 11, 14); stroke(15, 14, 18, 14);
      break;
    case Icon::Logs:
      cairo_rectangle(cr, 4, 2, 12, 16);
      stroke(7, 6, 13, 6); stroke(7, 10, 13, 10); stroke(7, 14, 11, 14);
      break;
    case Icon::Tray:
      stroke(10, 2, 10, 12); stroke(6, 8, 10, 12); cairo_line_to(cr, 14, 8);
      stroke(3, 13, 3, 17); cairo_line_to(cr, 17, 17); cairo_line_to(cr, 17, 13);
      break;
    case Icon::Minimize: stroke(3, 14, 17, 14); break;
    case Icon::Maximize: cairo_rectangle(cr, 4, 4, 12, 12); break;
    case Icon::Close: stroke(4, 4, 16, 16); stroke(4, 16, 16, 4); break;
    case Icon::Copy:
      cairo_rectangle(cr, 7, 7, 10, 10);
      stroke(3, 13, 3, 3); cairo_line_to(cr, 13, 3);
      break;
    }
    cairo_stroke(cr);
    return TRUE;
  }), GINT_TO_POINTER(static_cast<int>(kind)));
  return area;
}

// Never use formatted text as a controller key.
struct RouteLabel {
  std::string region, name;
  std::string text() const {
    if (region.empty()) return name.empty() ? "未命名线路" : name;
    return name.empty() ? region : region + " · " + name;
  }
};

inline RouteLabel routeLabel(const std::string &raw) {
  RouteLabel out;
  auto regional = [](gunichar c) { return c >= 0x1f1e6 && c <= 0x1f1ff; };
  for (auto p = raw.c_str(); *p; ) {
    auto c = g_utf8_get_char_validated(p, -1);
    if (c == gunichar(-1) || c == gunichar(-2)) {
      ++p;
      continue;
    }
    auto next = g_utf8_next_char(p);
    if (regional(c) && regional(g_utf8_get_char(next))) {
      std::string code{char('A' + c - 0x1f1e6), char('A' + g_utf8_get_char(next) - 0x1f1e6)};
      if (out.region.empty()) out.region = code;
      else out.name += code;
      next = g_utf8_next_char(next);
    } else if (!(c >= 0x1f000 && c <= 0x1faff) && !(c >= 0x2600 && c <= 0x27bf) &&
               !(c >= 0xfe00 && c <= 0xfe0f) && !(c >= 0xe0020 && c <= 0xe007f) &&
               !(c >= 0x23e9 && c <= 0x23fa) && !(c >= 0x2b50 && c <= 0x2b55) &&
               !(c >= 0xe000 && c <= 0xf8ff) && c != 0x231a && c != 0x231b &&
               c != 0x200d && c != 0x20e3 && c != 0xfffd) {
      out.name.append(p, next - p);
    }
    p = next;
  }
  auto first = out.name.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) out.name.clear();
  else out.name = out.name.substr(first, out.name.find_last_not_of(" \t\r\n") - first + 1);
  static const struct { const char *word, *code; } regions[] = {
      {"香港", "HK"}, {"日本", "JP"}, {"东京", "JP"}, {"美国", "US"}, {"美國", "US"},
      {"台湾", "TW"}, {"台灣", "TW"}, {"新加坡", "SG"}, {"韩国", "KR"}, {"英国", "GB"},
      {"Hong Kong", "HK"}, {"Japan", "JP"}, {"United States", "US"},
      {"Singapore", "SG"}, {"Taiwan", "TW"}, {"Tokyo", "JP"},
      {"德国", "DE"}, {"法国", "FR"}, {"加拿大", "CA"}, {"澳大利亚", "AU"}, {"澳门", "MO"}};
  if (out.region.empty())
    for (auto &item : regions)
      if (out.name.find(item.word) != std::string::npos) {
        out.region = item.code;
        break;
      }
  return out;
}
} // namespace ui
