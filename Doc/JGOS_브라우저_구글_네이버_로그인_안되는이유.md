# 구글, 네이버 로그인이 안 되는 이유 (2026-12-26)

실제 계정으로는 시험하지 못했다. 아래의 네이버 원인은 추정이다.

## 구글
- 브라우저가 `accounts.google.com`을 열지 않고 자체 로그인 화면으로 바꾼다. 그래서 구글 아이디와 비밀번호 입력 화면이 나오지 않는다.
- 자체 화면은 `google_oauth.cfg`에 넣은 OAuth 클라이언트 ID가 있어야 동작한다. 없으면 로그인을 시작할 수 없다.
- 방법: [JGOS_브라우저_구글_드라이브_문서.md](JGOS_브라우저_구글_드라이브_문서.md)

### 로그인 순서
1. 상단 `Account` → ID와 Secret 입력 → `Save OAuth Client`
2. `[Start Google Device Sign-In (Get Code)]` → 나온 코드를 휴대폰의 `google.com/device`에 입력하고 승인
3. `SIGNED IN`이 나오면 `My Subscriptions`, `Liked Videos`, `My Playlists`를 연다.

### 2026-12-26 시험 결과
구글을 흉내 낸 서버와 QEMU로 확인했다. 실제 구글 계정은 시험하지 못했다.

| 시험 | 결과 |
|---|---|
| 72자 ID와 Secret 입력, 저장, 코드 받기, 자동 확인, 로그인 | 정상 |
| `google_oauth.cfg`로 ID 넣기 | 정상 |
| 브라우저를 껐다 켠 뒤 로그인 유지 | 정상 |
| 한글 이름, 구독, 좋아요, 재생목록 | 정상 |
| 긴 액세스 토큰(1,006자) | 511자에서 잘리던 것을 고침 |
| Secret이 틀림 | 코드 화면에 멈추던 것을 고침. 이유가 나온다 |
| YouTube Data API v3를 켜지 않음 | "구독 없음"으로 나오던 것을 고침. `Google refused: ...`로 나온다 |
| ID가 틀림 | 이유가 나온다 |

실제 구글 인증 서버에 지어낸 ID를 보내 오류 답의 형식이 시험 서버와 같은 것을 확인했다.

### Status에 나오는 글
- `The OAuth client was not found`: ID를 잘못 넣음
- `client secret is invalid`: Secret을 잘못 넣음
- `Google refused: YouTube Data API v3 ...`: 구글 클라우드의 API 라이브러리에서 YouTube Data API v3를 켠다.

## 네이버
- 로그인 버튼에 반응이 없던 문제는 2026-12-25에 고쳤다. PC에서 새로 빌드해 USB에 넣어야 적용된다.
- 로그인 요청이 만들어지는 데까지만 확인했다. 네이버가 받아 주는지는 모른다.
- 남은 가능성: 자동 입력 방지 검사(`ncpt.naver.com`), 새 기기 확인이나 2단계 인증, JG OS 브라우저를 일반 브라우저로 인정하지 않음, 느린 처리.

## 확인할 것
- 누른 뒤의 화면 사진(아이디는 가린다), 창 아래의 글, `JGOSDBG.LOG`

## "액세스 차단됨 ... 400 오류: invalid_request"가 나올 때
아이디나 비밀번호 문제가 아니라, 앱이 보낸 로그인 요청을 구글이 받지 않은 것이다. 클라이언트 ID의 종류와 로그인 방법이 맞지 않을 때 날 수 있다(추정, `오류 세부정보`로 확인).

| 하려는 것 | 클라이언트 종류 | 방법 |
|---|---|---|
| 유튜브 구독, 좋아요 | TV 및 제한된 입력 기기 | JG OS의 `Account`에서 받은 코드를 `google.com/device`에 입력 |
| 구글 드라이브의 모든 파일 | 데스크톱 앱 | PC에서 `google-drive-login.ps1` |

두 가지를 다 쓰려면 ID를 두 개 만든다. 같은 프로젝트에 만들어도 된다.
