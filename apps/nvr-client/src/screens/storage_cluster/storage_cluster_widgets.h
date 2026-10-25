#pragma once
// 저장소 · 이중화 페이지가 함께 쓰는 작은 부품 — 고정 폭 글꼴(경로 · 노드 주소 · 키 id) · 레이아웃 비우기 · 줄바꿈 값 칸.
#include <QFont>
#include <QString>

class QHBoxLayout;
class QLabel;
class QLayout;
class QWidget;

namespace nvr::client::net {
struct ApiResult;
}

namespace nvr::client::screens::storage_cluster {

// 동작 실패 한 줄(연결 · 권한 · 재인증 · 서버 준비 중 · 서버 글)
QString failReason(const net::ApiResult& r, const QString& perm);
// "이름 · 값" 한 줄(이름 칸 고정 폭)
QHBoxLayout* kv(const QString& key, QWidget* value, QWidget* parent);

// IBM Plex Mono(없으면 Consolas) — 요소 ID · 키 · IP 표기(공통 규칙 "글꼴")
QFont monoFont(int px);
QLabel* monoLabel(const QString& text, const QString& object_name, QWidget* parent);
QLabel* valueLabel(const QString& object_name, QWidget* parent);
// 구역 머리줄에 붙이는 "▲ 서버 준비 중" + ? (body · detail 에 기다리는 서버 항목). property screenState = server_pending.
QWidget* pendingMark(const QString& object_name, const QString& body, const QString& detail, QWidget* parent);
// 안의 위젯을 바로 지운다(deleteLater 아님) — 다시 채운 같은 objectName 을 시험 · E2E 가 옛 위젯과 헷갈리지 않게
void clearLayout(QLayout* layout);

}  // namespace nvr::client::screens::storage_cluster
