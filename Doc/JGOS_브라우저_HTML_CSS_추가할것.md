# JG OS 브라우저: HTML, CSS에서 더 추가할 것

## 질문
HTML과 CSS에 더 추가해야 할 것이 있는가?

## 확인 방법
기능 107개를 작은 칸 하나씩으로 만들어 Chromium과 JG OS 화면 엔진으로 그려 비교했다(2026-12-26). 46개는 거의 같고(평균 차이 2 미만), 61개는 차이가 보인다. 61개에는 입력 칸 모양처럼 사소한 차이도 들어 있다. 엔진만 PC용으로 빌드해 시험했으므로 JG OS 안에서 확인한 값은 아니다.

## 2026-12-28에 추가한 것
| 분야 | 내용 |
|---|---|
| 격자(`grid`) | `grid-template`/`grid` 단축형, 자동 행/열, `dense`, 이름 있는 줄, `subgrid`, `inline-grid`, `auto-fit/fill` |
| 규칙 | `@container`(상자 너비, 이름, `style()`)와 `cqw` 등 단위, `@import`(여러 단계, `layer`, 조건), `@property`, `@scope`(`to` 포함) |
| 배경 | 여러 장, 위치/크기/반복(`round`, `space`), `origin`, `clip`, `background-blend-mode`, `mask-image`, `border-image`, `image-set` |
| 그라데이션 | px 간격, 구석 방향, 반복, 원형 위치와 크기, `in oklab`, 중간점 |
| 모서리와 테두리 | 가로/세로가 다른 둥글기, `margin-inline`/`border-inline` 등 방향 속성, 점선 간격, `inset/outset/groove/ridge` |
| 글 | 밑줄 모양/색/두께/간격, `text-align-last`, `&shy;`, `text-wrap: balance`, `tab-size`, `::first-letter`, `direction: rtl`의 정렬, `monospace`의 글자 크기 규칙 |
| 목록 | 가나다, 로마 숫자, 알파벳, 그리스 문자, 한자, 문자열 표시, `::marker`, `counters()`, `reversed`, `<q>` 따옴표 |
| 단 나누기 | 높이 맞춤, `column-rule` |
| 계산 | `sin()`~`atan2()`, `sqrt`, `pow`, `round`, `mod`, `hypot` 등, 단위 `lh`, `svw`, `vi` 등, `%`가 섞인 `min/max/clamp`, `hsl/rgb/oklch(from ...)` |
| 요소 | `<details>` 삼각형과 닫힘, `<fieldset>` 제목, `<caption>`과 `caption-side`, `table-layout: fixed`, `<dialog>`, `<select size>`, 파일 선택 칸, 진행 막대, 슬라이더, `<object>` 대체 내용, 비활성 상태 모양 |
| 그 밖 | `zoom`, `accent-color`, `appearance: none`, `object-position`, `image-rendering: pixelated`, `:in-range` |

확인: 아래 시험 칸을 Chromium과 비교해 평균 차이가 2 미만인 칸의 수.

| 시험판 | 이전 | 지금 |
|---|---|---|
| 처음 만든 107칸 | 46 | 83 |
| 새로 만든 격자/배경/계산 등 92칸 | 재지 않음 | 87 |
| 새로 만든 컨트롤/글꼴 등 36칸 | 재지 않음 | 15 (남은 것은 주로 칸 너비와 1px 위치 차이) |

망가진 CSS를 무작위로 넣은 75장에서 메모리 오류나 멈춤이 없었다. 네이버 로그인과 우리 브라우저의 유튜브 화면은 이전과 같았다. QEMU의 JG OS 안에서도 `@import`, `@container`, 목록, 컨트롤, 클릭과 입력을 확인했다. 실제 PC는 미확인.

## 아직 안 되는 것
- 3D 변형(원근), `::first-line`, `font-variant: small-caps`, `-webkit-text-stroke`의 세부, 사전이 필요한 `hyphens: auto`
- `column-span`, 둥근 모양을 따라 흐르는 글(`shape-outside`), `anchor-position`
- 날짜/시간 선택 칸, `<audio>` 조작 막대
- `<ruby>`(한자 위 독음), 강조점, `<math>`의 세부
- 오른쪽에서 왼쪽으로 쓰는 글의 글자 순서(아랍어 등), 세로쓰기

## 잘 되는 것
`flex`, 기본 `grid`, `calc/min/max/clamp`, 변수, CSS 중첩, `@layer`, `@supports`, `:is/:where/:not/:has`, `oklch`와 `color-mix`, `light-dark()`, 원형/원뿔 그라데이션, `filter`, `clip-path`, `mix-blend-mode`, 2D 변형, `line-clamp`, `display: contents`, `offset-path`, SVG 등.

## 따로 확인이 필요한 것
`<img src="*.svg">`와 `<iframe>`은 비교 도구가 불러오지 않아 이 시험으로는 판단할 수 없다.
