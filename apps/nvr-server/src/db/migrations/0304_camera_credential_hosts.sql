-- 카메라 host 밖에서 자격 증명을 보내도 되는 호스트 목록(R15 ② · 사용자 결정 U-006). JSON 문자열 배열, 없으면 빈 목록 = 안 보냄.
ALTER TABLE cameras ADD COLUMN credential_hosts TEXT;
