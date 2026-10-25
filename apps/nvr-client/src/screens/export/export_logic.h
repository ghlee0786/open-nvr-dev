#pragma once
// 내보내기 · 반출 요청(S5) · 녹화 다운로드(S23)가 함께 쓰는 계산 — 위젯 없이 시험한다.
// 서버 계약은 PRD R16(exports — 유일한 계약): 미리보기 POST /exports/estimate · 작업 POST /exports(202 {id})
// · 상태 GET /exports/{id} · 목록 GET /exports · 파일 GET /exports/{id}/files/{n}(Range) · 취소 DELETE /exports/{id}
// · 결재 POST /exports/{id}/approve · …/reject {reason} · 종결 …/close {method, delivered_us, note}.
#include <optional>

#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVariantMap>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::exporting {

inline const QString kExports = QStringLiteral("/api/v1/exports");

using Range = QPair<qint64, qint64>;  // [s, e) UTC μs

// 한 작업 최대 길이(PRD R16 자원) · 사용자당 동시 작업 수
constexpr qint64 kMaxSpanUs = 7LL * 86400 * 1'000'000;
constexpr int kMaxActivePerUser = 2;

// 의도 인자 — export.open {cameras, from_us, to_us, reason?} · download.open {cameras?, from_us?, to_us?}.
// 이미 있는 호출(S4 · S6 · S21)은 start_us/end_us 로 보내므로 둘 다 읽는다(from_us 가 먼저).
struct OpenArgs {
  QStringList cameras;
  qint64 from_us = 0, to_us = 0;
  QString reason;
  QString request;  // S21 열람 요구 접수 번호(있으면 종류를 열람 요구로)
};
OpenArgs openArgsFromVariant(const QVariantMap& args);

// GET /api/v1/cameras 의 필요한 부분. can_export = effective_perms 의 EXPORT 비트(키가 없으면 서버가 거르지 않은 것으로 보고 참).
struct CameraInfo {
  QString id, name, region;
  bool can_export = true;
  bool dual = false;  // 이중 스트림 녹화(서브 스트림 내보내기 가능)
};
QList<CameraInfo> camerasFromJson(const nlohmann::json& j);

// ── 미리보기(estimate) ──
struct CameraEstimate {
  QString camera;
  qint64 recorded_us = 0;
  QList<Range> gaps, forbidden, other_node;
  qint64 bytes = 0;
  int files = 0;
};
struct Estimate {
  QList<CameraEstimate> cameras;
  qint64 bytes() const;
  int files() const;
  int gapCount() const;
};
nlohmann::json estimateBody(const QStringList& cameras, qint64 from_us, qint64 to_us, const QString& stream);
Estimate estimateFromJson(const nlohmann::json& j);
// 레인 오른쪽 요약 "4분 40초 · 공백 1" · "2시간 · 권한 밖 30분"
QString laneSummary(const CameraEstimate& c);
// 공백 · 권한 밖 · 다른 노드가 하나라도 있으면 경고 한 줄, 없으면 빈 문자열
QString estimateWarning(const Estimate& e);

// ── 작업 요청 ──
enum class Format { Mp4, NvbPlayer };
enum class Watermark { None, Subtitle, BurnIn };
enum class Kind { Investigation, General, SubjectRequest };  // 수사기관 제공 · 일반 반출 · 정보주체 열람 요구

struct ExportRequest {
  QString origin = QStringLiteral("playback");  // playback · download
  QStringList cameras;
  qint64 from_us = 0, to_us = 0;
  QString stream = QStringLiteral("main");
  Format format = Format::Mp4;
  int split_minutes = 60;  // 0 = 나누지 않음
  qint64 split_max_bytes = 0;  // 0 = 제한 없음
  bool split_on_gap = true;
  bool subtitles = true;
  Watermark watermark = Watermark::Subtitle;
  bool mask = false;
  Kind kind = Kind::General;
  QString reason;
  QString password;  // nvb_player 일 때만
  QString subject;  // 열람 요구 접수 번호
};

QString formatId(Format f);  // mp4 · nvb_player
QString kindLabel(Kind k);
// 가림 · 화면에 입히는 워터마크는 재인코딩 작업이다(MP4 에서만)
bool needsReencode(const ExportRequest& r);
// 빈 문자열이면 보낼 수 있다. 아니면 첫 문제(사람이 읽는 글).
QString validate(const ExportRequest& r);
nlohmann::json requestBody(const ExportRequest& r);
// "▲ 재인코딩 필요 · 시간 약 n분 · 화질 약간 저하" · "✓ 리먹스 · 재인코딩 없음" · "원본 묶음 · 다시 암호화"
QString processingLabel(const ExportRequest& r);
// 처리 안내 상자(S5-04 · S23-06)의 머리 · 설명 — "✓ 리먹스 · 재인코딩 없음" + "원본 화질 · 약 n분",
// "▲ 재인코딩 필요" + "시간 약 n분 · 화질 약간 저하", 원본 "원본 묶음" + "가림 · 워터마크 없음"
QString processingHead(const ExportRequest& r);
QString processingSub(const ExportRequest& r);
// 요약(S5-06)의 처리 칸 — "원본 묶음" · "리먹스 · 약 n분" · "재인코딩 · 약 n분"
QString processingSummary(const ExportRequest& r);
// 재인코딩 예상 분(실시간의 3/8), 리먹스 예상 분(시간당 0.6분) — 와이어프레임의 어림셈, 최소 1분
int estimatedMinutes(const ExportRequest& r);
// 파일 이름 미리보기 <카메라명>_<YYYYMMDD>_<HHMMSS>-<HHMMSS>.mp4(서버 표준시) — 패키지는 NVRExport_<날짜>_<id 8자>.zip
QString fileNamePreview(const QString& camera_name, qint64 from_us, qint64 to_us, Format f, const QTimeZone& zone);

// ── 작업 상태 ──
struct ExportFile {
  int n = 0;
  QString name, camera;
  qint64 from_us = 0, to_us = 0, bytes = 0;
  QString sha256;
  bool ready = false;
};
struct Excluded {
  QString camera, why;  // forbidden · no_recording · other_node
  QList<Range> ranges;
};
struct ExportJob {
  QString id, kind, origin, state;  // state: awaiting_approval · rejected · queued · preparing · ready · partial · failed · cancelled · expired
  double progress = 0;
  QString created_by;
  qint64 created_us = 0, expires_us = 0;
  QList<Excluded> excluded;
  QList<ExportFile> files;
  QString error, ledger_state;
  // 목록 · 결재 카드용(서버가 주면) — 요청 본문의 값
  QStringList cameras;
  qint64 from_us = 0, to_us = 0;
  QString format, reason;
  qint64 due_us = 0;
  // 있으면 쓰는 값(계약 R16 의 요청 본문 · 결재 기록) — 반출 요청 카드(S5-08)의 종류 · 형식 · 결재자
  QString purpose;       // investigation · general · subject_request
  QString watermark;     // subtitle · burn_in · none
  bool mask = false;
  QString approved_by;   // 서버가 주면 "✓ 승인 · <이름>"
  QString title;         // 서버가 주면 카드 제목
  qint64 downloaded_us = 0;  // 서버가 주면(downloaded_us · 종결의 delivered_us) 카드 끝 "받기 완료 MM-dd"
};
ExportJob jobFromJson(const nlohmann::json& j);

// 결재를 거칠 요청인가 — 와이어프레임 규칙(needApprove = isMp4): 복호화해 나가는 MP4 는 결재, 암호화 원본은 불필요.
// 계약에 결재 정책 조회가 없어 이 규칙으로 미리 보이고, 서버가 다르게 답하면(awaiting_approval 유무) 그 답을 따른다.
bool expectsApproval(const ExportRequest& r);
// 목록은 배열 또는 {items:[…], next_cursor}
QList<ExportJob> jobsFromJson(const nlohmann::json& j);

bool isFinal(const QString& state);    // ready · partial · failed · rejected · cancelled · expired
bool isActive(const QString& state);   // awaiting_approval · queued · preparing
// "◔ 결재 대기" · "◔ 준비 중 62%" · "✓ 준비됨" · "✕ 실패" …(기호 + 글자)
QString stateLabel(const QString& state, double progress = 0);

// 단계 표시(S5-07) — 결재가 있으면 요청 → 결재 → 만들기 → 받기 · 종결, 없으면 만들기 → 받기 · 종결.
// 돌려주는 값 = 지금 단계 번호(다 끝났으면 단계 수)
QStringList stepNames(bool approval);
int currentStep(const ExportJob& j, bool approval, bool downloaded);

// 반출 요청 탭 거름(S5-08)
enum class RequestFilter { All, Waiting, Subject, Closed };
bool matches(const ExportJob& j, RequestFilter f);
// "D-3" · "D-day" · "D+2"(기한 넘김) · 기한 없으면 ""
QString dueLabel(qint64 due_us, qint64 now_us);

// ── 반출 요청 카드(S5-08) · 최근 작업(S5-07) 표기 ──
// 반출 종류: purpose(없으면 kind) → "수사기관 제공" · "일반 반출" · "열람 요구"
QString purposeLabel(const ExportJob& j);
bool isSubject(const ExportJob& j);
// "정문 PTZ-01 외 1" — names 는 보일 이름(순서 그대로)
QString camerasSummary(const QStringList& names);
// "10-23 14:03 – 14:08"(날짜가 다르면 끝에도 날짜)
QString shortRange(qint64 from_us, qint64 to_us, const QTimeZone& zone);
// "MP4 · 리먹스" · "MP4 · 가림 · 재인코딩" · "MP4 · 워터마크 · 재인코딩" · "원본 + 재생기"
QString jobFormatLabel(const ExportJob& j);
// 카드 상태: 종결 "■ 종결" · 결재 대기 "◔ 결재 대기" · 반려 "✕ 반려" · 결재자가 있으면 "✓ 승인 · <이름>"
// · 그 밖은 stateLabel. approved_by 가 비고 approved_here 가 있으면 그 이름으로 승인 표시.
QString requestStateLabel(const ExportJob& j, const QString& approved_here = {});
// 최근 작업 제목 "정문 PTZ-01 10-23 14:03 · MP4"(가림 MP4 · 원본)
QString jobTitle(const ExportJob& j, const QString& first_camera_name, const QTimeZone& zone);

// ── 표기 ──
QString sizeLabel(qint64 bytes);      // 1.2 GB
QString durationLabel(qint64 us);     // 4분 40초 · 8시간 · 1시간 20분
QString speedLabel(double bytes_per_s);  // 12.3 MB/s
QString rangeLabel(qint64 from_us, qint64 to_us, const QTimeZone& zone);  // 2026-10-23 14:03:00 ~ 14:08:00(날짜가 같으면 끝 날짜 생략)

}  // namespace nvr::client::screens::exporting
