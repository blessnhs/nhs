using System;

namespace CCA
{
    public enum LegalDocumentKind
    {
        PrivacyPolicy,
        TermsOfService,
    }

    public static class LegalPolicy
    {
        // Google Play Console 제출 시 실제 호스팅 주소(GitHub Pages / 자체 도메인 HTTPS)로 맞춰 주세요.
        // HUB/docs/privacy.html, terms.html, account-deletion.html 파일을 그대로 업로드하면 됩니다.
        public const string PrivacyPolicyUrl = "https://blessnhs.iptime.org/cca/privacy.html";
        public const string TermsOfServiceUrl = "https://blessnhs.iptime.org/cca/terms.html";
        public const string AccountDeletionUrl = "https://blessnhs.iptime.org/cca/account-deletion.html";
        public const string SupportEmail = "blessnhs2@gmail.com";
        public const string EffectiveDate = "2026-12-07";

        public static string GetTitle(LegalDocumentKind kind) => kind switch
        {
            LegalDocumentKind.PrivacyPolicy => "개인정보처리방침",
            LegalDocumentKind.TermsOfService => "서비스 이용약관",
            _ => "약관 안내"
        };

        public static string GetUrl(LegalDocumentKind kind) => kind switch
        {
            LegalDocumentKind.PrivacyPolicy => PrivacyPolicyUrl,
            LegalDocumentKind.TermsOfService => TermsOfServiceUrl,
            _ => PrivacyPolicyUrl
        };

        public static string GetContent(LegalDocumentKind kind) => kind switch
        {
            LegalDocumentKind.PrivacyPolicy => PrivacyPolicyText,
            LegalDocumentKind.TermsOfService => TermsOfServiceText,
            _ => PrivacyPolicyText
        };

        public const string PrivacyPolicyText =
@"CCA(이하 ""서비스"")는 이용자의 개인정보를 중요하게 생각하며, 「개인정보 보호법」 및 Google Play 개인정보 보호 정책을 준수합니다.

시행일: 2026-12-07

1. 수집하는 개인정보 항목 및 수집 방법
- Google 로그인 정보: Google 고유 식별자(sub), 이메일 주소, 표시 이름, 프로필 이미지 URL
- 기기 및 앱 정보: Android 기기 식별자(Android ID), 기기 모델명, 앱 버전, 푸시 알림 토큰(FCM)
- 결제/구독 정보: Google Play 구독 상품 ID, 구매 토큰(purchaseToken), 주문 번호, 구독 상태 및 만료 시각 (카드 번호 등 결제 수단 정보는 Google Play에서 처리하며 서버에 저장하지 않습니다.)
- 오류 진단 정보: 앱 오류 발생 시 기기 모델, OS 버전, 오류 메시지(서비스 안정화 목적)

2. 카메라 영상 및 음성 데이터 처리 원칙
- 카메라 영상(H.264) 및 음성(AAC/양방향 말하기 PCM)은 이용자 본인의 기기 간 실시간 전송(직접 TCP, P2P UDP, 중계 서버)을 위해서만 처리됩니다.
- 서비스 서버는 실시간 영상·음성을 녹화하거나 영구 저장하지 않습니다.
- 사용자가 직접 ""저장 시작"" 기능을 사용해 녹화한 영상은 사용자 기기 내부 저장소(갤러리/Movies)에만 저장됩니다.

3. 개인정보의 이용 목적
- 동일 Google 계정으로 연결된 카메라 기기 등록·관리 및 실시간 영상/음성 연결
- 자동 재접속 세션 유지 및 움직임·소리 감지 알림 발송
- Google Play 프리미엄 구독 자격 확인, 갱신·환불 반영 및 부정 이용 방지
- 고객 문의 응대 및 장애/오류 원인 분석

4. 개인정보의 보유 및 파기
- 이용자가 앱 내 [계정 및 설정 > 계정 삭제(탈퇴)]를 실행하면 서버에 저장된 계정 정보, 등록된 카메라 목록, 자동 로그인 세션, 푸시 토큰, 구독 연동 기록, 문의/오류 기록을 즉시 영구 삭제합니다.
- 단, 관계 법령에 따라 보존이 필요한 정보는 법정 보관 기간 동안만 분리 보관 후 지체 없이 파기합니다.

5. 제3자 제공 및 처리 위탁
- 서비스는 이용자의 동의 없이 개인정보를 외부에 판매하거나 제공하지 않습니다.
- 로그인 인증(Google OAuth), 결제 처리(Google Play Billing), 알림 전송(Firebase Cloud Messaging)은 Google LLC의 공식 서비스를 통해 처리됩니다.

6. 이용자의 권리 및 계정 삭제 방법
- 앱 내 삭제: CCA 앱 실행 > 설정(계정 및 설정) > [계정 삭제 (탈퇴)] 버튼으로 언제든 즉시 삭제할 수 있습니다.
- 웹/이메일 요청: 앱에 접속할 수 없는 경우 아래 문의처 이메일로 계정 삭제를 요청하면 본인 확인 후 지체 없이 삭제합니다.
- 유료 정기 구독은 계정 삭제와 별도로 Google Play 스토어 > 결제 및 정기 결제 메뉴에서 해지하셔야 추가 청구가 중단됩니다.

7. 개인정보 보호 책임자 및 문의처
- 운영자: CCA 서비스 운영팀
- 이메일: blessnhs2@gmail.com";

        public const string TermsOfServiceText =
@"CCA 서비스 이용약관

시행일: 2026-12-07

제1조 (목적)
본 약관은 CCA(이하 ""서비스"")가 제공하는 스마트폰 CCTV 영상·음성 스트리밍, 감지 알림 및 부가 서비스의 이용 조건과 절차, 이용자와 운영자의 권리·의무를 규정합니다.

제2조 (계정 및 이용 자격)
1. 이용자는 본인의 Google 계정을 통해 서비스에 로그인할 수 있습니다.
2. 이용자는 타인의 계정을 무단으로 사용하거나 타인의 사생활을 침해하는 목적으로 카메라를 설치·촬영해서는 안 됩니다.

제3조 (서비스 내용 및 요금제)
1. 무료(Free) 플랜: 카메라 최대 1대 등록, 1회 최대 30분 송출, SD(640×480) 화질 실시간 시청을 제공합니다.
2. 프리미엄(Premium) 구독: 카메라 최대 5대 등록, 송출 시간 무제한, HD(1280×720) 화질, 양방향 음성(말하기), 움직임·소리 감지 알림을 제공합니다.
3. 유료 구독은 Google Play 정기 결제를 통해 청구되며, 만료 24시간 전까지 Google Play 스토어에서 해지하지 않으면 자동 갱신됩니다.
4. 청약 철회 및 환불은 Google Play 스토어 환불 정책 및 관련 법령을 따릅니다.

제4조 (이용자의 의무 및 금지 행위)
1. 이용자는 관련 법령(개인정보 보호법, 통신비밀보호법 등)을 준수하여 합법적인 공간과 범위 내에서만 카메라를 설치·운영해야 합니다.
2. 불법 촬영, 타인 감시, 서버에 과도한 부하를 유발하는 비정상 접근, 결제 영수증 위·변조 행위는 엄격히 금지되며 적발 시 사전 통보 없이 이용이 제한될 수 있습니다.

제5조 (서비스의 변경 및 면책)
1. 네트워크 환경(통신사 NAT, 방화벽, Wi-Fi 불안정 등), 단말기 배터리 방전·발열 또는 OS 정책에 따라 영상 연결이 지연되거나 중단될 수 있습니다.
2. 본 서비스는 보조 모니터링 도구이며, 방범·화재·응급 상황 등 생명·재산 보호를 위한 전문 보안 경비 시스템을 대체하지 않습니다.

제6조 (계정 탈퇴 및 데이터 삭제)
1. 이용자는 언제든지 앱 내 [계정 및 설정 > 계정 삭제 (탈퇴)]를 통해 계약을 해지하고 서버에 저장된 모든 개인 데이터를 삭제할 수 있습니다.
2. 계정 삭제 시 Google Play 정기 구독은 자동으로 취소되지 않으므로, 유료 구독 중인 경우 Google Play 스토어에서 별도로 구독을 해지해야 합니다.

제7조 (문의처)
서비스 이용 및 약관 관련 문의: blessnhs2@gmail.com";
    }
}
