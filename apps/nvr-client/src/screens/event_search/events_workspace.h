#pragma once
// 이벤트 검색 작업 공간 — 두 화면(이벤트 검색 S6 · 북마크 · 증거 보존 S21)을 겹쳐 두고, 보이는 화면의 위 줄 맨 앞에
// 세그먼트 [이벤트 검색 | 북마크 · 증거 보존] 를 옮겨 단다(와이어프레임: 따로 탭 줄을 두지 않는다).
// objectName: 작업 공간 "eventsWorkspace" · 세그먼트 "eventsTabs" · 탭 "S6-tab" · "S21-tab".
#include <QWidget>

#include "screens/event_search/event_search_page.h"
#include "screens/event_search/evidence_page.h"

class QButtonGroup;
class QStackedWidget;

namespace nvr::client::screens::event_search {

class EventsWorkspace : public QWidget {
  Q_OBJECT
 public:
  enum class Tab { Search, Evidence };

  EventsWorkspace(EventSearchPage::Deps search, EvidencePage::Deps evidence, QWidget* parent = nullptr);

  void showTab(Tab tab);
  Tab tab() const;
  EventSearchPage* search() const { return search_; }
  EvidencePage* evidence() const { return evidence_; }

 private:
  EventSearchPage* search_;
  EvidencePage* evidence_;
  QStackedWidget* stack_;
  QButtonGroup* tabs_;
  QWidget* segment_ = nullptr;
};

}  // namespace nvr::client::screens::event_search
