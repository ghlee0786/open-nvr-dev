#pragma once
// 사용자 · 권한 화면의 순수 계산 — 서버 JSON ↔ 편집본, 권한 맵의 행(지역 트리 · 그룹 · 카메라), 칸 상태(없음 · 허용 · 거부 · 상속),
// 실효 권한(서버와 같은 규칙: 여러 규칙 · 프로파일의 허용은 합치고 어느 한 곳의 거부가 이긴다), 저장 전 변경 목록 · 권한 축소 판정.
#include <QList>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::roles {

// 카메라 권한 비트 순서 = 권한 맵 열 순서(서버 비트와 같다)
constexpr int kPermCount = 10;
QString permName(int bit);  // "라이브" …
constexpr quint32 permBit(int index) { return 1u << index; }

struct Rule {
  QString scope;  // all | region | group | camera
  QString target;
  quint32 allow = 0, deny = 0;
  bool operator==(const Rule& o) const = default;
};

// 서버에 아직 없는 정책 필드(서버 JSON 에 키가 있을 때만 읽고 저장한다)
struct LockPolicy {
  QString lock_mode = QStringLiteral("screen");  // operation(조작 잠금 · 관제석) | screen(화면 잠금)
  int idle_lock_minutes = 30;                    // 0 = 안 함
  QString work_hours = QStringLiteral("always");  // shift(교대 근무표 연동) | always
  bool operator==(const LockPolicy& o) const = default;
};

struct RoleDraft {
  QString id, name;
  bool builtin = false;
  QStringList global;  // 정렬해 둔다(비교가 순서에 흔들리지 않게)
  QList<Rule> rules;   // (scope, target) 마다 하나
  int playback_limit_hours = 0;  // 0 = 제한 없음
  int ptz_priority = 50;
  int session_limit = 0;  // 0 = 제한 없음
  QStringList allowed_ips;
  LockPolicy lock;
  bool operator==(const RoleDraft& o) const = default;

  // 감사자 = audit.view 하나만 가진 프로파일(시스템관리자처럼 다른 권한과 함께 가진 것은 아니다)
  bool isAuditor() const { return global == QStringList{QStringLiteral("audit.view")}; }
  quint32 allowOf(const QString& scope, const QString& target) const;
  quint32 denyOf(const QString& scope, const QString& target) const;
};

RoleDraft roleFromJson(const nlohmann::json& j);
// PUT 본문. with_lock = 서버가 잠금 정책 필드를 안다
nlohmann::json roleToJson(const RoleDraft& r, bool with_lock);
// 서버 JSON 에 잠금 정책 필드가 있나
bool hasLockPolicy(const nlohmann::json& role);

// 권한 맵 한 행
struct MatrixRow {
  QString scope, target, label;
  int depth = 0;
  // 이 행에 물려주는 상위 행(가까운 순) — 지역 조상 · 전체 · (카메라면) 소속 그룹
  QList<int> parents;
};

// regions[{id,parent_id,name,sort}] · groups[{id,name,sort,members}] · cameras[{id,name,region_id}] →
// 전체 카메라 · 지역 트리(지역 밑에 그 지역 카메라) · 지역 없는 카메라 · 그룹 순
QList<MatrixRow> buildRows(const nlohmann::json& regions, const nlohmann::json& groups, const nlohmann::json& cameras);

enum class Mark { None, Allow, Deny };

struct Cell {
  Mark own = Mark::None;
  Mark inherited = Mark::None;  // own 이 없을 때만 의미가 있다
};

Cell cellOf(const RoleDraft& r, const QList<MatrixRow>& rows, int row, int bit);
// 없음 → 허용 → 거부 → 없음
void cycleCell(RoleDraft& r, const MatrixRow& row, int bit);

// 한 프로파일 안에서 행 row 의 최종 값과 그것을 정한 행(-1 = 규칙 없음)
struct Decision {
  Mark mark = Mark::None;
  int source = -1;
};
Decision decide(const RoleDraft& r, const QList<MatrixRow>& rows, int row, int bit);

// 사용자의 여러 프로파일 결과를 합친다 — 하나라도 거부면 거부, 아니면 하나라도 허용이면 허용.
// 돌려준 profile 은 결과를 정한 프로파일의 순번(-1 = 없음).
struct Effective {
  Mark mark = Mark::None;
  int profile = -1;
  int source = -1;
};
Effective effective(const QList<RoleDraft>& profiles, const QList<MatrixRow>& rows, int row, int bit);

QString markName(Mark m);  // 허용 · 거부 · 없음

// 저장 전 변경 한 건
struct Change {
  QString where, from, to;
  bool reduces = false;  // 권한이 줄어든다(허용이 빠짐 · 거부가 생김 · 전역 권한 회수 · 제한 강화)
  Mark to_mark = Mark::None;  // 권한 맵 칸이면 바뀐 값(색 칠하기용)
};
QList<Change> diff(const RoleDraft& base, const RoleDraft& draft, const QList<MatrixRow>& rows);
bool reduces(const QList<Change>& changes);

// 쉼표 · 공백으로 나눈 허용 IP 목록
QStringList splitIps(const QString& text);

}  // namespace nvr::client::screens::roles
