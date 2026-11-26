#pragma once
// 로컬 데이터(설정) 폴더. 안의 파일: client.ini(QSettings Ini — 테마 등) · nodes.json(net) · layout-cache-<사용자 id>.json(layout — 사용자마다) ·
// known_servers.json(TOFU 지문, net/tls_trust). 클라이언트는 레지스트리 · named mutex/pipe · 고정 이름 임시 파일 같은
// 기계 전역 자원을 쓰지 않으므로, 설정 폴더가 다르면 한 PC 에서 여러 클라이언트가 서로를 보지 않는다.
#include <QString>

namespace nvr::client {

// 우선순위: setSettingsDir(--settings-dir) → 환경 변수 NVR_CLIENT_DATA_DIR → GenericDataLocation/<조직 이름>
// (Windows %LOCALAPPDATA%\OpenNVR). 폴더가 없으면 만들어 돌려준다.
QString appDataDir();
// --settings-dir 값(NVR_CLIENT_DATA_DIR 와 같은 뜻이고 그보다 앞선다). 빈 값이면 해제. 설정을 읽는 무엇보다 먼저 부른다.
void setSettingsDir(const QString& dir);

}  // namespace nvr::client
