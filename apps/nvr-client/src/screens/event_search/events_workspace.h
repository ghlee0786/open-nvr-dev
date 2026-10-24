#pragma once
// 이벤트 검색 작업 공간 — 위 탭(이벤트 검색 S6 · 북마크 · 증거 보존 S21) + 아래 두 화면.
// objectName: 작업 공간 "eventsWorkspace" · 탭 "S6-tab" · "S21-tab".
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
};

}  // namespace nvr::client::screens::event_search
