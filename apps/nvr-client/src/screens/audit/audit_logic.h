#pragma once
// 감사 · 대장 조회(S20)의 순수 논리 — 서버 감사 행(GET /api/v1/audit, PRD R8.11) → 탭별 표 행.
//   감사 로그 = 행 그대로 · 열람 대장 = view 분류(재생 · 거부, 라이브 시청 제외) · 반출 대장 = export 분류를 작업별로 묶음
//   · 파기 대장 = retention 분류의 crypto.shred · rec.delete 를 대상 날짜별로 묶음.
// 대장은 서버가 따로 주지 않는다 — PRD 대로 "감사 행에서 만든 읽기 전용 보기" 다. 이 화면은 아무것도 고치지 않는다.
// 결과 글자는 늘 기호 + 글자(✓ ✕ ! ○ ◔)로 쓴다 — 색만으로 가르지 않는다.
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::audit {

enum class Tab { Log, View, Export, Destroy };

QString tabId(Tab t);     // log · view · exp · del(캔버스 DCLogic 의 키)
QString tabLabel(Tab t);  // 감사 로그 · 열람 대장 · 반출 대장 · 파기 대장
QStringList tabColumns(Tab t);
// 결과(상태) 열 번호 — 표에서 색조를 칠하는 열
int resultColumn(Tab t);

// 서버 감사 행 하나(audit 표의 열 그대로)
struct AuditRow {
  qint64 seq = 0;
  QString node_id;
  qint64 epoch = 0;
  qint64 ts_us = 0;
  QString user_id, username, ip, action, target, result, reason, category;
  nlohmann::json detail;  // null · 객체 · 문자열
  QString chain;          // hex
};
AuditRow parseRow(const nlohmann::json& j);
// 배열이 아니면 빈 목록. 서버 순서(seq 큰 것부터)를 지킨다.
QList<AuditRow> parseRows(const nlohmann::json& body);

// 분류 — 서버 코드 ↔ 화면 이름(필터 콤보 순서). 화면 이름 "전체" = 빈 코드.
QStringList categoryLabels();  // 전체 · 인증 · 권한 · 설정 · 영상 · 반출 · 파기 · 시스템
QString categoryCode(const QString& label);
QString categoryLabel(const QString& code);
// 행위 이름(아는 코드만 우리말, 모르면 코드 그대로)
QString actionLabel(const QString& action);
// ok → ✓ 성공 · denied → ✕ 거부 · failed → ✕ 실패
QString resultLabel(const QString& result);
// 사유 코드(카탈로그의 거부 · 실패 코드)를 우리말로 — 모르는 값(사람이 쓴 사유)은 그대로
QString reasonLabel(const QString& reason);

// 감사 로그 표의 행위 · 사유 칸 — detail 의 바뀐 필드(이전 → 이후) · 형식 · 노드를 붙여 사람이 읽는 글로
//   camera.update {field: segment_seconds, from: 4, to: 6} → "세그먼트 길이 4→6초"
//   export.create {format: nvb} → "내보내기 · 암호화 원본" · cluster.failover {from_node, to_node} → "장애 조치 A→B"
//   audio.policy {to: non_public} 실패 → "오디오 녹음 잠금 해제 시도" · rec.delete {files, deks} 사유 → "파일 1,152 · DEK 48 삭제"
QString logActionText(const AuditRow& r);
QString logReasonText(const AuditRow& r);

// 결과 글자의 색조
enum class Mark { Plain, Ok, Bad, Warn };
Mark markOf(const QString& text);

// 표 한 줄 — cells 는 tabColumns 와 같은 수. seqs 는 이 줄을 만든 감사 행(대표 = 첫째, 가장 최근).
struct LedgerRow {
  QStringList cells;
  QList<QPair<QString, QString>> detail;  // 기록 상세(이름, 값) — 캔버스처럼 열 이름 · 칸 값 그대로(빈 칸은 "—")
  QStringList detail_tips;                // 상세 값의 툴팁(전체 시각 · 행위 코드 · detail 원문) — 화면에는 덧붙이지 않는다
  QList<qint64> seqs;
  qint64 seq = 0;  // 대표 행 번호
  QString chain;   // 대표 행 HMAC(hex)
  bool fail = false;  // 실패 · 반려 · 거부가 들어 있다(✕ 로 시작하는 칸이 있다)
};
// rows 는 서버 순서(최근 것부터). 묶는 대장은 묶음 안 가장 최근 행 순서를 따른다.
// now_us 는 열람 요구 기한(D-n) 계산 기준(0 = 지금).
QList<LedgerRow> buildRows(Tab tab, const QList<AuditRow>& rows, const QTimeZone& zone = QTimeZone::systemTimeZone(),
                           qint64 now_us = 0);

// 기간 칸 "2026-10-17 ~ 2026-10-23" → [from, to) UTC μs(끝 날짜 다음 날 0시까지). 틀리면 false.
bool parsePeriod(const QString& text, const QTimeZone& zone, qint64* from_us, qint64* to_us);
QString formatPeriod(const QDate& from, const QDate& to);

// 조회 조건 → GET 경로
struct Query {
  Tab tab = Tab::Log;
  qint64 from_us = 0, to_us = 0;
  QString user;      // 사용자 이름(비면 전체)
  QString category;  // 감사 로그 탭에서만(비면 전체). 대장 탭은 탭이 분류를 정한다.
  int limit = 1000;
  // V4 · PRD R8.12(34장 8.2.2) — 서버 질의 인자 그대로. 비면 서버 기본(결과 전체 · match=all · sort=ts · order=desc)
  QStringList results;  // result=…(쉼표 OR) — 「실패 · 반려만」 = failed · denied
  QString match;        // all | any — 필터 사이 AND · OR
  QString sort;         // ts | seq | user | action | result | category
  QString order;        // asc | desc
};
// 감사 로그 탭의 표 열 → 서버 sort 값(정렬할 수 없는 열 · 대장 탭은 빈 값)
QString sortKeyOf(Tab tab, int column);
QString queryPath(const Query& q);
// 같은 조건의 CSV 내려받기 경로(GET /api/v1/audit/export — 행 수 한도는 서버 기본)
QString exportPath(const Query& q);

// 체인 검증 상태(S20-02)
struct Verify {
  enum class Kind { None, Running, Ok, Broken, AnchorBad, Failed };
  Kind kind = Kind::None;
  qint64 rows = 0, first_seq = 0, last_seq = 0, first_bad_seq = 0, anchor_seq = 0;
  QString anchor_source;
  QString at;     // "14:30 검증" · "방금 검증"
  QString error;  // Failed(요청 실패) 원인
  qint64 done = 0, total = 0;  // Running 진행 "31,200 / 48,213"(total 0 = 모름)
};
// POST /api/v1/audit/verify 응답
Verify parseVerify(const nlohmann::json& body);
// 마지막 audit.verify 감사 행(서버 매시 자동 검증 · 다른 감사자의 검증)에서 — 없거나 모르는 꼴이면 None
Verify verifyFromRow(const AuditRow& row, const QTimeZone& zone);
// audit.verify 행들(최근 것부터)에서 마지막 전체 검증. 대상 "0-" 이 전체 검증이고, 나눠 한 검증(가장 최근 "a-" 부터
// "0-b" 까지 이어지는 행들)은 합쳐 본다. 어느 쪽도 아니면 가장 최근 행.
Verify verifyFromRows(const QList<AuditRow>& rows, const QTimeZone& zone);
// 나눠 검증할 구간 {from_seq, to_seq}(POST /audit/verify 계약 — to 0 = 끝까지). head = 아는 마지막 행 번호.
// head ≤ 0 이면 한 번에 {0, 0}. 예: head 48213 · chunk 20000 → {0,20000} {20001,40000} {40001,0}
QList<QPair<qint64, qint64>> verifyChunks(qint64 head, qint64 chunk);
// 앞 구간들의 결과 acc 에 다음 구간 결과를 이어 붙인다(행 수 합 · 처음/끝 행 · 끊김 · 앵커는 다음 구간 것).
Verify mergeVerify(const Verify& acc, const Verify& next);
// 머리줄 두 칸: 상태 글자(기호 포함) · 보조 글자
QPair<QString, QString> verifyTexts(const Verify& v);
// 기록 상세의 "검증" 칸 — 그 행이 마지막 검증 범위 안에서 맞았는지
QPair<QString, Mark> chainMark(qint64 seq, const Verify& v);

// 해시 줄임 "fb18…30"(앞 4 · 뒤 2). 짧으면 그대로, 비면 "—".
QString shortHash(const QString& hex);
// 48213 → "48,213"
QString groupNumber(qint64 n);

}  // namespace nvr::client::screens::audit
