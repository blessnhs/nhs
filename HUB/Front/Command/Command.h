#pragma once
#include "GSCommand.h"

/**
 * @brief Front 서버의 콘솔 입력 명령어를 등록하고 실행하는 명령어 처리기 클래스입니다.
 */
class FrontCommand : public GSCommand
{
public:
	/**
	 * @brief FrontCommand 인스턴스를 생성하고 기본 명령어 테이블을 초기화합니다.
	 */
	FrontCommand(void) { Initialize() ; }

	/**
	 * @brief FrontCommand 인스턴스를 소멸합니다.
	 */
	~FrontCommand(void) {}

	/**
	 * @brief 콘솔 명령어 키("l", "r", "c", "alloc")와 정적 핸들러 함수를 매핑하여 등록합니다.
	 */
	void Initialize();

	/**
	 * @brief 입력 문자열에서 명령어를 파싱하여 등록된 핸들러를 호출합니다.
	 *
	 * @param _str "명령어:인자" 형식의 콘솔 입력 문자열.
	 * @note ':' 구분자가 없으면 "Not Found Command"를 출력하고 반환합니다.
	 */
	void Execute(std::string _str);


	/**
	 * @brief 현재 활성 소켓 수와 디버그 카운트를 콘솔에 출력합니다.
	 *
	 * @note 명령어 키 "l"에 매핑되며 전달된 인자 문자열은 사용하지 않습니다.
	 */
	static VOID UserList(std::string);

	/**
	 * @brief 사용자 목록 점검 명령어 핸들러입니다.
	 *
	 * @note 명령어 키 "c"에 매핑되어 있으며 현재는 빈 구현입니다.
	 */
	static VOID CheckUserList(std::string);

	/**
	 * @brief 방 목록 출력 명령어 핸들러입니다.
	 *
	 * @note 명령어 키 "r"에 매핑되어 있으며 현재는 빈 구현입니다.
	 */
	static VOID RoomList(std::string);

	/**
	 * @brief 채널 목록 출력 명령어 핸들러입니다.
	 *
	 * @note 현재 Initialize()에 등록되어 있지 않으며 빈 구현입니다.
	 */
	static VOID ChannelList(std::string);

	/**
	 * @brief 클라이언트 세션 풀에 100개의 클라이언트 객체를 추가로 할당합니다.
	 *
	 * @note 명령어 키 "alloc"에 매핑되며 SERVER.GetClientMgr().NewClient(100)을 호출합니다.
	 */
	static VOID Alloc(std::string);

};
	