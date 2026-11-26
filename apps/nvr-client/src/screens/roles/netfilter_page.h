// 접속 허용 · 차단 목록(V6 · PRD R8.7 netfilter) — 설정 › 보안 › 「접속 허용 · 차단」. system.config 가 있을 때만 설정 목록에 생긴다.
//   GET/PUT /api/v1/system/netfilter {mode: off|allow|deny, entries:[{cidr, label}]}(system.config).
//   이 PC 의 주소를 막는 목록은 저장 전에 한 번 묻는다(스스로 잠그지 않게). 서버도 요청한 단말을 막는 목록은 409 self_lockout 으로 거절한다
//   — 서버가 보는 출발지(NAT 뒤 주소)는 이 PC 의 주소와 다를 수 있어 서버 판정이 마지막이다.
#pragma once

#include <functional>
#include <optional>

#include <QHostAddress>
#include <QList>
#include <QString>
#include <QWidget>

class QButtonGroup;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace nvr::client::net {
class RestClient;
}

namespace nvr::client::screens::roles {

struct NetfilterEntry {
  QString cidr, label;
};

// 입력 한 줄을 정규형 CIDR 로 — "10.0.0.7/24" → "10.0.0.0/24", 단일 주소는 /32 · /128. IPv4 · IPv6. 틀리면 nullopt.
std::optional<QString> normalizeCidr(const QString& text);
// 이 목록이 addr 을 막는가 — off 는 막지 않고, allow 는 목록 밖을, deny 는 목록 안을 막는다.
bool netfilterBlocks(const QString& mode, const QList<NetfilterEntry>& entries, const QHostAddress& addr);

class NetfilterPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    // 이 PC 의 주소(비면 QNetworkInterface 의 루프백 아닌 주소)
    std::function<QList<QHostAddress>()> local_addresses;
    // 이 PC 를 막는 목록을 저장하기 전에 묻는다(비면 QMessageBox). true = 그래도 저장
    std::function<bool(const QString& text)> confirm;
  };

  explicit NetfilterPage(Deps deps, QWidget* parent = nullptr);

  // GET /system/netfilter 를 다시 읽는다(페이지를 만들 때 한 번 부른다)
  void reload();
  QString mode() const;
  QList<NetfilterEntry> entries() const;

 signals:
  void notice(const QString& text);

 private:
  void setEntries(const QList<NetfilterEntry>& entries);
  void refreshAdd();
  void addEntry();
  void save();

  Deps deps_;
  QButtonGroup* mode_ = nullptr;
  QTableWidget* table_ = nullptr;
  QLineEdit* cidr_ = nullptr;
  QLineEdit* label_ = nullptr;
  QPushButton* add_ = nullptr;
  QPushButton* remove_ = nullptr;
  QPushButton* save_ = nullptr;
  QLabel* error_ = nullptr;
  QLabel* status_ = nullptr;
};

}  // namespace nvr::client::screens::roles
