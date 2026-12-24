#pragma once

#include <unordered_map>
#include <vector>
#include "SRWLock.h"
#include "./Room.h"
#pragma warning(push)
#pragma warning(disable: 4251 4244 4267)
#include "GS.CLI.pb.h"
#include "Structure.pb.h"
#pragma warning(pop)

/**
 * @brief 서버에 생성된 모든 Room 객체를 SRWLock으로 보호되는 맵으로 관리하는 템플릿 컨테이너 클래스입니다.
 */
template<template<class T> class CreationPolicy>
class RoomContainer  : public CreationPolicy<ROOM>
{
public:
	/**
	 * @brief RoomContainer 인스턴스를 생성합니다.
	 */
	RoomContainer(void) {}

	/**
	 * @brief RoomContainer 인스턴스를 소멸합니다.
	 */
	~RoomContainer(void) {}

	/**
	 * @brief 원자 카운터로 새 고유 방 ID를 부여한 Room 객체를 생성합니다.
	 *
	 * @return 새로 생성된 ROOM_PTR.
	 */
	ROOM_PTR Create();

	/**
	 * @brief 지정한 방 ID와 이름으로 Room 객체를 생성합니다.
	 *
	 * @param room_id 부여할 방 고유 ID.
	 * @param name 설정할 방 이름.
	 * @return 새로 생성된 ROOM_PTR.
	 */
	ROOM_PTR Create(int room_id, string name);

	/**
	 * @brief 생성된 방을 m_RoomMap에 등록합니다.
	 *
	 * @param pObj 등록할 방 스마트 포인터 참조.
	 * @param player 방 등록을 요청한 플레이어 스마트 포인터.
	 * @return 새 키로 삽입되면 true, 동일 방 ID가 이미 존재하면 false를 반환합니다.
	 */
	bool Add(ROOM_PTR &pObj, PLAYER_PTR player);

	/**
	 * @brief m_RoomMap에서 지정한 방을 제거합니다.
	 *
	 * @param pObj 제거할 방 스마트 포인터 참조.
	 * @param player 방 제거를 요청한 플레이어 스마트 포인터.
	 * @return 제거에 성공하면 true, 맵에 존재하지 않으면 false를 반환합니다.
	 */
	bool Del(ROOM_PTR &pObj, PLAYER_PTR player);

	/**
	 * @brief 플레이어 컨텍스트 없이 방을 m_RoomMap에 등록합니다.
	 *
	 * @param pObj 등록할 방 스마트 포인터 참조.
	 * @return 새 키로 삽입되면 true, 동일 방 ID가 이미 존재하면 false를 반환합니다.
	 */
	bool Add2(ROOM_PTR& pObj);

	/**
	 * @brief 플레이어 컨텍스트 없이 m_RoomMap에서 방을 제거합니다.
	 *
	 * @param pObj 제거할 방 스마트 포인터 참조.
	 * @return 제거에 성공하면 true, 맵에 존재하지 않으면 false를 반환합니다.
	 */
	bool Del2(ROOM_PTR& pObj);


	/**
	 * @brief 방 ID로 m_RoomMap에서 방을 검색합니다.
	 *
	 * @param Id 검색할 방 ID.
	 * @return 일치하는 ROOM_PTR. 존재하지 않으면 빈 ROOM_PTR를 반환합니다.
	 */
	ROOM_PTR Search(INT64 Id);

	/**
	 * @brief 지정한 게임 타입에 해당하면서 최대 인원 미만인 방을 검색합니다.
	 *
	 * @param Type 검색할 게임 타입 코드.
	 * @return 입장 가능한 첫 번째 ROOM_PTR. 조건에 맞는 방이 없으면 빈 ROOM_PTR를 반환합니다.
	 */
	ROOM_PTR SearchByGameType(WORD Type);

	/**
	 * @brief 현재 활성 방 목록을 Protobuf 반복 필드에 채웁니다.
	 *
	 * @param List 방 정보를 추가할 Protobuf RepeatedPtrField 포인터.
	 * @note 현재 구현에서는 최대 11개의 방 정보까지 추가합니다.
	 */
	VOID GetRoomList(google::protobuf::RepeatedPtrField<RoomInfo2> *List);

	/**
	 * @brief 현재 m_RoomMap에 등록된 총 방 개수를 반환합니다.
	 *
	 * @return 등록된 방 개수.
	 */
	int Count();

	/**
	 * @brief 현재 m_RoomMap의 스레드 안전한 복사본을 반환합니다.
	 *
	 * @return 방 ID와 ROOM_PTR 매핑 복사본.
	 */
	std::unordered_map<DWORD, ROOM_PTR> GetRoomMap();

	/**
	 * @brief 플레이어를 지정한 방에서 퇴장시키고 방 참여자들에게 LEAVE_ROOM_RES를 브로드캐스트합니다.
	 *
	 * @param player 퇴장시킬 플레이어 스마트 포인터.
	 * @param room_number 퇴장할 방 번호.
	 * @param isdelete 퇴장 후 남은 인원이 0명일 때 방을 컨테이너에서 삭제할지 여부 (기본값: false).
	 */
	void LeaveRoomPlayer(PLAYER_PTR player,int room_number,bool isdelete = false);

	/**
	 * @brief DB 워커에 비동기 작업을 등록하여 MongoDB에 저장된 방 목록과 최근 채팅 메시지를 메모리에 복원합니다.
	 */
	void CreateDBRoomList()
	{
		Hub::PostDB(MSG_TYPE_DB_1, [this](MongoDB& db)
		{
			printf("LoadRoom Begin\n");
			auto rooms = db.LoadRooms(1000);
			for (const auto& room : rooms)
			{
				const auto room_id = std::get<0>(room);
				const auto& name = std::get<1>(room);

				auto roomPtr = Create(room_id, name);
				Add2(roomPtr);

				auto chatlist = db.LoadRoomMessage(room_id, 100);
				for (const auto& chat : chatlist)
				{
					RoomMessage msg;
					const auto& storedMessage = chat.text;
					const std::string imagePrefix = "\x01room-jpeg:";
					if (storedMessage.compare(0, imagePrefix.size(), imagePrefix) == 0)
					{
						msg.set_var_message("[\xEC\x82\xAC\xEC\xA7\x84]");
						msg.set_image_jpeg_base64(storedMessage.substr(imagePrefix.size()));
					}
					else
						msg.set_var_message(storedMessage);
					msg.set_var_name(chat.name);
					msg.set_var_time(chat.time);
					for (const auto& photo : chat.photos)
						msg.add_photos_jpeg(photo);
					if (!chat.videoId.empty())
						msg.set_video_id(chat.videoId);
					roomPtr->AddRoomMessage(msg);
				}
			}
			printf("LoadRoom End\n");
		});
	}

	/**
	 * @brief 현재 등록된 모든 방의 ID, 이름 및 참여 인원 수를 콘솔에 출력합니다.
	 */
	void Print();

#pragma region OMOK_FEATURE
	void AddMatchMap(PLAYER_PTR player, GameType gameType = GameType::GameOmok);
	bool IsExistMatchMap(PLAYER_PTR player, GameType gameType = GameType::GameOmok);
	void DelMatchMap(PLAYER_PTR player);
	PLAYER_PTR PopMatchOpponent(PLAYER_PTR requester, GameType gameType = GameType::GameOmok);
	BOOL CreateMatchRoom(PLAYER_PTR target1, PLAYER_PTR target2, GameType gameType = GameType::GameOmok);
#pragma endregion OMOK_FEATURE


protected:

	SRWLock														m_RoomMapLock;
	std::unordered_map<DWORD, ROOM_PTR>							m_RoomMap;

#pragma region OMOK_FEATURE
	SRWLock														m_MatchMapLock;
	std::unordered_map<INT64, PLAYER_PTR>						m_MatchMap;
	std::unordered_map<INT64, PLAYER_PTR>						m_BadukMatchMap;
#pragma endregion OMOK_FEATURE
};

//채널 도입으로 전역 룸 객체는 주석
/**
 * @brief 전역 RoomContainer 싱글톤 인스턴스 참조를 반환합니다.
 *
 * @return RoomContainer<GSCreator> 전역 인스턴스 참조.
 */
extern RoomContainer<GSCreator> &GetRoomContainer();
#define ROOMMGR GetRoomContainer()

#include "RoomContainer.hpp"

