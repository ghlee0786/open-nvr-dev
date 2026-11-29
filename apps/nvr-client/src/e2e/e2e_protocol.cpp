#include "e2e/e2e_protocol.h"

#include <array>
#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QKeySequence>
#include <QMetaType>

namespace nvr::client::e2e {

namespace {

constexpr std::array<std::pair<Op, const char*>, 12> kOps{{{Op::Find, "find"},
                                                           {Op::Click, "click"},
                                                           {Op::DoubleClick, "dblclick"},
                                                           {Op::RightClick, "rightclick"},
                                                           {Op::Type, "type"},
                                                           {Op::Key, "key"},
                                                           {Op::Drag, "drag"},
                                                           {Op::Wait, "wait"},
                                                           {Op::Grab, "grab"},
                                                           {Op::State, "state"},
                                                           {Op::Invoke, "invoke"},
                                                           {Op::Record, "record"}}};

bool nonEmptyString(const QJsonObject& o, const char* key) {
  const QJsonValue v = o.value(QLatin1StringView(key));
  return v.isString() && !v.toString().isEmpty();
}

}  // namespace

QString opName(Op op) {
  for (const auto& [o, name] : kOps)
    if (o == op) return QString::fromLatin1(name);
  return {};
}

ParseResult parseCommand(const QByteArray& line) {
  ParseResult r;
  QJsonParseError perr;
  const QJsonDocument doc = QJsonDocument::fromJson(line.trimmed(), &perr);
  if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
    r.error = QStringLiteral("JSON 객체가 아니다: %1").arg(perr.errorString());
    return r;
  }
  const QJsonObject o = doc.object();
  r.id = o.value(QLatin1StringView("id"));
  if (r.id.isUndefined()) r.id = QJsonValue::Null;

  const QString cmd = o.value(QLatin1StringView("cmd")).toString();
  std::optional<Op> op;
  for (const auto& [value, name] : kOps)
    if (cmd == QLatin1StringView(name)) op = value;
  if (!op) {
    r.error = cmd.isEmpty() ? QStringLiteral("cmd 가 없다") : QStringLiteral("모르는 명령: %1").arg(cmd);
    return r;
  }

  auto missing = [&](const char* field) {
    r.error = QStringLiteral("%1: %2 가 없다").arg(cmd, QLatin1StringView(field));
    return r;
  };
  switch (*op) {
    case Op::Find:
    case Op::Click:
    case Op::DoubleClick:
    case Op::RightClick:
    case Op::Wait:
    case Op::State:
      if (!nonEmptyString(o, "objectName")) return missing("objectName");
      break;
    case Op::Type:
      if (!o.value(QLatin1StringView("text")).isString()) return missing("text");
      break;
    case Op::Key:
      if (!nonEmptyString(o, "seq")) return missing("seq");
      if (QKeySequence(o.value(QLatin1StringView("seq")).toString()).isEmpty()) {
        r.error = QStringLiteral("key: 읽을 수 없는 키 '%1'").arg(o.value(QLatin1StringView("seq")).toString());
        return r;
      }
      break;
    case Op::Drag:
      if (!nonEmptyString(o, "from")) return missing("from");
      if (!nonEmptyString(o, "to")) return missing("to");
      break;
    case Op::Grab:
      if (!nonEmptyString(o, "path")) return missing("path");
      if (!nonEmptyString(o, "objectName") && !o.value(QLatin1StringView("window")).toBool())
        return missing("objectName 또는 window");
      break;
    case Op::Invoke:
      if (!nonEmptyString(o, "intent")) return missing("intent");
      if (o.contains(QLatin1StringView("args")) && !o.value(QLatin1StringView("args")).isObject()) {
        r.error = QStringLiteral("invoke: args 는 객체여야 한다");
        return r;
      }
      break;
    case Op::Record:
      if (!o.value(QLatin1StringView("on")).isBool()) return missing("on");
      if (o.value(QLatin1StringView("on")).toBool() && !nonEmptyString(o, "dir")) return missing("dir");
      break;
  }

  Command c;
  c.op = *op;
  c.id = r.id;
  c.args = o;
  c.objectName = o.value(QLatin1StringView("objectName")).toString();
  const QJsonValue timeout = o.value(QLatin1StringView("timeout_ms"));
  if (!timeout.isUndefined()) {
    if (!timeout.isDouble() || timeout.toDouble() < 0) {
      r.error = QStringLiteral("%1: timeout_ms 는 0 이상의 수여야 한다").arg(cmd);
      return r;
    }
    c.timeout_ms = timeout.toInt();
  }
  r.command = c;
  return r;
}

QByteArray okLine(const QJsonValue& id, QJsonObject result) {
  result.insert(QStringLiteral("id"), id);
  result.insert(QStringLiteral("ok"), true);
  return QJsonDocument(result).toJson(QJsonDocument::Compact) + '\n';
}

QByteArray errorLine(const QJsonValue& id, const QString& error) {
  QJsonObject o{{QStringLiteral("id"), id}, {QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
  return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
}

QJsonValue toJson(const QVariant& v) {
  if (!v.isValid()) return QJsonValue::Null;
  switch (v.metaType().id()) {
    case QMetaType::Bool:
      return v.toBool();
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Double:
    case QMetaType::Float:
      return v.toDouble();
    case QMetaType::QStringList:
      return QJsonValue::fromVariant(v);
    default:
      break;
  }
  const QJsonValue j = QJsonValue::fromVariant(v);
  if (!j.isNull() && !j.isUndefined()) return j;
  return v.toString();
}

bool valueMatches(const QJsonValue& want, const QVariant& have) {
  const QJsonValue h = toJson(have);
  if (want.isDouble() && h.isDouble()) return want.toDouble() == h.toDouble();
  // 목록 속성(tileStates 처럼)에 글 하나를 기대하면 「그 목록에 들어 있음」 — 목록끼리는 아래처럼 통째로 비교
  if (want.isString() && h.isArray()) return h.toArray().contains(want);
  // 글 하나인 속성(대표 tileState)에 목록을 기대하면 「그 중 하나와 같음」(sb5 첫 프레임 = T1 · T3 · T3s 중 하나)
  if (want.isArray() && h.isString()) return want.toArray().contains(h);
  auto text = [](const QJsonValue& j) {
    if (j.isBool()) return j.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (j.isDouble()) return QString::number(j.toDouble());
    if (j.isNull() || j.isUndefined()) return QString();
    if (j.isString()) return j.toString();
    return QString::fromUtf8(QJsonDocument::fromVariant(j.toVariant()).toJson(QJsonDocument::Compact));
  };
  return text(want) == text(h);
}

}  // namespace nvr::client::e2e
