#pragma once
#include "io.hpp"

string themeCSS(bool dark) {
  string colors = dark ? R"(
 @define-color upload #9baef8;
 @define-color bg #171a1e;
 @define-color surface #21252a;
 @define-color rail #1c2024;
 @define-color line #393f45;
 @define-color ink #eef1f3;
 @define-color muted #a6b1bc;
 @define-color accent #67d6b7;
 @define-color tint #203d38;
 @define-color good #73d7a5;
 @define-color warn #f3be67;
 @define-color bad #ff928b;
 )"
                       : R"(
 @define-color upload #5169b6;
 @define-color bg #f6f7f9;
 @define-color surface #ffffff;
 @define-color rail #eef1f4;
 @define-color line #dde2e7;
 @define-color ink #1c2731;
 @define-color muted #606e7d;
 @define-color accent #096f60;
 @define-color tint #dcefe9;
 @define-color good #137849;
 @define-color warn #945900;
 @define-color bad #bd3738;
 )";
  return colors + R"(
 window,viewport,scrolledwindow {background:@bg;color:@ink;}
 window,menu {font-family:"Noto Sans CJK SC","Source Han Sans SC","Microsoft YaHei",Sans;font-size:14px;font-weight:400;}
 label,image {color:inherit;}
 .side {background:@rail;border-right:1px solid @line;padding:16px 10px 12px;min-width:148px;}
 .page {padding:0 16px 10px;min-width:0;}
 .top {padding:10px 16px 8px;min-width:0;}
 .foot {padding:5px 24px 9px;}
 .brand {font-size:21px;font-weight:700;}
 .title {font-size:22px;font-weight:700;}
 .sub {font-size:15px;font-weight:700;}
 .small {font-size:12px;color:@muted;}
 .mono,spinbutton,spinbutton entry,textview text {font-family:"DejaVu Sans Mono","Noto Sans Mono CJK SC","Noto Sans CJK SC",monospace;font-feature-settings:"tnum";}
 .card,.tile {background:@surface;border:1px solid @line;border-radius:12px;padding:10px 12px;min-width:0;}
 .tile {padding:6px 8px;}
 .tile .chip {padding:1px 5px;}
 .overview .card {padding:7px 16px;}
 .exit-row button {min-height:22px;padding:1px 7px;font-size:13px;}
 .route-strip {background:@tint;color:@ink;border:1px solid alpha(@accent,0.24);border-radius:12px;padding:10px 14px;}
 .route-strip .sub {color:@accent;}
 .history {padding:16px;}
 button.flat.score {min-height:18px;padding:1px 4px;color:@accent;font-size:12px;}
 .tile.selected {background:mix(@surface,@tint,0.42);border-color:@accent;box-shadow:inset 3px 0 @accent;}
 .tile.selected button.flat:disabled {color:@accent;}
 .login {padding:28px;}
 button,entry,spinbutton,combobox button {
 background:@surface;color:@ink;border:1px solid @line;border-radius:7px;
 box-shadow:none;text-shadow:none;min-height:30px;padding:2px 11px;transition:background-color 160ms ease-out;}
 .text-frame {background:@surface;border:1px solid @line;border-radius:7px;padding:3px;}
 textview,textview text {background:@surface;color:@ink;}
 entry placeholder {color:@muted;}
 button:hover {background:@rail;border-color:@muted;}
 entry:focus,button:focus {border-color:@accent;}
 button:disabled {color:@muted;}
 button.flat {border:1px solid transparent;background:transparent;padding:2px 6px;min-width:0;}
 button.flat:hover {background:alpha(@muted,0.1);}
 button.nav {padding:5px 10px;outline-style:none;outline-width:0;}
 button.nav:focus {outline:2px solid @accent;outline-offset:-3px;}
 .segments {background:@rail;padding:3px;border-radius:9px;}
 button.active,button.active:hover {background:@tint;color:@accent;font-weight:700;}
 .segments button.active {background:@surface;border-color:@line;}
 button.primary {background:#0c7565;color:white;border-color:#0c7565;font-weight:700;}
 button.primary:hover {background:#095e51;}
 .chip {padding:3px 7px;border-radius:6px;background:@rail;color:@muted;font-size:12px;}
 .region {padding:3px 6px;border-radius:6px;background:@tint;color:@accent;font-size:12px;font-weight:700;}
 .support-actions button {padding:2px 7px;}
 .settings-tabs button {padding:2px 6px;min-width:0;}
 .filters flowboxchild {padding:0;background:transparent;}
 .filters button.flat {padding:2px 5px;font-size:13px;}
 .danger {color:@bad;border-color:alpha(@bad,0.55);background:transparent;}
 .metric-card {padding:7px 10px;border-radius:9px;background:@surface;border:1px solid @line;}
 .upload {color:@upload;}
 .accent {color:@accent;}
 .good {color:@good;}
 .warn {color:@warn;}
 .bad {color:@bad;}
 button.good {background:alpha(@good,0.10);}
 button.warn {background:alpha(@warn,0.10);}
 button.bad {background:alpha(@bad,0.10);}
 switch {background:@line;border:0;border-radius:20px;color:transparent;min-width:40px;min-height:22px;}
 checkbutton check {background:@surface;border:1px solid @muted;box-shadow:none;}
 switch:checked {background:#0c7967;}
 checkbutton check:checked {background:#0c7967;color:white;}
 switch slider {background:white;border:1px solid @line;box-shadow:none;min-height:20px;min-width:20px;}
 checkbutton {color:@ink;}
 progressbar trough,progressbar progress {background:@rail;border:none;border-radius:5px;min-height:7px;}
 progressbar progress {background:#21947e;}
 .skeleton {background:@line;min-height:13px;border-radius:6px;}
 .pill {border-radius:16px;min-height:24px;font-size:12px;}
 .divider {background:@line;min-height:1px;}
 .banner {background:@tint;padding:6px 12px;border-radius:8px;margin:8px 24px 0;}
 .banner scrolledwindow,.banner viewport {background:@tint;}
 tooltip,tooltip label {color:white;background:#242a31;}
 )";
}
