#pragma once
#include "io.hpp"

struct Services {
  bool notices = false, tickets = false, traffic = false;
  string customer, invite, update;
  static Services fromConfig(J j) {
    Services s;
    s.notices = num(j, "notice") == 1;
    s.tickets = num(j, "OnlineTicket") == 1;
    s.traffic = num(j, "TrafficDetails") == 1;
    auto customer = val(j, "Customer"), invite = val(j, "InviteLink");
    if (trusted(customer))
      s.customer = customer;
    if (trusted(invite))
      s.invite = invite;
    return s;
  }
  static J list(J root) {
    auto a = field(root, "data");
    if (json_object_is_type(a, json_type_object))
      a = field(a, "data");
    if (!json_object_is_type(a, json_type_array))
      throw Error("服务返回的列表格式不兼容");
    return a;
  }
  static string text(J item, const char *key) {
    auto s = val(item, key);
    if (!g_utf8_validate(s.c_str(), s.size(), nullptr))
      throw Error("服务返回的文字编码无效");
    return s;
  }
  static string messageBody(int64_t id, string subject, string message) {
    if (message.find_first_not_of(" \t\r\n") == string::npos ||
        (!id && subject.find_first_not_of(" \t\r\n") == string::npos))
      throw Error("请填写工单主题和内容");
    auto j = parse(object({{"message", message}}));
    if (id)
      json_object_object_add(j.get(), "id", json_object_new_int64(id));
    else {
      json_object_object_add(j.get(), "subject",
                             json_object_new_string(subject.c_str()));
      json_object_object_add(j.get(), "level", json_object_new_int(1));
    }
    return str(j.get());
  }
};
