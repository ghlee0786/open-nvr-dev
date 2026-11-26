#pragma once
// 서버 네트워크 인터페이스(S8-03 검색 위치 — 서버가 어느 NIC 으로 WS-Discovery 를 보낼지 고른다). 켜진 IPv4 주소만, 루프백 제외.
#include <string>
#include <vector>

namespace nvr::server::onvif {

struct Nic {
  std::string name;     // 사람이 읽는 이름(Windows 연결 이름 · Linux 인터페이스 이름)
  std::string address;  // IPv4
  std::string cidr;     // 그 주소가 속한 망 "a.b.c.d/n"
};

std::vector<Nic> listNics();

// a.b.c.d 와 접두사 길이로 망 "a.b.c.d/n"(주소가 IPv4 가 아니거나 길이가 틀리면 빈 문자열)
std::string ipv4Cidr(const std::string& address, int prefix);

}  // namespace nvr::server::onvif
