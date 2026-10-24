#pragma once
// 로컬 데이터 폴더. 안의 파일: client.ini(QSettings Ini — 테마 등) · nodes.json(net) · layout-cache.json(layout).
#include <QString>

namespace nvr::client {

// 환경 변수 NVR_CLIENT_DATA_DIR 가 있으면 그것, 없으면 GenericDataLocation/<조직 이름>(Windows %LOCALAPPDATA%\OpenNVR).
// 폴더가 없으면 만들어 돌려준다.
QString appDataDir();

}  // namespace nvr::client
