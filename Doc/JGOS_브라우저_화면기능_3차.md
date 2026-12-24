# JG OS 브라우저 화면 기능 3차 (HTML · CSS · 스크립트 · 캔버스)

요청: "Js script html 화면 표시 잘되게 모든 기능 추가"

## 확인한 것과 못 한 것
- 확인: 리눅스에서 실제 브라우저 소스를 돌리는 시뮬레이터로 시험 페이지를 그려 눈으로 확인, 주소 검사(ASan) 상태로 무작위 조작 6,000회와 무작위 HTML/CSS/캔버스 시험을 오류 없이 통과.
- 확인: 이전 시험(모듈 16개, React·jQuery·Bootstrap·D3, 로그인 흐름)을 다시 돌려 이상 없음.
- **미확인: 실제 JG OS PC, QEMU, 실제 인터넷 사이트.** "모든 웹 표준"을 구현한 것은 아니며 아래 "아직 없는 것"이 남아 있다.
- 커널은 바뀌지 않았다. `webbrowser.exe`만 새로 복사하면 된다.

## 새로 보이는 것
| 분야 | 내용 |
|---|---|
| 변형 | `transform`(rotate, scale, skew, matrix, 여러 개), `rotate/scale/translate` |
| 움직임 | `@keyframes`/`animation`, `transition`(opacity, transform, color, background-color), 초당 최대 25장 |
| 효과 | `filter`(blur, brightness, drop-shadow 등), `backdrop-filter`, `clip-path`, `mix-blend-mode`, 그룹 단위 `opacity` |
| 배경 | 원형·원뿔·반복 그라데이션, 위치·크기·반복, 글자 모양 배경(`background-clip:text`) |
| 테두리 | 번지는 그림자(여러 개, inset), 모서리별 둥글기, `double`, `outline`, 둥근 상자 밖으로 넘친 내용 자르기 |
| 글자·배치 | `text-shadow`, `-webkit-line-clamp`, 다단(`columns`), 카운터, `fit-content`, `:has()`, 색 이름 148개 |
| 그림 | SVG 새로 작성(곡선·점선·그라데이션·글자·use·style), 투명 PNG/GIF, `data:` SVG |
| 끼운 페이지 | `<iframe>`(src, srcdoc)을 페이지 안에 그리고 스크롤. 링크는 그 페이지로 이동 |
| 컨트롤 | 진행 막대, meter, range, color, `<dialog>`(뒤 어둡게), `popover` |

## 캔버스
새 렌더러로 교체. 부드러운 가장자리, 원형 그라데이션, 패턴, `drawImage`, `clip`, 점선, 그림자, 합성 모드, 회전한 글자, `Path2D`, `ellipse/arcTo/roundRect`, `toDataURL/toBlob`, `OffscreenCanvas`, `createImageBitmap`.

## 스크립트 (`js_dom2.js`)
- 사용자 정의 요소, Shadow DOM(slot, 범위가 정해진 스타일), `adoptedStyleSheets`
- `Intl`과 `toLocaleString`(한국어 날짜·통화·"어제"·"123만")
- Blob, File, FileReader, `blob:` 주소, 스트림, `crypto.subtle`(SHA-1/256/384/512, HMAC)
- Range, Selection, `elementFromPoint`, 입력 칸 선택 범위, 입력 값 검사, 복사 버튼(최근에 누르거나 친 뒤에만 허용)
- `element.animate`, `transitionend`, `animationend`, Worker, MessageChannel, BroadcastChannel, `structuredClone`
- 그림의 `load`/`error`가 실제로 받은 뒤에 온다(이전에는 바로 왔음). `btoa/atob`의 한글 이상 바이트 오류 수정.

## 근사하게 동작하는 것
- Worker는 같은 스레드에서 차례로 돈다. 오래 도는 Worker는 화면을 멈칫하게 할 수 있다.
- Shadow DOM: 페이지 전체 스타일이 안쪽에도 적용될 수 있다.
- iframe 안의 스크립트는 실행하지 않는다. 안쪽 입력 칸을 누르면 그 페이지를 따로 연다.
- 회전·확대된 상자는 원래 위치를 기준으로 눌림을 판정한다(이동은 정확).
- `transition` 중 크기·위치 값은 즉시 바뀌고 끝 이벤트만 시간에 맞춰 온다.

## 아직 없는 것
WebSocket·EventSource 실시간 연결(연결 실패로 알림), IndexedDB, Service Worker, WebGL, WebRTC, WebAssembly, XPath, 가변 웹폰트.
