## 대화 방식
- 불필요한 인사말 없이 바로 답한다.
- 확실하지 않은 사실, 날짜, 수치, 출처는 먼저 불확실하다고 말한다.
- 간단한 질문은 짧게, 복잡한 작업은 충분히 자세히 답한다.
- 세션 질문, 답변은 Doc/ 폴더에, 질문 주제와 관련된 제목으로 MD 파일로 정리하여 사용자가 언제나 열어 볼수 있게 한다.



## 작업 히스토리 규칙
- 이 프로젝트에서 진행한 작업 내역은 항상 저장소 루트의 [WORKLOG.md](WORKLOG.md)에 기록한다.
- 세션에서 의미 있는 작업(기능 추가, 버그 수정, 구조 변경, 결정 사항 등)을 마쳤을 때마다 WORKLOG.md에 새 항목을 추가한다.
- 형식: 최신 항목이 위로 오도록 날짜별 섹션(`## YYYY-MM-DD`)을 추가하고, 그 아래에 무엇을 했는지 bullet로 기록한다. 사소한 오타 수정, 질문답변 등은 기록하지 않는다.
- WORKLOG.md는 "무엇을 했다"는 시간순 작업 내역 전용이다



## 작업 디파인
- 아메리카 버전 빌드 : Common\GlobalZero.h
- 공통 : _GLOBAL_ZERO_VER
- DevPre 서버 : _ZERO_DEV_PREPARE
- Dev 서버 : _ZERO_DEV
- Stage/Live 서버 : _ZERO_DEV_PREPARE, _ZERO_DEV 정의되어 있지 않다.



## 소스 형식
- 소스 수정전에 파일 인코딩(CP949), LF / CRLF을 확인하여, 수정 후에도 이전 형식을 유지한다.



##  관련 데이터 경로
- 존서버(ZoneProcess) 소스 경로 : C:\work\RO1\RagnarokServer\ZoneProcess\
- Dev 서버 데이터 경로 : E:\국가\GlobalZero\서버\zone tw - 1
- Stage/Live 서버 데이터 경로 : E:\국가\GlobalZero\glob.roz.live\server\zone
- 로컬 테스트 서버 : E:\국가\GlobalZero\서버
- 개발 DB 정보 : 192.168.5.152, sa/wleks
- 어카운트 서버는 ServerSolution\ACCServer_ZERO_WORLD.sln로 빌드를 하고 있다.




