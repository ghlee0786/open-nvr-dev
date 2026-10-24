#include "screens/live/live_page.h"

#include <utility>

#include <QLabel>
#include <QSignalBlocker>
#include <QTabBar>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"

namespace nvr::client::screens::live {

LivePage::LivePage(layout::LayoutModel* model, GridFactory make_grid, DetachedProbe detached, QWidget* parent)
    : QWidget(parent), model_(model), make_grid_(std::move(make_grid)), detached_(std::move(detached)),
      tab_bar_(new QTabBar(this)), layout_(new QVBoxLayout(this)) {
  setObjectName(QStringLiteral("livePage"));
  layout_->setContentsMargins(0, 0, 0, 0);
  layout_->setSpacing(0);
  tab_bar_->setObjectName(QStringLiteral("liveTabs"));
  tab_bar_->setExpanding(false);
  layout_->addWidget(tab_bar_);
  connect(tab_bar_, &QTabBar::currentChanged, this, [this](int i) {
    if (i >= 0) model_->setActiveTab(tab_bar_->tabData(i).toString());
  });
}

QString LivePage::activeTab() const { return qs(model_->layout().active_tab); }

void LivePage::refreshTabs() {
  const QSignalBlocker block(tab_bar_);
  while (tab_bar_->count() > 0) tab_bar_->removeTab(0);
  for (const layout::Tab& t : model_->layout().tabs) {
    const int i = tab_bar_->addTab(qs(t.name));
    tab_bar_->setTabData(i, qs(t.id));
    if (t.id == model_->layout().active_tab) tab_bar_->setCurrentIndex(i);
  }
}

void LivePage::showActiveTab() {
  const QString tab = activeTab();
  const bool detached = !tab.isEmpty() && detached_(tab);
  if (content_ && grid_ && grid_->tabId() == tab && !detached) return;
  if (content_ && !grid_ && content_->property("nvrTab").toString() == tab &&
      content_->property("nvrDetached").toBool() == detached)
    return;
  delete content_;  // 그리드면 그 라이브를 닫는다
  grid_ = nullptr;
  if (!tab.isEmpty() && !detached) {
    grid_ = make_grid_(tab);
    content_ = grid_;
  } else {
    auto* label = new QLabel(detached ? QStringLiteral("이 탭은 분리된 창에 표시 중이다") : QStringLiteral("탭이 없다"));
    label->setAlignment(Qt::AlignCenter);
    label->setProperty("nvrTab", tab);
    label->setProperty("nvrDetached", detached);
    content_ = label;
  }
  layout_->addWidget(content_, 1);
  if (grid_) grid_->setFocus();
}

}  // namespace nvr::client::screens::live
