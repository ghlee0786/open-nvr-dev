#include "screens/event_search/events_workspace.h"

#include <utility>

#include <QButtonGroup>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/kit/toolbar.h"
#include "ui/metrics.h"

namespace nvr::client::screens::event_search {

EventsWorkspace::EventsWorkspace(EventSearchPage::Deps search, EvidencePage::Deps evidence, QWidget* parent)
    : QWidget(parent),
      search_(new EventSearchPage(std::move(search))),
      evidence_(new EvidencePage(std::move(evidence))),
      stack_(new QStackedWidget(this)),
      tabs_(new QButtonGroup(this)) {
  setObjectName(QStringLiteral("eventsWorkspace"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* bar = new ui::kit::Toolbar(this);
  const std::pair<Tab, QString> items[] = {{Tab::Search, QStringLiteral("이벤트 검색")},
                                           {Tab::Evidence, QStringLiteral("북마크 · 증거 보존")}};
  for (const auto& [tab, text] : items) {
    auto* b = new QToolButton(bar);
    b->setObjectName(tab == Tab::Search ? QStringLiteral("S6-tab") : QStringLiteral("S21-tab"));
    b->setText(text);
    b->setCheckable(true);
    b->setFixedHeight(ui::metrics::kControl);
    tabs_->addButton(b, static_cast<int>(tab));
    bar->addWidget(b);
  }
  bar->addStretch();
  connect(tabs_, &QButtonGroup::idClicked, this, [this](int id) { showTab(static_cast<Tab>(id)); });
  col->addWidget(bar);
  stack_->addWidget(search_);
  stack_->addWidget(evidence_);
  col->addWidget(stack_, 1);
  // 카메라 이름은 검색 쪽이 받는다 — 북마크 표도 같은 이름을 쓴다
  connect(search_, &EventSearchPage::cameraNamesChanged, evidence_, &EvidencePage::setCameraNames);
  showTab(Tab::Search);
}

void EventsWorkspace::showTab(Tab tab) {
  tabs_->button(static_cast<int>(tab))->setChecked(true);
  stack_->setCurrentWidget(tab == Tab::Search ? static_cast<QWidget*>(search_) : evidence_);
  // 다른 화면(재생의 B)에서 더했을 수 있으므로 북마크 탭에 올 때마다 다시 받는다
  if (tab == Tab::Evidence) evidence_->reload();
}

EventsWorkspace::Tab EventsWorkspace::tab() const {
  return stack_->currentWidget() == search_ ? Tab::Search : Tab::Evidence;
}

}  // namespace nvr::client::screens::event_search
