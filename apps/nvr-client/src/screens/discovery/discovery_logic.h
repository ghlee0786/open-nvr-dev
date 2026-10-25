#pragma once
// 카메라 추가 마법사(S8 검색 · S9 기능 조사)의 순수 로직 — 서버 응답 해석 · 등록 여부 · 비고 · 조사 단계 표시 · 프로파일 ·
// 권고 · 기능 요약 · 등록 본문. 위젯과 네트워크를 모르므로 시험에서 그대로 부른다.
//   검색: POST /api/v1/discovery/scan → GET /api/v1/discovery/{scan_id} {"state","devices":[…]}
//   조사: POST /api/v1/discovery/probe {host, port | onvif_url, username, password} → 카메라 열 이름 그대로 + "steps"
//         (진행 작업이면 202 {probe_id} → GET /api/v1/discovery/probe/{probe_id} 를 끝날 때까지 폴링)
//   권고 적용: POST /api/v1/discovery/encoder {…접속, profile, gov} · POST /api/v1/discovery/ntp {…접속, ntp_server}
//   검색 위치: GET /api/v1/system/nics
//   등록: POST /api/v1/cameras(조사 결과를 그대로 싣는다 — 서버는 다시 조사하지 않는다)
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::discovery {

constexpr int kScanTimeoutMs = 3000;  // 자동 검색 시간(서버 기본과 같다)
constexpr int kMaxRange = 256;        // IP 범위 한 번에 조사할 최대 주소 수
constexpr int kTimeWarnMs = 2000;     // 카메라 시각 오차가 이보다 크면 권고
constexpr double kGopWarnSec = 2.0;   // I-frame 간격이 이보다 길면 권고
constexpr int kStepCount = 10;

// 비고 종류 — 색과 함께 글자 앞 기호(⚠ ✕)로도 가른다
enum class NoteKind { New, Warn, Bad, Info, Registered };

// 결과 표 한 줄
struct Found {
  QString key;  // 같은 카메라를 한 줄로 모으는 열쇠: EPR 주소, 없으면 host:port
  QString host;
  int port = 80;
  QString onvif_url;  // device_service 주소(카메라가 알린 XAddr 또는 host:port 로 만든 것)
  QString endpoint_ref;
  QString vendor, model, mac;
  QStringList profiles;  // S · T · G · M
  QString scopes;        // 사람이 읽는 Scopes("name/… · location/…")
  QString name;          // Scopes 의 name — 등록 이름 제안
  QString location;      // Scopes 의 location — 조사 화면의 카메라 이름("<위치> <모델>")
  bool default_password = false;  // 서버가 제조사 기본 계정으로 응답했다고 알리면(default_password: true)
  QString camera_id;     // 이미 등록된 카메라면 그 id
  NoteKind kind = NoteKind::New;
  QString note;
  nlohmann::json probe;  // 직접 입력 · IP 범위로 조사한 결과(자동 검색 줄은 null)
};

QString hostPort(const Found& f);
// 등록되지 않았고 응답한 것만 고를 수 있다
bool selectable(const Found& f);

// GET /discovery/{id} 의 devices → 결과 줄. 비고는 아직 정하지 않는다(markRegistered · noteFor).
std::vector<Found> parseScan(const nlohmann::json& body);
// 직접 입력 · IP 범위 — 조사 결과로 한 줄을 만든다. reached = 카메라가 HTTP 로 응답했는가.
Found fromProbe(const QString& host, int port, const nlohmann::json& probe);
bool reached(const nlohmann::json& probe);

// GET /cameras 로 등록 여부를 정한다: EPR 이 같거나 host · 포트가 같으면 등록됨(서버가 이미 정한 camera_id 는 그대로)
void markRegistered(std::vector<Found>& rows, const nlohmann::json& cameras);
// 비고(S8-05) — 등록됨 · 응답 없음 · 시각 오차 · Profile S 만 · 멀티 센서 · 신규
void noteFor(Found& f, const nlohmann::json& cameras);
// rows 에 f 를 더한다(같은 key 면 바꾼다)
void mergeFound(std::vector<Found>& rows, Found f);

// "10.0.50.1" ~ "10.0.50.254" → 주소 목록. 잘못된 주소 · 거꾸로 · kMaxRange 초과면 nullopt.
std::optional<QStringList> expandRange(const QString& from, const QString& to);

// ---- 조사(S9) ----

// 서버가 조사를 진행 작업으로 주면(202 {probe_id, state:"running", steps} → GET /discovery/probe/{id}) 단계마다
// 진행(status "running" · "in_progress" = Running …)과 걸린 ms 가 보인다. 한 번에 끝내는 서버면 결과가 올 때까지 Waiting.
enum class StepMark { Ok, Warn, Fail, Waiting, Skipped, Running };
QString markText(StepMark m);  // ✓ ⚠ ✕ · — …(글자 표기 — 화면은 아이콘으로 그린다)
QString stepName(int index);   // 0 → "시각" … 9 → "녹화G"
std::vector<StepMark> stepMarks(const nlohmann::json& probe);
QString stepError(const nlohmann::json& probe, int index);
// 끝난 단계 수(성공 · 일부 · 실패 · 해당 없음)
int stepsDone(const nlohmann::json& probe);
// 진행 중 상태 "… n/10" 의 n — 진행 중인 단계 번호(캔버스 1~3 ✓ · 4 … → "4/10"), 없으면 끝난 단계 수
int progressStep(const nlohmann::json& probe);
// 단계마다 걸린 ms(steps[].ms · elapsed_ms) — 없으면 빈 글자
QString stepMs(const nlohmann::json& probe, int index);
// 단계 칸 아래 글: 실패한 단계는 HTTP 코드(캔버스 '401' · '423'), 그 밖은 ms
QString stepSub(const nlohmann::json& probe, int index);
// 걸린 시간 합(ms) — 단계 ms 를 하나도 주지 않으면 0
qint64 stepsTotalMs(const nlohmann::json& probe);

// 장치 단계가 인증으로 실패했는가(HTTP 401 · NotAuthorized)
bool authFailed(const nlohmann::json& probe);
// 카메라가 로그인을 잠갔는가(HTTP 423 · Locked) — 풀릴 때까지 다시 묻지 않는다
bool authLocked(const nlohmann::json& probe);
// 풀림 예상 시각 "HH:mm"(조사 결과의 locked_until, 없으면 빈 글자)
QString lockedUntil(const nlohmann::json& probe);
// RTSP Basic 인증만 되는 카메라(basic_only: true 또는 rtsp_auth "basic") — 카메라별로 허용해야 영상을 받는다
bool basicOnly(const nlohmann::json& probe);
// 조사가 진행 중인가(state · probe_state 가 running)
bool probeRunning(const nlohmann::json& probe);

struct Profile {
  QString token, codec;
  int width = 0, height = 0;
  double fps = 0;
  int kbps = 0;
  QString rate_control;  // VBR · CBR(카메라가 알리면)
  int gov = 0;
  bool usable = true;  // MJPEG 은 사다리 제외
};
std::vector<Profile> profiles(const nlohmann::json& probe);
QString resolution(const Profile& p);
QString bitrateText(const Profile& p);  // "6,144 kbps VBR" · "3,072 kbps" · "—"
QString gopText(const Profile& p);   // 표 칸 "60 (3.0초)"
QString gopShort(const Profile& p);  // 권고 글 "60 (3초)" · "32 (1.3초)"(정수 초면 소수점 없이)
// 녹화 · 라이브 자동 선택(서버가 고른 record_profile · live_profile)
std::pair<QString, QString> autoProfiles(const nlohmann::json& probe);
// 3단계 자동 선택: 녹화 · 라이브가 아닌 것 중 가장 큰 것(같으면 H.265). 없으면 빈 글자(= 안 씀).
QString autoThird(const nlohmann::json& probe, const QString& record, const QString& live);
// 카메라 ladder(R20.1) — tokens 의 프로파일을 해상도 순 [{profile, width, height, fps, kbps}]
nlohmann::json ladder(const nlohmann::json& probe, const QStringList& tokens);

// 권고(S9-04) — 해당 없으면 빈 글자
QString gopAdvice(const Profile& record);         // "60 (3초) → 20 (1초)"
QString timeAdvice(const nlohmann::json& probe);  // "+2.4초"
// 시각 권고의 NTP 글 — 조사 결과 date_time_type(맨 위 또는 capabilities.device)이 "NTP" 면 "NTP 어긋남",
// "Manual" 이면 "NTP 없음", 알리지 않으면 "NTP 확인"
QString ntpState(const nlohmann::json& probe);

// 조사 결과의 프로파일 GOP 를 바꾼다(권고 적용 · 되돌리기 뒤 표 · 권고 글이 따라가게)
void setProfileGov(nlohmann::json& probe, const QString& token, int gov);

// 기능 요약(S9-05) — (이름, 값). 값 앞 "✓ " = 가능(okt), "… " = 그 단계가 아직 조사 중(tx3).
//   PTZ "없음 · 디지털만"(ptz.digital) · 오디오 "입력 n · 출력 m · 녹음 잠금"(audio.outputs) ·
//   엣지 녹화 "✓ 백필 가능 · SD 256GB"(recording.storage_gb) · 메타데이터 "사람 · 차량 분류"(metadata.classes)
std::vector<std::pair<QString, QString>> features(const nlohmann::json& probe);

// ---- 검색 위치(S8-03) — GET /api/v1/system/nics {node, nics:[{name, cidr, address}], camera_subnets:[…]} ----
struct Nic {
  QString name, cidr, address;
};
std::vector<Nic> parseNics(const nlohmann::json& body);
QStringList cameraSubnets(const nlohmann::json& body);
// "10.0.0.0/16" 이 ip 를 품는가 · 두 대역이 겹치는가
bool cidrContains(const QString& cidr, const QString& ip);
bool cidrOverlaps(const QString& a, const QString& b);
// 망 다름 — 응답이 없을 때, 고른 NIC 이 닿지 않는 카메라 대역(target)과 그 대역에 닿는 다른 NIC(suggest, 없으면 빈 글자)
struct NetMismatch {
  QString target, suggest;
};
std::optional<NetMismatch> netMismatch(const std::vector<Nic>& nics, const QString& chosen, const QStringList& subnets);

// 등록 이름 제안: Scopes name → 제조사 모델 → host
QString cameraName(const Found& f);
// 조사 화면(S9)의 카메라 이름 — 캔버스 "Hikvision DS-2CD2387" · "Axis P3268-LVE" 처럼 "<제조사> <모델>", 같은 기종이 둘
// 이상이면(twin) 캔버스 "주차 XNO-8082R" 처럼 "<위치> <모델>" 로 가른다. 없으면 Scopes name → host.
QString displayName(const Found& f, bool twin = false);
// 같은 제조사 · 모델(대소문자 무시)인가 — 모델을 모르면 같지 않다
bool sameModel(const Found& a, const Found& b);
// POST /cameras 본문. 조사가 없거나(배치만) 실패했으면 접속 정보만 싣는다(조사는 카메라 설정에서 다시 한다).
// third = 3단계 토큰("none" · 빈 글자 = 안 씀), allow_basic = RTSP Basic 허용(allow_basic_auth, 켜면 경고 · 감사).
nlohmann::json cameraBody(const Found& f, const QString& user, const QString& password, const QString& record,
                          const QString& live, const QString& third = {}, bool allow_basic = false);

}  // namespace nvr::client::screens::discovery
