# QEMU에서 인터넷이 안 될 때

## 질문
QEMU로 실행하면 인터넷이 안 된다.

## 확인한 것 (2026-12-28)
`make run`과 같은 QEMU 설정(랜카드 pcnet, IPv4/IPv6, 메모리 512MB)을 인터넷이 없는 시험 환경에서 흉내 서버로 시험했다. 주소 받기(DHCP), 이름 찾기(DNS), 웹 페이지와 그림 받기, HTTPS 연결이 모두 됐다. CPU 4개로도 됐다.

- **작업 표시줄이 잘못 표시하던 것은 고쳤다.** `make run`의 랜카드가 정상이어도 `NET: Wi-Fi Ready`로 나왔다. 이제 받은 IP 주소가 나온다. QEMU에서는 `NET: 10.0.2.15`가 정상이다.
- 사용자 PC에서 안 되는 원인은 아직 모른다. WSL의 가상화 가속(KVM)을 켠 상태는 시험하지 못했다.

## 어디가 막혔는지 확인

QEMU 안의 인터넷은 WSL의 인터넷과 DNS를 그대로 쓴다. WSL이 안 되면 QEMU도 안 된다.

### 1. WSL에서 이름 찾기

```powershell
wsl.exe -u root --exec getent hosts www.naver.com
```

### 2. WSL에서 접속

```powershell
wsl.exe -u root --exec python3 -c "import urllib.request as u; print(u.urlopen('https://www.naver.com', timeout=10).status)"
```

1번에 주소가, 2번에 `200`이 나오면 WSL은 정상이다. 아니면 아래를 실행하고 QEMU를 다시 켠다. 실행 중인 WSL 프로그램과 QEMU가 모두 꺼진다.

```powershell
wsl --shutdown
```

그래도 안 되면 VPN이나 보안 프로그램을 끄고 다시 해 본다.

### 3. JG OS 콘솔에서

`ifconfig`, `ping 10.0.2.2`, `ping www.naver.com`을 차례로 입력한다.

| 결과 | 뜻 |
|---|---|
| `ifconfig`에 `10.0.2.15`가 없다 | JG OS의 랜카드 또는 주소 받기 문제 |
| `ping 10.0.2.2`에 응답이 없다 | JG OS와 QEMU 사이의 문제 |
| `ping www.naver.com`이 `unknown host`라고 나온다 | 이름 찾기 문제. 1번이 정상인데도 이러면 JG OS 문제 |
| `PING www.naver.com (숫자 주소)`까지 나온다 | 이름 찾기는 정상. QEMU에서는 바깥으로 가는 ping의 응답이 없을 수 있으므로 웹 브라우저로 확인한다 |
