# JG OS 브라우저: HTML, CSS에서 더 추가할 것

## 질문
HTML과 CSS에 더 추가해야 할 것이 있는가?

## 확인 방법
기능 107개를 작은 칸 하나씩으로 만들어 Chromium과 JG OS 화면 엔진으로 그려 비교했다(2026-12-26). 46개는 거의 같고(평균 차이 2 미만), 61개는 차이가 보인다. 61개에는 입력 칸 모양처럼 사소한 차이도 들어 있다. 엔진만 PC용으로 빌드해 시험했으므로 JG OS 안에서 확인한 값은 아니다.

## 1순위: 실제 사이트의 배치가 깨질 수 있는 것
| 기능 | 지금 |
|---|---|
| `grid-template`(영역 이름과 함께), `grid-auto-rows` | 무시됨. 빈 칸은 높이가 0이 되어 사라짐. `grid-template-areas`를 따로 쓰면 됨 |
| `grid-auto-flow: dense`, `subgrid` | 안 됨 |
| `@container` | 상자가 아니라 창 너비로 판단 |
| `@import`, `@property`, `@scope` | 안 됨 |
| `<details>` | 글자만 바로 넣은 내용이 닫혀 있어도 보임. 삼각형 표시 없음 |
| `background` 여러 장 | 한 장만 그림. 위치도 틀림 |
| `background-clip`/`origin: content-box`, `object-position: left` | 안 됨 |
| `table-layout: fixed`, `caption-side` | 안 됨. caption이 있는 표에서 칸이 세로로 쌓임 |
| 반복 그라데이션의 px 간격 | 간격과 색 경계가 틀림 |
| `margin-inline`, `border-inline-start` | 여백은 됨, 테두리는 안 나옴 |

## 2순위: 모양이 달라 보이는 것
- `mask-image`, `border-image`, `background-blend-mode`, 3D 변형(원근)
- `::first-letter`, `::first-line`, `font-variant: small-caps`, `-webkit-text-stroke`
- 밑줄 모양(물결, 점선)과 간격, `text-wrap: balance`, `&shy;`와 `hyphens`, `text-align-last`
- 모서리 둥글기의 가로/세로 다른 값, `accent-color`, `image-rendering: pixelated`, `zoom`
- `column-rule`, `column-span`
- 단위 `lh`, 삼각 함수(`sin()` 등), `hsl(from ...)`
- `:nth-child(2 of .x)`, `:in-range`, 속성 선택자의 `i`

## 3순위: HTML 요소
- `<select size>`(펼친 목록), 날짜/시간/파일 선택 칸의 모양, `<fieldset>` 제목 위치
- `<audio>` 조작 막대, `<object>` 대체 내용
- `<ruby>`(한자 위 독음), `<math>`, `<bdo>`, 가/나/다 번호 목록, 로마 숫자 카운터

## 4순위: 큰 작업
- 오른쪽에서 왼쪽으로 쓰는 글(아랍어 등), 세로쓰기

## 잘 되는 것
`flex`, 기본 `grid`, `calc/min/max/clamp`, 변수, CSS 중첩, `@layer`, `@supports`, `:is/:where/:not/:has`, `oklch`와 `color-mix`, `light-dark()`, 원형/원뿔 그라데이션, `filter`, `clip-path`, `mix-blend-mode`, 2D 변형, `line-clamp`, `display: contents`, `offset-path`, SVG 등.

## 따로 확인이 필요한 것
`<img src="*.svg">`와 `<iframe>`은 비교 도구가 불러오지 않아 이 시험으로는 판단할 수 없다.
