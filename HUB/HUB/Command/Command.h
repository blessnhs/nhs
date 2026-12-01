#pragma once
#include "GSCommand.h"

/**
 * @brief HUB 서버 콘솔에서 입력된 운영자 명령을 파싱하고 실행하는 명령 처리 클래스입니다.
 */
class HubCommand : public GSCommand
{
public:
	/**
	 * @brief 기본 콘솔 명령 맵을 등록하며 HubCommand 인스턴스를 생성합니다.
	 */
	HubCommand(void) { Initialize() ; }

	/**
	 * @brief HubCommand 인스턴스를 소멸합니다.
	 */
	~HubCommand(void) {}

	/**
	 * @brief 콘솔 명령 키("l", "r", "c")와 각 정적 처리 함수를 명령 맵에 등록합니다.
	 */
	void Initialize();

	/**
	 * @brief 입력 문자열에서 ':' 구분자로 명령어를 추출해 일치하는 명령 핸들러를 실행합니다.
	 *
	 * @param _str 콘솔에서 입력받은 전체 명령 문자열(예: "l:", "r:", "c:").
	 * @note ':' 문자가 포함되지 않은 입력은 "Not Found Command"를 출력하고 무시합니다.
	 */
	void Execute(std::string _str);


	/**
	 * @brief 현재 활성 소켓 수, 접속 플레이어 수 및 디버그 카운트를 콘솔에 출력합니다.
	 */
	static VOID UserList(std::string);

	/**
	 * @brief PLAYERMGR.CheckUserList()를 호출해 타임아웃 및 고아 플레이어 점검을 즉시 실행합니다.
	 */
	static VOID CheckUserList(std::string);

	/**
	 * @brief ROOMMGR.Print()를 호출해 현재 생성된 모든 방의 정보를 콘솔에 출력합니다.
	 */
	static VOID RoomList(std::string);

	/**
	 * @brief 채널 목록을 출력하기 위한 콘솔 명령 핸들러입니다.
	 *
	 * @note 현재 구현은 비어 있습니다.
	 */
	static VOID ChannelList(std::string);

};
	