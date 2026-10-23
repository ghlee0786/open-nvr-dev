#pragma once
// pugixml 도우미(onvif 내부용). 카메라마다 접두사(tt · ns2 · 접두사 없음 …)가 달라 요소 · 속성을 모두 로컬 이름으로 찾는다.
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <pugixml.hpp>

namespace nvr::server::onvif::xml {

inline std::string_view localName(const char* qname) {
  std::string_view s(qname);
  auto p = s.find(':');
  return p == std::string_view::npos ? s : s.substr(p + 1);
}

inline bool load(pugi::xml_document& doc, std::string_view text) {
  return static_cast<bool>(doc.load_buffer(text.data(), text.size()));
}

inline pugi::xml_node child(pugi::xml_node n, std::string_view name) {
  for (auto c : n.children())
    if (c.type() == pugi::node_element && localName(c.name()) == name) return c;
  return {};
}

inline std::vector<pugi::xml_node> children(pugi::xml_node n, std::string_view name) {
  std::vector<pugi::xml_node> out;
  for (auto c : n.children())
    if (c.type() == pugi::node_element && localName(c.name()) == name) out.push_back(c);
  return out;
}

// 이어지는 자식 경로(없으면 빈 노드)
inline pugi::xml_node path(pugi::xml_node n, std::initializer_list<std::string_view> names) {
  for (auto name : names) n = child(n, name);
  return n;
}

// 자손 가운데 문서 순서로 처음 것
inline pugi::xml_node find(pugi::xml_node n, std::string_view name) {
  return n.find_node([&](pugi::xml_node c) { return c.type() == pugi::node_element && localName(c.name()) == name; });
}

inline std::vector<pugi::xml_node> findAll(pugi::xml_node n, std::string_view name) {
  std::vector<pugi::xml_node> out;
  for (auto it = n.begin(); it != n.end(); ++it) {
    if (it->type() != pugi::node_element) continue;
    if (localName(it->name()) == name) out.push_back(*it);
    auto sub = findAll(*it, name);
    out.insert(out.end(), sub.begin(), sub.end());
  }
  return out;
}

inline std::string trim(std::string_view s) {
  auto b = s.find_first_not_of(" \t\r\n");
  if (b == std::string_view::npos) return {};
  auto e = s.find_last_not_of(" \t\r\n");
  return std::string(s.substr(b, e - b + 1));
}

inline std::string text(pugi::xml_node n) { return trim(n.text().get()); }

inline std::string attr(pugi::xml_node n, std::string_view name) {
  for (auto a : n.attributes())
    if (localName(a.name()) == name) return a.value();
  return {};
}

}  // namespace nvr::server::onvif::xml
