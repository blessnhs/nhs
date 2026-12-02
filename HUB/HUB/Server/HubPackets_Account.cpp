#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 계정 / 접속 패킷: VERSION, LOGIN, RECONNECT, CLIENT_LOGOUT, VERIFY_PURCHASE
// =====================================================================

using namespace google;

namespace
{
	struct GoogleAuthInfo
	{
		bool valid = false;
		std::string sub;
		std::string email;
		std::string name;
		std::string picture;
		std::string locale;
	};

	GoogleAuthInfo GetGoogleAuth(const std::string& token)
	{
		GoogleAuthInfo info;
		if (token.empty())
			return info;

		try
		{
			web::http::client::http_client client(U("https://oauth2.googleapis.com/"));
			web::http::uri_builder builder(U("/tokeninfo"));
			builder.append_query(U("id_token"), utility::conversions::to_string_t(token));

			auto requestTask = client.request(web::http::methods::GET, builder.to_string());
			requestTask.wait();

			web::http::http_response response = requestTask.get();
			if (response.status_code() == web::http::status_codes::OK)
			{
				auto v = response.extract_json().get();
				auto readField = [&v](const utility::string_t& key, std::string& out)
				{
					if (v.has_field(key) && v[key].is_string())
						out = utility::conversions::to_utf8string(v[key].as_string());
				};

				readField(U("sub"), info.sub);
				readField(U("email"), info.email);
				readField(U("name"), info.name);
				readField(U("picture"), info.picture);
				readField(U("locale"), info.locale);
				info.valid = !info.sub.empty();
			}
		}
		catch (const std::exception&)
		{
			SYSLOG().Write("[HUB/auth] External authentication request failed\n");
		}

		return info;
	}

	int GetGoogleVerifyPurchase(const std::string& token, const std::string& packageId, const std::string& purchaseName)
	{
		try
		{
			web::http::client::http_client client(U("http://localhost:8080/"));
			web::http::uri_builder builder(U("/"));
			builder.append_query(U("token"), utility::conversions::to_string_t(token));
			builder.append_query(U("purchase_name"), utility::conversions::to_string_t(purchaseName));
			builder.append_query(U("package_name"), utility::conversions::to_string_t(packageId));

			auto requestTask = client.request(web::http::methods::GET, builder.to_string());
			requestTask.wait();

			web::http::http_response response = requestTask.get();
			if (response.status_code() == web::http::status_codes::OK)
			{
				auto v = response.extract_json().get();
				if (v.has_field(U("code")) && v[U("code")].is_string() && v[U("code")].as_string() == U("ERR_BAD_REQUEST"))
					return 0;

				if (v.has_field(U("orderId")) && v[U("orderId")].is_string())
				{
					std::string orderId = utility::conversions::to_utf8string(v[U("orderId")].as_string());
					printf("google verify purchase success %s\n", orderId.c_str());
					return 1;
				}
			}
			return 0;
		}
		catch (const std::exception&)
		{
			SYSLOG().Write("[HUB/purchase] External verification request failed\n");
			return -1;
		}
	}
}

// 버전 조회
HUB_PACKET_NOLOGIN(VERSION_REQ)
{
	VERSION_RES res;
	res.set_var_code(Success);
	res.set_var_version(INI.Version);
	std::string payload;
	const bool serialized = res.SerializeToString(&payload);
	const BOOL connected = Client->GetConnected();
	const BOOL submitted = serialized && connected && Client->GetTCPSocket()->WritePacket(
		res.id(), 0, reinterpret_cast<const BYTE*>(payload.c_str()), static_cast<DWORD>(payload.size()), frontSid);
	SYSLOG().Write("[VERSION/HUB] reply sid=%lu link=%lu connected=%d serialized=%d submitted=%d\n",
		frontSid, Client->GetId(), connected, serialized, submitted);
}

// 로그인: 대기 등록 → Google OAuth 검증(HTTP 워커) → DB 로그인(DB 워커)
// 동일 machineId 의 기존 세션이 있으면 정리 후 CLIENT_KICK
HUB_PACKET_NOLOGIN(LOGIN_REQ)
{
	if (req.var_token().empty())
		return;

	const int dbQueueType = Client->GetMyDBTP();
	const DWORD frontId = Client->GetId();
	const uint64_t loginGen = PLAYERMGR.BeginPendingLogin(frontSid, frontId);
	if (loginGen == 0)
		return;

	const int channel = 1;
	std::string token = req.var_token();
	std::string machineId = req.var_machine_id();
	std::string machineModel = req.var_cam_name();
	std::string ip = req.var_ip();

	Hub::PostHttp([Client, dbQueueType, frontId, frontSid, loginGen, channel,
		token = std::move(token),
		machineId = std::move(machineId),
		machineModel = std::move(machineModel),
		ip = std::move(ip)]() mutable
	{
		if (Client == NULL || Client->GetConnected() == false || !PLAYERMGR.IsPendingLoginActive(frontSid, loginGen))
		{
			PLAYERMGR.CancelPendingLogin(frontSid, loginGen);
			return;
		}

		GoogleAuthInfo auth = GetGoogleAuth(token);
		if (!PLAYERMGR.IsPendingLoginActive(frontSid, loginGen))
			return;

		if (!auth.valid)
		{
			PLAYERMGR.CancelPendingLogin(frontSid, loginGen);

			LOGIN_RES res;
			res.set_var_code(DataBaseError);
			REPLY(res);

			CLIENT_KICK kick;
			REPLY(kick);
			return;
		}

		Hub::PostDB(dbQueueType, [Client, dbQueueType, frontId, frontSid, loginGen, channel,
			token = std::move(token),
			machineId = std::move(machineId),
			machineModel = std::move(machineModel),
			ip = std::move(ip),
			auth = std::move(auth)](MongoDB& db)
		{
			LOGIN_RES res;
			if (Client == NULL || Client->GetConnected() == false || !PLAYERMGR.IsPendingLoginActive(frontSid, loginGen))
			{
				PLAYERMGR.CancelPendingLogin(frontSid, loginGen);
				return;
			}

			std::string authentickey;
			INT64 index = 0;
			int score = 0, level = 0;

			int nRet = db.ProcedureUserLogin(auth.sub, "", authentickey, score, index, level);
			if (nRet != 0)
			{
				PLAYERMGR.CancelPendingLogin(frontSid, loginGen);

				res.set_var_code(DataBaseError);
				REPLY(res);
				return;
			}

			std::list<std::string> purchaselist = db.GetPurchaseList(index);

			PlayerPtr pNewPlayer = PLAYERMGR.Create();
			pNewPlayer->Initialize();
			pNewPlayer->SetName(auth.name);
			pNewPlayer->SetMachineName(machineModel);
			pNewPlayer->SetMachineId(machineId);
			pNewPlayer->SetFront(frontId);
			pNewPlayer->SetFrontSid(frontSid);
			pNewPlayer->SetDBIndex(static_cast<DWORD>(index));
			pNewPlayer->SetPair(frontId);
			pNewPlayer->m_AliveTime = GetTickCount();
			pNewPlayer->m_Email = auth.email;
			pNewPlayer->m_Token = token;
			pNewPlayer->m_Ip = ip;
			pNewPlayer->m_PurchaseList = std::move(purchaselist);

			// 해당 구글계정으로는 중복접속이 허용되지만 머신아이디가 동일한 것은 안된다 이전 것을 내보낸다.
			PlayerPtr existClient;
			if (!PLAYERMGR.CommitPendingLogin(frontSid, loginGen, pNewPlayer, existClient))
			{
				if (index > 0)
					db.ProcedureUserLogout(index);
				return;
			}

			if (existClient != NULL)
			{
				const DWORD existFrontId = existClient->GetFront();
				const DWORD existFrontSid = existClient->GetFrontSid();
				BLOG("2.Login Fail Exist player %s and session close\n", machineId.c_str());

				PLAYERMGR.CleanupPlayer(existClient, dbQueueType);

				GSCLIENT_PTR pPair = SERVER.GetClient(existFrontId);
				if (pPair != NULL)
				{
					CLIENT_KICK kick;
					SEND_PROTO_BUFFER(kick, pPair, existFrontSid)
				}
			}

			res.set_var_code(Success);
			res.set_var_index(index);
			res.set_var_name(token);
			res.set_var_email(auth.email);
			res.set_var_machineid(machineId);
			res.set_var_machinename(machineModel);
			res.set_var_token(token);
			REPLY(res);

			pNewPlayer->SetChannel(channel);
		});
	});
}

// 로그인2: Google 인증 없이 var_id로 무조건 성공 처리 (2026-12-01)
//  - 흐름: 대기 등록 → DB 워커에서 INDEX 새로 발급 → 플레이어 등록 → LOGIN_RES
//  - DB INDEX는 로그인할 때마다 새로 발급한다 (ACCOUNT 컬렉션 조회/생성 없음).
//    그래서 같은 id로 다시 로그인해도 이전 INDEX와 구매 목록(GetPurchaseList)은 이어지지 않는다.
//  - 동일 machineId 의 기존 세션은 LOGIN_REQ와 똑같이 정리 후 CLIENT_KICK
HUB_PACKET_NOLOGIN(LOGIN_REQ2)
{
	if (req.var_id().empty())
		return;

	const int dbQueueType = Client->GetMyDBTP();
	const DWORD frontId = Client->GetId();
	const uint64_t loginGen = PLAYERMGR.BeginPendingLogin(frontSid, frontId);
	if (loginGen == 0)
		return;

	const int channel = 1;

	Hub::PostDB(dbQueueType, [Client, dbQueueType, frontId, frontSid, loginGen, channel,
		userId = req.var_id(),
		machineId = req.var_machine_id(),
		machineModel = req.var_cam_name(),
		ip = req.var_ip()](MongoDB& db)
	{
		LOGIN_RES res;
		if (Client == NULL || Client->GetConnected() == false || !PLAYERMGR.IsPendingLoginActive(frontSid, loginGen))
		{
			PLAYERMGR.CancelPendingLogin(frontSid, loginGen);
			return;
		}

		// INDEX 새로 발급. 컬렉션이 비어 있으면 첫 호출이 0을 돌려줄 수 있어 한 번 더 받는다.
		INT64 index = db.GetNextIndex();
		if (index == 0)
			index = db.GetNextIndex();

		if (index <= 0)
		{
			PLAYERMGR.CancelPendingLogin(frontSid, loginGen);

			res.set_var_code(DataBaseError);
			REPLY(res);
			return;
		}

		PlayerPtr pNewPlayer = PLAYERMGR.Create();
		pNewPlayer->Initialize();
		pNewPlayer->SetName(userId);
		pNewPlayer->SetMachineName(machineModel);
		pNewPlayer->SetMachineId(machineId);
		pNewPlayer->SetFront(frontId);
		pNewPlayer->SetFrontSid(frontSid);
		pNewPlayer->SetDBIndex(static_cast<DWORD>(index));
		pNewPlayer->SetPair(frontId);
		pNewPlayer->m_AliveTime = GetTickCount();
		pNewPlayer->m_Ip = ip;

		// 머신아이디가 동일한 기존 세션은 내보낸다 (LOGIN_REQ와 동일)
		PlayerPtr existClient;
		if (!PLAYERMGR.CommitPendingLogin(frontSid, loginGen, pNewPlayer, existClient))
			return;

		if (existClient != NULL)
		{
			const DWORD existFrontId = existClient->GetFront();
			const DWORD existFrontSid = existClient->GetFrontSid();
			BLOG("2.Login2 Exist player %s and session close\n", machineId.c_str());

			PLAYERMGR.CleanupPlayer(existClient, dbQueueType);

			GSCLIENT_PTR pPair = SERVER.GetClient(existFrontId);
			if (pPair != NULL)
			{
				CLIENT_KICK kick;
				SEND_PROTO_BUFFER(kick, pPair, existFrontSid)
			}
		}

		res.set_var_code(Success);
		res.set_var_index(index);
		res.set_var_name(userId);
		res.set_var_machineid(machineId);
		res.set_var_machinename(machineModel);
		REPLY(res);

		pNewPlayer->SetChannel(channel);
	});
}

// 재접속: 새 플레이어 등록, 기존 동일 기기 세션 교체/정리
HUB_PACKET_NOLOGIN(RECONNECT_REQ)
{
	if (Client == NULL || Client->GetConnected() == false)
		return;

	const int dbQueueType = Client->GetMyDBTP();
	const DWORD frontId = Client->GetId();
	const INT64 index = req.var_index();
	const std::string& machineId = req.var_machine_id();

	PlayerPtr pNewPlayer = PLAYERMGR.Create();
	pNewPlayer->Initialize();
	pNewPlayer->SetMachineName(req.var_machine_name());
	pNewPlayer->SetMachineId(machineId);
	pNewPlayer->SetFront(frontId);
	pNewPlayer->SetFrontSid(frontSid);
	pNewPlayer->SetDBIndex(static_cast<DWORD>(index));
	pNewPlayer->SetPair(frontId);
	pNewPlayer->m_AliveTime = GetTickCount();
	pNewPlayer->m_Email = req.var_email();
	pNewPlayer->m_Token = req.var_token();
	pNewPlayer->m_Ip = "";

	std::vector<PlayerPtr> replaced;
	PLAYERMGR.ReplacePlayer(frontSid, pNewPlayer, replaced);
	for (const auto& existClient : replaced)
	{
		const DWORD existFrontId = existClient->GetFront();
		const DWORD existFrontSid = existClient->GetFrontSid();
		BLOG("2.Login Fail Exist player %s and session close\n", machineId.c_str());

		PLAYERMGR.CleanupPlayer(existClient, dbQueueType);

		if (existFrontSid != frontSid)
		{
			GSCLIENT_PTR pPair = SERVER.GetClient(existFrontId);
			if (pPair != NULL)
			{
				CLIENT_KICK kick;
				SEND_PROTO_BUFFER(kick, pPair, existFrontSid)
			}
		}
	}

	RECONNECT_RES res;
	res.set_var_index(index);
	res.set_var_code(Success);
	REPLY(res);
}

// Front 가 유저 접속 종료 시 보내는 알림 (Reserve2 = 종료된 유저의 frontSid)
HUB_PACKET_NOLOGIN(CLIENT_LOGOUT_REQ)
{
	const int dbQueueType = Client ? Client->GetMyDBTP() : MSG_TYPE_DB_1;

	auto removedPlayers = PLAYERMGR.LogoutByFrontSid(frontSid);
	for (const auto& p : removedPlayers)
	{
		PLAYERMGR.CleanupPlayer(p, dbQueueType);
	}
}

// 인앱 결제 영수증 검증 (HTTP) → DB 저장
HUB_PACKET(VERIFY_PURCHASE_REQ)
{
	const int dbQueueType = Client->GetMyDBTP();
	std::string token = req.var_token();
	std::string packageName = req.var_package_name();
	std::string purchaseId = req.var_purchase_id();

	Hub::PostHttp([Client, pPlayer, dbQueueType, frontSid,
		token = std::move(token),
		packageName = std::move(packageName),
		purchaseId = std::move(purchaseId)]() mutable
	{
		if (Client == NULL || Client->GetConnected() == false)
			return;

		int verifyResult = GetGoogleVerifyPurchase(token, packageName, purchaseId);
		if (verifyResult != 1)
		{
			VERIFY_PURCHASE_RES res;
			res.set_var_code(SystemError);
			REPLY(res);
			return;
		}

		Hub::PostDB(dbQueueType, [Client, pPlayer, frontSid,
			purchaseId = std::move(purchaseId)](MongoDB& db)
		{
			VERIFY_PURCHASE_RES res;
			int nRet = db.InsertPurchase(pPlayer->GetDBIndex(), purchaseId);
			res.set_var_code(nRet == 0 ? Success : DataBaseError);
			REPLY(res);
		});
	});
}
