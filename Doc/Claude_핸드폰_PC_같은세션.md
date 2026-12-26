# 핸드폰과 PC에서 같은 Claude Code 세션 쓰기 (2026-12-26)

- 클라우드 세션: 같은 계정으로 PC의 claude.ai/code 또는 데스크탑 앱에서 같은 세션을 열면 대화가 그대로 이어진다.
- PC에서 실행 중인 로컬 세션: 클라우드 세션과 대화가 합쳐지지 않는다. 핸드폰에서 이어 쓰려면 Remote Control을 켠다.
  - 데스크탑 앱: 설정 → Claude Code → Remote Control
  - 터미널: 작업 폴더에서 `claude remote-control` 실행. 그러면 핸드폰의 Claude Code 앱에 나타난다.
- 두 세션을 동시에 쓰면 파일은 GitHub `main`으로 맞춘다. 작업 전에 pull, 끝나면 push.
