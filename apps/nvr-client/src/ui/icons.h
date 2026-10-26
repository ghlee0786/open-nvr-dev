#pragma once
// 아이콘(디자인 시스템 — Phosphor Regular · Fill, MIT). 리소스 :/icons/<이름>.svg 의 currentColor 를 색으로 바꿔
// (크기 × devicePixelRatio) 에 그리고 (이름 · 크기 · 색 · DPR) 로 캐시한다. 상태 기호를 글꼴 글리프(● ⚠ …)로 그리면
// Windows 에서 컬러 이모지로 대체될 수 있어 상태 표시는 모두 이 아이콘으로 그린다.
//   상태: record-fill(녹화) · circle(녹화 안 됨) · question(모름) · flag-fill(이벤트) · triangle-fill(주의)
//         x-circle-fill(오류) · diamond-fill(위험) · arrows-clockwise(전환 중)
//   도구: list(메뉴) · magnifying-glass(검색) · sun · moon(테마)
//   메뉴 막대 항목: app/menu_catalog.cpp 의 구성표가 이름을 정한다(Phosphor Regular)
#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

namespace nvr::client::ui {

// 테마를 따르는 아이콘: Normal tx2 · Active(hover) tx · Selected · 켜짐(On) ac · Disabled 45%. 그릴 때 지금 테마 색을 읽는다.
QIcon themedIcon(const QString& name);
// 정한 색의 아이콘(상태 아이콘 — 의미 색). Disabled 는 45%.
QIcon colorIcon(const QString& name, const QColor& color);
// 직접 그리는 위젯용. px 는 논리 크기, 모르는 이름이면 빈 QPixmap.
QPixmap iconPixmap(const QString& name, int px, const QColor& color, qreal dpr);
// 창 · 작업 표시줄 아이콘(assets/icons/client 의 PNG 여러 크기)
QIcon appIcon();

}  // namespace nvr::client::ui
