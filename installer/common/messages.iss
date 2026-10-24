; 서버 · 클라이언트 설치 관리자가 함께 쓰는 화면 문구(한국어 · 영어).
; %1 · %2 … 는 FmtMessage 로 채운다.

[CustomMessages]
; ---- 공통 창 ----
korean.KeepTitle=기존 설정
english.KeepTitle=Existing settings
korean.KeepSub=이 PC 에 이전 설치의 설정이 있습니다.
english.KeepSub=Settings from a previous installation were found on this PC.
korean.KeepKeep=기존 설정 유지(권장) — 설정 창을 건너뜁니다
english.KeepKeep=Keep existing settings (recommended) — skip the settings pages
korean.KeepEdit=설정 창을 다시 보고 고칩니다
english.KeepEdit=Review and change the settings
korean.KeepNote=설치 유형 · 데이터 폴더처럼 업그레이드에서 바꿀 수 없는 항목은 읽기 전용으로 보입니다. 바꾸려면 설치 뒤 관리 화면 · 명령줄에서 재구성하세요.
english.KeepNote=Items that cannot change during an upgrade (such as the installation type or data folder) are shown read-only. Reconfigure them after setup from the management screen or command line.
korean.Browse=찾아보기...
english.Browse=Browse...
korean.Fix=고치기
english.Fix=Change
korean.Changed=(바뀜)
english.Changed=(changed)
korean.SecretSet=설정됨
english.SecretSet=set
korean.SecretUnset=설정 안 함
english.SecretUnset=not set
korean.Yes=예
english.Yes=Yes
korean.No=아니요
english.No=No
korean.SummaryTitle=요약
english.SummaryTitle=Summary
korean.SummarySub=설치에 쓸 값을 확인하세요. 고칠 창을 고르고 [고치기] 를 누르면 그 창으로 돌아갑니다.
english.SummarySub=Check the values that will be used. Pick a page and click [Change] to go back to it.
korean.ValidateErrors=다음 항목을 고쳐야 다음으로 넘어갈 수 있습니다:%n%n%1
english.ValidateErrors=Please correct the following before continuing:%n%n%1
korean.ValidateWarnings=확인이 필요한 항목이 있습니다:%n%n%1%n%n이대로 계속할까요?
english.ValidateWarnings=Some items need your attention:%n%n%1%n%nContinue anyway?
korean.SilentInvalid=설정 검사에 실패해 아무것도 바꾸지 않고 멈춥니다. 항목과 사유는 설치 로그를 보세요.
english.SilentInvalid=Setup validation failed; nothing was changed. See the setup log for each item and reason.
korean.ProbeTitle=연결 시험
english.ProbeTitle=Connection test
korean.ProbeOk=연결됨: %1
english.ProbeOk=Connected: %1
korean.ProbeFail=연결하지 못했습니다: %1
english.ProbeFail=Could not connect: %1
korean.ProbeReachOnly=%1 에 닿았습니다(HTTP %2). 이 설치 파일은 인증서 · 제품 확인을 하지 못해 도달만 확인했습니다.
english.ProbeReachOnly=%1 is reachable (HTTP %2). This setup could only check reachability, not the certificate or product.
korean.Test=시험
english.Test=Test

; ---- 판 · 업그레이드 · 사전 확인 ----
korean.Downgrade=이미 설치된 판(%1)이 이 설치 파일(%2)과 같거나 더 높습니다. 낮은 판으로 바꾸려면 /ALLOWDOWNGRADE=1 을 주세요.
english.Downgrade=The installed version (%1) is the same as or newer than this setup (%2). Pass /ALLOWDOWNGRADE=1 to install an older version.
korean.DirNotEmpty=고른 폴더가 비어 있지 않습니다. 업그레이드 때 프로그램 폴더를 통째로 비우므로 빈 폴더 또는 새 폴더를 고르세요.
english.DirNotEmpty=The selected folder is not empty. Upgrades empty the program folder entirely, so choose an empty or new folder.
korean.SecretArgIgnored=비밀번호는 명령줄 · 응답 파일로 받지 않습니다 — %1 를 무시했습니다(%1File= 로 파일 경로를 주세요).
english.SecretArgIgnored=Passwords are never taken from the command line or answer file — %1 was ignored (pass a file path with %1File=).

; ---- 설치 뒤 확인 ----
korean.StepUnsupported=%1: 이 판의 실행 파일이 이 명령을 지원하지 않습니다(종료 코드 %2).
english.StepUnsupported=%1: the program in this build does not support this command (exit code %2).
korean.StepFailed=%1: 실패(종료 코드 %2).
english.StepFailed=%1: failed (exit code %2).
korean.PostFailedTitle=설치됨 — 운영 불가
english.PostFailedTitle=Installed — not operational
korean.PostOkTitle=완료
english.PostOkTitle=Completed
korean.PostFailedText=설치 뒤 확인에서 다음이 실패했습니다:%n%n%1%n%n설치 로그: %2
english.PostFailedText=The following post-install checks failed:%n%n%1%n%nSetup log: %2

; ---- 슬라이드 ----
korean.SlideHint=설치하는 동안 제품 기능을 소개합니다.
english.SlideHint=A quick tour while the files are installed.

; ---- 제거 ----
korean.PurgeAsk=설정과 데이터까지 지울까요?%n%n[아니요](권장) — 프로그램만 지우고 설정 · 데이터는 남깁니다. 다시 설치하면 그대로 씁니다.%n[예] — 다음 단계에서 한 번 더 확인합니다.
english.PurgeAsk=Also delete settings and data?%n%n[No] (recommended) — remove the program only and keep settings and data for a later reinstall.%n[Yes] — you will be asked to confirm once more.
korean.PurgeSilentNeedsConfirm=/PURGEDATA=1 에는 확인 값(%1)이 함께 있어야 합니다 — 제거를 멈춥니다.
english.PurgeSilentNeedsConfirm=/PURGEDATA=1 requires the matching confirmation (%1) — uninstall stopped.
korean.PurgeMismatch=입력한 값이 맞지 않아 데이터는 지우지 않습니다.
english.PurgeMismatch=The value did not match; data will not be deleted.
korean.OK=확인
english.OK=OK
korean.Cancel=취소
english.Cancel=Cancel

; ---- 검사 사유(설치 관리자 기본 검사) ----
korean.V_Required=%1: 값을 입력하세요.
english.V_Required=%1: a value is required.
korean.V_Int=%1: %2 ~ %3 사이의 정수여야 합니다.
english.V_Int=%1: must be a whole number from %2 to %3.
korean.V_Choice=%1: 허용 값은 %2 입니다.
english.V_Choice=%1: allowed values are %2.
korean.V_PortInUse=%1: 포트 %2 를 이미 다른 프로그램이 쓰고 있습니다.
english.V_PortInUse=%1: port %2 is already in use by another program.
korean.V_PortSame=%1: 다른 포트(%2)와 같습니다.
english.V_PortSame=%1: same as another port (%2).
korean.V_PortDev=%1: %2 는 개발 판이 쓰는 대역(17000~17999)입니다.
english.V_PortDev=%1: %2 is in the range used by development builds (17000-17999).
korean.V_PathAbs=%1: 드라이브부터 시작하는 전체 경로(예 D:\NVR)를 입력하세요.
english.V_PathAbs=%1: enter a full path starting with a drive (e.g. D:\NVR).
korean.V_PathWrite=%1: %2 에 쓸 수 없습니다.
english.V_PathWrite=%1: cannot write to %2.
korean.V_PathNtfs=%1: %2 의 파일 시스템이 NTFS 가 아닙니다(%3).
english.V_PathNtfs=%1: the file system of %2 is not NTFS (%3).
korean.V_PathOverlap=%1: %2 와 겹칩니다.
english.V_PathOverlap=%1: overlaps with %2.
korean.V_DiskFree=%1: 여유 공간(%2 GB)이 할당(%3 GB)보다 적습니다.
english.V_DiskFree=%1: free space (%2 GB) is less than the allocation (%3 GB).
korean.V_SysDrive=%1: 시스템 드라이브에 녹화 볼륨을 두면 녹화가 OS 디스크를 채울 수 있습니다.
english.V_SysDrive=%1: a recording volume on the system drive can fill the OS disk.
korean.V_Volume=%1: '%2' 는 '경로;할당' 형식이 아닙니다(할당은 GB 수 또는 %%).
english.V_Volume=%1: '%2' is not in 'path;allocation' form (allocation in GB or %%).
korean.V_VolumeNeeded=%1: 녹화 볼륨을 하나 이상 지정하세요.
english.V_VolumeNeeded=%1: specify at least one recording volume.
korean.V_Cidr=%1: '%2' 는 대역 형식(예 192.168.10.0/24)이 아닙니다.
english.V_Cidr=%1: '%2' is not a network range (e.g. 192.168.10.0/24).
korean.V_CidrAll=%1: '%2' — /0(모든 주소)은 허용하지 않습니다.
english.V_CidrAll=%1: '%2' — /0 (every address) is not allowed.
korean.V_Ip=%1: '%2' 는 IP 주소가 아닙니다.
english.V_Ip=%1: '%2' is not an IP address.
korean.V_IpHost=%1: '%2' — 대역이 아니라 단일 호스트 IP 를 입력하세요.
english.V_IpHost=%1: '%2' — enter a single host IP, not a range.
korean.V_Addr=%1: '%2' 는 '호스트:포트' 형식이 아닙니다.
english.V_Addr=%1: '%2' is not in 'host:port' form.
korean.V_Https=%1: '%2' — https:// 주소만 쓸 수 있습니다(평문 연결은 거부합니다).
english.V_Https=%1: '%2' — only https:// addresses are allowed (plain-text connections are refused).
korean.V_File=%1: 파일 '%2' 이(가) 없습니다.
english.V_File=%1: file '%2' does not exist.
korean.V_Fp=%1: '%2' 는 SHA-256 지문(16진수 64자리)이 아닙니다.
english.V_Fp=%1: '%2' is not a SHA-256 fingerprint (64 hex digits).
korean.V_UserId=%1: 영문자로 시작하는 3~32자(영문 · 숫자 · . _ -)여야 합니다.
english.V_UserId=%1: 3-32 characters starting with a letter (letters, digits, . _ -).
korean.V_PwLen=%1: 9자 이상 64자 이하여야 합니다.
english.V_PwLen=%1: must be 9 to 64 characters long.
korean.V_PwClass=%1: 영문 대문자 · 소문자 · 숫자 · 특수문자를 각각 하나 이상 넣으세요.
english.V_PwClass=%1: include at least one uppercase letter, lowercase letter, digit and symbol.
korean.V_PwId=%1: 사용자 ID 를 포함할 수 없습니다.
english.V_PwId=%1: must not contain the user ID.
korean.V_PwRepeat=%1: 같은 문자를 3번 이상 연달아 쓸 수 없습니다.
english.V_PwRepeat=%1: the same character must not repeat 3 or more times in a row.
korean.V_PwSeq=%1: 연속된 문자 · 숫자 · 키보드 배열(예 abc · 321 · qwe)을 쓸 수 없습니다.
english.V_PwSeq=%1: must not contain sequences (e.g. abc, 321, qwe).
korean.V_PwMatch=%1: 두 칸이 다릅니다.
english.V_PwMatch=%1: the two entries differ.
korean.V_CertBuiltin=%1: 인증서 내용(체인 · 유효기간 · 키 강도 · 주소)은 이 설치 파일이 확인하지 못했습니다 — 설치 뒤 자가 진단이 확인합니다.
english.V_CertBuiltin=%1: this setup could not inspect the certificate (chain, validity, key strength, names) — the post-install self-check will.
korean.V_DebugLog=%1: debug 는 로그가 빨리 늘고 자세한 내용이 남습니다.
english.V_DebugLog=%1: debug grows logs quickly and records more detail.
korean.V_SameDrive=%1: 데이터 폴더와 같은 드라이브입니다 — 다른 드라이브나 이동식 매체를 권장합니다.
english.V_SameDrive=%1: on the same drive as the data folder — another drive or removable media is recommended.
korean.V_Certified=%1: 인증 평가 구성에서는 off 만 쓸 수 있습니다.
english.V_Certified=%1: only off is allowed in the certified configuration.
korean.V_NtpOffset=%1: %2 와 시각 차이가 %3 초입니다(1초 넘음).
english.V_NtpOffset=%1: clock offset to %2 is %3 s (more than 1 s).
korean.V_NtpFail=%1: %2 에서 시각을 받지 못했습니다.
english.V_NtpFail=%1: no time received from %2.
