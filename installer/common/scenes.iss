; 생성 파일 — installer/tools/make_media.py 가 installer/assets/screenshots/scenes.json 에서 만든다.
; 손으로 고치지 말고 scenes.json 을 고친 뒤 스크립트를 다시 돌린다.

#if Component == "server"
  #define Slides "E2E-SHOT-01,E2E-SHOT-05,E2E-SHOT-06,E2E-SHOT-07,E2E-SHOT-08"
[Files]
Source: "{#MediaDir}\screenshots\E2E-SHOT-01.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-05.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-06.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-07.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-08.png"; Flags: dontcopy
#endif

#if Component == "client"
  #define Slides "E2E-SHOT-01,E2E-SHOT-02,E2E-SHOT-03,E2E-SHOT-04,E2E-SHOT-06"
[Files]
Source: "{#MediaDir}\screenshots\E2E-SHOT-01.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-02.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-03.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-04.png"; Flags: dontcopy
Source: "{#MediaDir}\screenshots\E2E-SHOT-06.png"; Flags: dontcopy
#endif

[CustomMessages]
korean.Scene_E2E_SHOT_01=여러 카메라를 한 화면에서 실시간으로
english.Scene_E2E_SHOT_01=Watch many cameras live on one screen
korean.Scene_E2E_SHOT_02=날짜 · 시각으로 바로 찾아 고배속으로
english.Scene_E2E_SHOT_02=Jump to any date and time, play back at high speed
korean.Scene_E2E_SHOT_03=필요한 구간만 골라 MP4 로
english.Scene_E2E_SHOT_03=Export just the clip you need as MP4
korean.Scene_E2E_SHOT_04=모든 동작을 단축키 · 검색으로
english.Scene_E2E_SHOT_04=Every action by shortcut or search
korean.Scene_E2E_SHOT_05=장애가 나도 녹화가 이어지는 이중화
english.Scene_E2E_SHOT_05=Redundancy that keeps recording through failures
korean.Scene_E2E_SHOT_06=녹화가 실제로 저장되는지 한눈에
english.Scene_E2E_SHOT_06=See at a glance that recordings are really stored
korean.Scene_E2E_SHOT_07=ONVIF 카메라 자동 검색 · 등록
english.Scene_E2E_SHOT_07=Automatic ONVIF camera discovery and registration
korean.Scene_E2E_SHOT_08=저장 영상은 ARIA 암호화
english.Scene_E2E_SHOT_08=Stored video is encrypted with ARIA
