#pragma once
// 리소스 배지(AppBar) 값 — 이 PC(sysmon 표본) 또는 서버(/api/v1/system/health).
#include <cstdint>

#include <QList>
#include <QMetaType>
#include <QPair>
#include <QString>

namespace nvr::client {

enum class ResourceKind { Cpu, Gpu, Ram, Disk, Net };
enum class ResourceScope { ThisPc, Server };

struct ResourceMetric {
  ResourceKind kind = ResourceKind::Cpu;
  double percent = -1;                   // 0~100, <0 측정 불가
  QString detail;                        // 한 줄 요약
  QList<QPair<QString, QString>> items;  // 팝업 상세 행
  // 배지 · 팝업에 % 대신 보일 짧은 값(NET 처리량 "312M"). 비면 percent.
  // 맨 끝에 둔다 — 중간에 끼우면 {kind, percent, detail, items} 집합 초기화가 조용히 한 칸씩 밀린다.
  QString value;
};

struct ResourceSnapshot {
  ResourceScope scope = ResourceScope::ThisPc;
  int64_t taken_us = 0;
  QList<ResourceMetric> metrics;
};

enum class ResourceLevel { Normal, Warn, Danger };
// ≥90 Danger(●) · ≥70 Warn(▲) · 그 밖과 측정 불가는 Normal
ResourceLevel levelOf(double percent);
// CPU · GPU · RAM · 디스크 · NET
QString resourceName(ResourceKind kind);

}  // namespace nvr::client

Q_DECLARE_METATYPE(nvr::client::ResourceSnapshot)
