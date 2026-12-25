# JG OS 브라우저: YouTube 쇼츠

## 여는 방법
| 하고 싶은 것 | 방법 |
|---|---|
| 쇼츠 바로 보기 | YouTube 화면 위쪽의 `Shorts` 또는 주소 `https://www.youtube.com/shorts` |
| 쇼츠 하나 열기 | `https://www.youtube.com/shorts/영상ID` |
| 검색 결과의 쇼츠 | YouTube 첫 화면과 검색 결과의 "Shorts" 줄에서 그림 클릭 |
| 채널의 쇼츠 | `https://www.youtube.com/@채널/shorts` |

## 조작
- 다음/이전 영상: 마우스 휠, 아래/위 화살표, 화면 오른쪽 `Next`/`Prev` 버튼
- 영상이 끝나면 처음부터 다시 재생한다.
- 화질은 480p(480x854)로 시작한다. 바꾸려면 PageDown으로 내려가 `Quality`에서 고른다.
- 왼쪽/오른쪽 화살표(이동), 스페이스(재생/멈춤)는 일반 영상과 같다.
- 페이지가 아래로 내려가 있을 때 휠과 화살표는 스크롤이다. 맨 위에서만 영상을 바꾼다.

## 동작 방식 (`WinApps/webbrowser.c`)
- `parse_youtube_shorts`: 응답에서 `shortsLockupViewModel`, `reelItemRenderer`, `/shorts/`로 가는 `videoRenderer`, `reelWatchEndpoint`를 찾는다.
- `sh_more`: 목록 끝에서 `youtubei/v1/reel/reel_watch_sequence`로 다음 영상을 받고, 안 되면 쇼츠 필터를 건 검색으로 이어 간다.
- 재생은 일반 영상과 같은 경로(`load_youtube_watch`)를 쓰고, 화면만 세로로 잡는다.

## 확인한 것과 확인하지 못한 것
- 확인: 직접 만든 모의 YouTube 서버와 QEMU에서 쇼츠 줄, 채널 목록, 세로 재생, 휠/키/버튼 전환, 목록 이어받기, 반복 재생, 창 최대화, 일반 영상 페이지.
- 확인하지 못함: 실제 YouTube 접속과 실제 PC. 작업 환경에서 `www.youtube.com` 접속이 막혀 있었다. 응답 형식과 요청 값(검색 필터 `sp`, `sequenceParams`)은 알려진 형식을 기억에 따라 쓴 것이라, 실제와 다르면 쇼츠 목록이 비어 보일 수 있다.
- 로그인한 계정의 맞춤 추천, 좋아요, 댓글은 지원하지 않는다.
