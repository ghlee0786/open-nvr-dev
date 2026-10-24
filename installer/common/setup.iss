; 서버 · 클라이언트 설치 관리자가 함께 쓰는 [Setup] · 언어 · 파일 · 코드.
; 각 설치 스크립트가 아래 값을 #define 한 뒤 이 파일을 include 한다:
;   Component(server | client) · ComponentTitle(Server | Client) · AppIdGuid · ProductName · ExeName · MinWinVersion
; 명령줄(/D)로 바꿀 수 있는 값: AppVersion · StageDir(설치할 파일을 모아 둔 폴더) · OutputDir · SignToolName · SelfTest

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#define RepoDir AddBackslash(SourcePath) + "..\.."
#define MediaDir RepoDir + "\installer\assets"
#ifndef StageDir
  #define StageDir RepoDir + "\build\installer\stage\" + Component
#endif
#ifndef OutputDir
  #define OutputDir RepoDir + "\dist"
#endif
#define IconFile RepoDir + "\assets\icons\" + Component + "\nvr-" + Component + ".ico"
#define Wizard(kind) MediaDir + "\wizard\" + Component + "-" + kind + "-100.png," + \
  MediaDir + "\wizard\" + Component + "-" + kind + "-125.png," + \
  MediaDir + "\wizard\" + Component + "-" + kind + "-150.png," + \
  MediaDir + "\wizard\" + Component + "-" + kind + "-200.png"

[Setup]
; AppId 는 한 번 정하면 바꾸지 않는다 — 바꾸면 업그레이드가 아니라 다른 제품으로 깔린다.
AppId={{{#AppIdGuid}}
AppName={#ProductName}
AppVersion={#AppVersion}
AppVerName={#ProductName} {#AppVersion}
AppPublisher=Open NVR contributors
AppPublisherURL=https://github.com/ghlee0786/open-nvr
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#ProductName}
DefaultDirName={autopf}\OpenNVR\{#ComponentTitle}
DisableDirPage=auto
DisableProgramGroupPage=yes
DefaultGroupName=Open NVR
DisableWelcomePage=no
UsePreviousAppDir=yes
UsePreviousLanguage=yes
ShowLanguageDialog=auto
OutputDir={#OutputDir}
OutputBaseFilename=OpenNVR-{#ComponentTitle}-{#AppVersion}-x64-setup
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\{#ExeName}
UninstallDisplayName={#ProductName}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion={#MinWinVersion}
#ifdef SelfTest
; 자체 시험 빌드는 설치하지 않고 로직만 돌린다 — 권한 상승 창을 띄우지 않는다.
PrivilegesRequired=lowest
#else
PrivilegesRequired=admin
#endif
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern dynamic
WizardImageFile={#Wizard("large")}
WizardSmallImageFile={#Wizard("small")}
; 다크 모드에서도 같은 그림을 쓴다(지정하지 않으면 Inno 기본 그림으로 바뀐다) — 그림 자체가 제품의 다크 토큰으로 그려져 있다
WizardImageFileDynamicDark={#Wizard("large")}
WizardSmallImageFileDynamicDark={#Wizard("small")}
LicenseFile={#RepoDir}\LICENSE
InfoBeforeFile={#RepoDir}\NOTICE
SetupLogging=yes
RestartApplications=no
#ifdef SignToolName
; 설치 파일과 제거 프로그램에 Authenticode 서명(서명 도구 정의는 ISCC 의 /S 로 받는다).
SignTool={#SignToolName}
SignedUninstaller=yes
#endif

[Languages]
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Files]
Source: "{#RepoDir}\LICENSE"; DestDir: "{app}"
Source: "{#RepoDir}\NOTICE"; DestDir: "{app}"

[InstallDelete]
; 업그레이드는 프로그램 폴더를 통째로 비우고 새로 깐다 — 옛 판에만 있던 DLL 이 남아 섞이지 않게.
; 설정 · 데이터는 프로그램 폴더 밖에 있으므로 건드리지 않는다.
Type: filesandordirs; Name: "{app}\*"; Check: ShouldEmptyAppDir

#include "messages.iss"
#include "scenes.iss"
#include "code.iss"
