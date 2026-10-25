#include "screens/event_search/events_workspace.h"

#include <utility>

#include <QBoxLayout>
#include <QButtonGroup>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "screens/event_search/event_search_widgets.h"
#include "ui/kit/toolbar.h"

namespace nvr::client::screens::event_search {

namespace {

// 세그먼트를 위 줄(Toolbar)의 맨 앞으로 옮긴다
void dock(QWidget* segment, ui::kit::Toolbar* bar) {
  auto* box = qobject_cast<QBoxLayout*>(bar->layout());
  if (!box) return;
  if (segment->parentWidget() == bar) return;
  if (QWidget* old = segment->parentWidget())
    if (auto* old_box = qobject_cast<QBoxLayout*>(old->layout())) old_box->removeWidget(segment);
  segment->setParent(bar);
  box->insertWidget(0, segment);
  segment->show();
}

}  // namespace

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
  auto* s6 = new QToolButton;
  s6->setObjectName(QStringLiteral("S6-tab"));
  s6->setText(QStringLiteral("이벤트 검색"));
  s6->setCheckable(true);
  auto* s21 = new QToolButton;
  s21->setObjectName(QStringLiteral("S21-tab"));
  s21->setText(QStringLiteral("북마크 · 증거 보존"));
  s21->setCheckable(true);
  segment_ = segmentWidget(QStringLiteral("eventsTabs"), tabs_,
                           {{s6, static_cast<int>(Tab::Search)}, {s21, static_cast<int>(Tab::Evidence)}}, this);
  segment_->setAccessibleName(QStringLiteral("이벤트 작업 공간 탭"));
  connect(tabs_, &QButtonGroup::idClicked, this, [this](int id) { showTab(static_cast<Tab>(id)); });
  stack_->addWidget(search_);
  stack_->addWidget(evidence_);
  col->addWidget(stack_, 1);
  // 카메라 이름은 검색 쪽이 받는다 — 북마크 표도 같은 이름을 쓴다
  connect(search_, &EventSearchPage::cameraNamesChanged, evidence_, &EvidencePage::setCameraNames);
  connect(search_, &EventSearchPage::cameraPermsChanged, evidence_, &EvidencePage::setCameraPerms);
  showTab(Tab::Search);
}

void EventsWorkspace::showTab(Tab tab) {
  tabs_->button(static_cast<int>(tab))->setChecked(true);
  stack_->setCurrentWidget(tab == Tab::Search ? static_cast<QWidget*>(search_) : evidence_);
  dock(segment_, tab == Tab::Search ? search_->topBar() : evidence_->topBar());
  // 다른 화면(재생의 B)에서 더했을 수 있으므로 북마크 탭에 올 때마다 다시 받는다
  if (tab == Tab::Evidence) evidence_->reload();
}

EventsWorkspace::Tab EventsWorkspace::tab() const {
  return stack_->currentWidget() == search_ ? Tab::Search : Tab::Evidence;
}

}  // namespace nvr::client::screens::event_search
