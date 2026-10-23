#pragma once
// 409(다른 PC 가 먼저 저장) 때의 3-way 병합 — base = 마지막으로 동기화된 서버 판.
#include <QStringList>

#include "layout/layout.h"

namespace nvr::client::layout {

struct MergeResult {
  Layout layout;          // version 은 server 의 것
  QStringList conflicts;  // 양쪽에서 바뀌어 로컬 판을 고른 탭 id
};

// 탭 id 마다: 한쪽만 바뀌었으면 그쪽, 둘 다 바뀌었으면 로컬(conflicts 에 기록). 한쪽에서만 생긴 탭은 유지,
// 한쪽에서 지웠고 다른 쪽이 그대로면 지운다. 지움과 바꿈이 맞서면 바꾼 쪽을 살린다(conflicts 에 기록).
// 순서는 서버 탭 순서 뒤에 서버에 없는 로컬 탭(로컬 순서).
// 탭 밖(active_tab · rotation · playback · tree · shortcuts · windows · 모르는 키)은 같은 규칙을 키 단위로 —
// 셋이 모두 객체이면 그 안의 키마다, 아니면 값 통째로.
MergeResult mergeLayouts(const Layout& base, const Layout& local, const Layout& server);

}  // namespace nvr::client::layout
