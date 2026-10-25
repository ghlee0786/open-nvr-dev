# 결정 기록 — t-20261025-171559-f030 (계약 6: 클라이언트 --settings-dir)

## 1. --settings-dir 값을 어떻게 appDataDir 에 전하나
- options: (a) main 에서 qputenv("NVR_CLIENT_DATA_DIR") 로 환경 변수를 덮어씀 (b) common/paths 에 setSettingsDir() 를 두고 appDataDir 가 옵션 → 환경 변수 → 기본 순서로 고름
- chosen: (b)
- why: 우선순위가 코드에 그대로 드러나고 시험이 환경 변수를 건드리지 않고 순서를 확인할 수 있다. 클라이언트는 자식 프로세스를 띄우지 않으므로 환경 변수로 물려줄 필요가 없다(pattern: follow-recommended).
- effect: 자식에 물려줘야 하는 일이 생기면 main 에서 setSettingsDir 와 함께 qputenv 를 더하면 된다.

## 2. 테마 복원(ThemeManager::instance)을 옵션 해석 뒤로 옮김
- options: (a) QCommandLineParser 를 그대로 두고 ThemeManager 를 args.process 뒤로 (b) argv 를 따로 미리 훑어 --settings-dir 만 먼저 꺼냄
- chosen: (a)
- why: 옵션 해석은 설정을 읽지 않으므로 순서만 바꾸면 "설정을 읽는 무엇보다 먼저" 가 지켜진다. 별도 파서를 두지 않아 코드가 적다(pattern: reuse).
- effect: --help 출력은 기본 스타일 상태에서 나간다(콘솔 출력이라 차이 없음).
