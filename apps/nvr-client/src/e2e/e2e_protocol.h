#pragma once
// 시험 드라이버의 줄 단위 JSON 명령 — 위젯 · 소켓 없이 시험되는 순수 부분.
//   요청 한 줄: {"id": <아무 값, 응답에 그대로>, "cmd": "<명령>", ...명령별 필드}
//   응답 한 줄: {"id": …, "ok": true, ...결과} 또는 {"id": …, "ok": false, "error": "<이유>"}
// 명령과 필수 필드:
//   find{objectName} · click{objectName} · dblclick{objectName} · rightclick{objectName}
//   type{text, objectName?} · key{seq, objectName?}(objectName 이 없으면 포커스 위젯)
//   drag{from, to}(둘 다 objectName) · wait{objectName, property?, value?, timeout_ms?}
//   grab{objectName | window: true, path, all_windows?} · state{objectName} · invoke{intent, args?}
//   record{on, dir(켤 때), fps?, max_frames?, redact?, redact_names?}(찍기 — fps 마다 가린 창 grab 을 <dir>/frame-NNNNN.jpg, 끄면 frames · ms)
#include <optional>

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVariant>

namespace nvr::client::e2e {

enum class Op { Find, Click, DoubleClick, RightClick, Type, Key, Drag, Wait, Grab, State, Invoke, Record };

struct Command {
  Op op = Op::Find;
  QJsonValue id;      // 요청의 id(없으면 null) — 응답에 그대로 싣는다
  QJsonObject args;   // 요청 전체(cmd · id 포함)
  QString objectName; // find · click 계열 · type · key · wait · grab · state 의 대상(없으면 빈 값)
  int timeout_ms = 5000;
};

struct ParseResult {
  std::optional<Command> command;
  QJsonValue id;  // 실패해도 id 는 읽을 수 있으면 싣는다
  QString error;
};

// 한 줄(끝의 \r\n 은 무시)을 명령으로 읽는다. 모르는 명령 · 빠진 필드는 error.
ParseResult parseCommand(const QByteArray& line);
QString opName(Op op);

// 응답 한 줄(끝에 \n 을 붙인다)
QByteArray okLine(const QJsonValue& id, QJsonObject result = {});
QByteArray errorLine(const QJsonValue& id, const QString& error);

// wait 의 value 와 위젯 상태 값 비교 — 수는 수로, 그 밖은 글자로 비교한다(true 와 "true" 는 같다).
// 받은 값이 목록이고 기대가 글 하나면 「들어 있음」, 기대가 목록이고 받은 값이 글 하나면 「그 중 하나」, 목록끼리는 통째.
bool valueMatches(const QJsonValue& want, const QVariant& have);
// 상태 응답에 싣는 값(QVariant → JSON, 모르는 형은 글자)
QJsonValue toJson(const QVariant& v);

}  // namespace nvr::client::e2e
