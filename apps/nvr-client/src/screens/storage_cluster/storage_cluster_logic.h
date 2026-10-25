#pragma once
// 저장소(S13) · 이중화(S14) 화면의 순수 계산 — 서버 JSON → 볼륨 · 노드 · 이력, 사용률 · 크기 표기, 보존 예측, 복제 지연 판정.
// 서버 계약은 PRD R2.6 · R6 · R7 · R12.5. 서버에 아직 없는 필드는 있을 때만 읽는다(없으면 빈 값 · 0).
#include <QList>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::storage_cluster {

// 서버 JSON 읽기 — 키가 없거나 형이 다르면 기본값(id 는 정수로 와도 글자로)
QString jstr(const nlohmann::json& j, const char* key);
qint64 jint(const nlohmann::json& j, const char* key, qint64 def = 0);
double jnum(const nlohmann::json& j, const char* key, double def = 0);
nlohmann::json field(const nlohmann::json& j, const char* key);

// ---------------------------------------------------------------- 저장소

// GET /api/v1/storage/volumes 한 행 — volumes(id, path, role, max_use_pct, reserve_gb, state, state_us) + 용량 · 노드
struct Volume {
  QString id, path, role, state, node;  // role: record · event · spare / state: active · draining · drained · offline · failed
  double capacity_bytes = 0, used_bytes = 0;
  int max_use_pct = 95, reserve_gb = 20;
  qint64 state_us = 0;
  // 있을 때만(서버 계약에 추가 필요): 오래된 것부터 지우는 중 · 쓰기 속도(B/s) · 받는 대기 클립 수(보관 노드)
  bool pruning = false;
  double write_bps = 0;
  qint64 queued = -1;
  // 있을 때만(서버 계약에 추가 필요): 배정된 카메라 id(PRD R2.6 "카메라 해시로 고정") · RAID 설명("RAID6 8×6TB")
  QStringList cameras;
  QString raid;
};

Volume volumeFromJson(const nlohmann::json& j);
QList<Volume> volumesFromJson(const nlohmann::json& arr);

QString volumeRoleName(const QString& role);  // 녹화 · 이벤트 · 핫 스페어
// "✓ 정상" · "▲ 비우는 중" · "○ 비움" · "✕ 연결 안 됨" · "✕ 고장" — 색만으로 가르지 않게 기호를 앞에 둔다
QString volumeStateText(const QString& state);
double usedPct(const Volume& v);  // 0~100, 용량을 모르면 0

// S13-01 볼륨 행의 글(와이어프레임 Storage) — 기호 + 글자. tone: ok · warn · bad · idle(tx3)
struct VolumeStatus {
  QString text, tone;
};
VolumeStatus volumeStatus(const Volume& v);
// "녹화 · RAID6 8×6TB"(서버가 RAID 설명을 주면) · "녹화 · 36 TB" — 역할 + 구성 또는 용량
QString volumeRoleLine(const Volume& v);
// "25.9 / 36 TB · 72%" — 용량 단위로 맞춘다. 용량을 모르면 "용량 모름", 대기 핫 스페어(0 사용)는 "대기"
QString volumeUsageText(const Volume& v);
// 볼륨 목록에 나오는 노드(나온 순서). 노드를 모르는 볼륨만 있으면 빈 목록.
QStringList volumeNodes(const QList<Volume>& all);
// 그 노드의 볼륨이 모두 offline 이면 참(연결 안 됨 — 마지막 값 표시)
bool nodeOffline(const QList<Volume>& all, const QString& node);
// "1,440" — 천 단위 쉼표
QString groupedNumber(qint64 n);
// 지금 쓰기를 받는 녹화 볼륨(record · active)이 이것 하나뿐이면 참 — 마지막 녹화 볼륨은 제거하지 않는다
bool isLastRecordVolume(const QList<Volume>& all, const QString& id);

// "1.42 TB" · "9.8 GB" · "180 MB" (10진 단위 — 디스크 표기와 같게)
QString formatBytes(double bytes);
// 비트레이트(kbps)로 하루 바이트
double bytesPerDay(double kbps);

// 보존 예측 — 카메라마다 평균 비트레이트 · 설정 일수. 쓸 수 있는 용량 = active 녹화 볼륨 용량 × max_use_pct.
// 카메라는 녹화 볼륨 하나에 고정된다(PRD R2.6) — 볼륨이 꽉 차면 그 볼륨 안에서 오래된 것부터 지우므로 같은 볼륨의 카메라는
// 같은 비율로 나눠 쓴다. 볼륨마다: 예상 일수 = 설정 × 볼륨의 쓸 수 있는 용량 / 그 볼륨 필요량. 그래서 꽉 찬 볼륨의 카메라만
// ▲ 부족이 되고 다른 볼륨의 카메라는 ✓ 이다(와이어프레임 ✓ 34일 · ▲ 26일 · ✓ 41일).
// 필요량은 그 볼륨 카메라의 비트레이트 합이고, 볼륨이 실측 쓰기 속도(write_bps)를 주면 그것이 더 클 때 그것으로 키운다
// (목록에 없는 카메라 · 이벤트 앞뒤 녹화까지 담긴 실제 채움 속도).
// 배정을 모르는 카메라(어느 볼륨의 cameras 에도 없음)는 배정 목록이 없는 녹화 볼륨들을 함께 쓴다고 본다 — 아무 볼륨도 배정을
// 주지 않으면 녹화 볼륨 전체가 한 덩어리다.
struct RetentionInput {
  QString camera;
  double kbps = 0;
  int days = 0;
};
struct RetentionEstimate {
  double per_day = 0;   // 모든 카메라 하루 합
  double need = 0;      // Σ 하루 × 설정 일수
  double usable = 0;    // 쓸 수 있는 녹화 용량
  QList<double> est_days;  // 입력 순서. 비트레이트를 모르면 -1
  bool shortfall = false;
};
double usableRecordBytes(const QList<Volume>& all);
// 녹화 볼륨 전체를 한 덩어리로(배정 · 실측 쓰기 속도를 모를 때)
RetentionEstimate estimateRetention(const QList<RetentionInput>& cams, double usable);
// 볼륨별(배정 · 실측 쓰기 속도가 있으면 쓴다). 녹화 볼륨이 없으면 usable = 0.
RetentionEstimate estimateRetention(const QList<RetentionInput>& cams, const QList<Volume>& volumes);

// S14-08 연결 글 — "NODE-A · TLS"(https) · "NODE-A · 평문(개발)"(http). 노드를 모르면 주소의 호스트.
QString sessionLinkText(const QString& node, const QString& url);

// ---------------------------------------------------------------- 이중화

// GET /api/v1/cluster/status 의 자기 노드 + peers[] 를 한 줄씩. 서버가 주는 상태 이름(active · standby · candidate · fenced · syncing)을 그대로 쓴다.
struct NodeView {
  QString id, name, role, url;
  qint64 epoch = 0, oplog_seq = 0;
  qint64 last_ok_us = 0;  // 피어: 마지막 하트비트 성공(자기 노드는 0)
  bool self = false;
  nlohmann::json raw;  // PRD 추가 필드(lease_remaining_ms · heartbeat_rtt_ms · cameras · live_relay · can_promote …)
};
QList<NodeView> nodesFromStatus(const nlohmann::json& status);
// "● ACTIVE" · "○ STANDBY" · "◇ FENCED" …
QString nodeRoleText(const QString& role);

// 설정 복제 지연(초). Standby 면 replication.last_ok_us 부터 지금까지(서버가 lag_ms 를 주면 그것), Active 면 피어 seq 차이만 본다(-1 = 모름).
double replicationLagSeconds(const nlohmann::json& status, qint64 now_us);
qint64 replicationLagSeq(const nlohmann::json& status);
constexpr double kLagWarnSeconds = 10;  // 10초 넘으면 주의(S14-03)

// 전환 이력 한 줄(status.history[] — PRD epoch_history · cluster.failover 감사)
struct HistoryRow {
  qint64 at_us = 0;
  QString kind, mode, from, to, cause;  // kind: failover · switchover · force / mode(수동 전환): overlap · immediate
  qint64 epoch = 0;
  int detect_ms = 0, resume_ms = 0, gap_cameras = 0, gap_avg_ms = 0;
};
QList<HistoryRow> historyFromJson(const nlohmann::json& arr);
QString historyKindText(const HistoryRow& r);  // "자동 장애 조치 A→B" · "수동 · 겹쳐 넘기기 B→A"
QString historyGapText(const HistoryRow& r);   // "✓ 0초" · "▲ 42대 · 평균 8.9초"

// S14-06 수동 전환 예상 표 한 줄(와이어프레임 Cluster gapRows) — placement 에서 센다. 서버가 세지 않은 값은 cameras = -1("—").
struct GapRow {
  QString kind;
  int cameras = -1;
  QString gap;
  bool warn = false;
};
// overlap = 겹쳐 넘기기 · 아니면 즉시 넘기기
QList<GapRow> switchoverGapRows(const nlohmann::json& placement, bool overlap);
// 확인 체크 글 — "3대에 최대 2.5초 공백이 생기는 것을 확인했습니다"
QString switchoverAckText(const nlohmann::json& placement, bool overlap);

}  // namespace nvr::client::screens::storage_cluster
