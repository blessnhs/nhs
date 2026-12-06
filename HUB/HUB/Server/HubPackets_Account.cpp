#include "StdAfx.h"
#include "PacketRegistry.h"
#include <bcrypt.h>
#include <objbase.h>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ole32.lib")

// =====================================================================
// 계정 / 접속 패킷: VERSION, LOGIN, RECONNECT, CLIENT_LOGOUT, VERIFY_PURCHASE
// =====================================================================

using namespace google;

namespace
{
	std::string GenerateSessionToken()
	{
		unsigned char bytes[32] = {};
		if (BCryptGenRandom(NULL, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
		{
			GUID g1{}, g2{};
			CoCreateGuid(&g1);
			CoCreateGuid(&g2);
			memcpy(bytes, &g1, sizeof(g1));
			memcpy(bytes + sizeof(g1), &g2, sizeof(g2));
		}

		static const char kHex[] = "0123456789abcdef";
		std::string token;
		token.reserve(sizeof(bytes) * 2);
		for (unsigned char b : bytes)
		{
			token.push_back(kHex[(b >> 4) & 0x0F]);
			token.push_back(kHex[b & 0x0F]);
		}
		return token;
	}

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
	const int directPort = req.var_direct_port();

	Hub::PostHttp([Client, dbQueueType, frontId, frontSid, loginGen, channel, directPort,
		token = std::move(token),
		machineId = std::move(machineId),
		machineModel = std::move(machineModel),
		ip = std::move(ip)]() mutable
	{
		if (Client == NULL || Client->GetConnected() == false || !PLAYERMGR.IsPendingLoginActive(frontId, frontSid, loginGen))
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			return;
		}

		GoogleAuthInfo auth = GetGoogleAuth(token);
		if (!PLAYERMGR.IsPendingLoginActive(frontId, frontSid, loginGen))
			return;

		if (!auth.valid)
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			SYSLOG().Write("[HUB/auth] Google token validation failed (expired/invalid) sid=%lu\n", frontSid);

			LOGIN_RES res;
			res.set_var_code(LoginFailed);
			REPLY(res);
			return;
		}

		Hub::PostDB(dbQueueType, [Client, dbQueueType, frontId, frontSid, loginGen, channel, directPort,
			token = std::move(token),
			machineId = std::move(machineId),
			machineModel = std::move(machineModel),
			ip = std::move(ip),
			auth = std::move(auth)](MongoDB& db)
		{
			LOGIN_RES res;
			if (Client == NULL || Client->GetConnected() == false || !PLAYERMGR.IsPendingLoginActive(frontId, frontSid, loginGen))
			{
				PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
				return;
			}

			std::string authentickey;
			INT64 index = 0;
			int score = 0, level = 0;

			int nRet = db.ProcedureUserLogin(auth.sub, "", authentickey, score, index, level);
			if (nRet != 0)
			{
				PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
				SYSLOG().Write("[HUB/auth] Login DB failed sid=%lu ret=%d\n", frontSid, nRet);

				res.set_var_code(DataBaseError);
				REPLY(res);
				return;
			}

			std::string sessionToken = GenerateSessionToken();
			if (db.UpsertDeviceSession(index, machineId, sessionToken, auth.email, auth.name) != 0)
			{
				PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
				SYSLOG().Write("[HUB/auth] Device session upsert failed sid=%lu index=%lld\n", frontSid, index);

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
			pNewPlayer->m_Token = sessionToken;
			pNewPlayer->m_Ip = ip;
			pNewPlayer->m_DirectPort = directPort;
			pNewPlayer->m_PurchaseList = std::move(purchaselist);

			// 해당 구글계정으로는 중복접속이 허용되지만 머신아이디가 동일한 것은 안된다 이전 것을 내보낸다.
			PlayerPtr existClient;
			if (!PLAYERMGR.CommitPendingLogin(frontId, frontSid, loginGen, pNewPlayer, existClient))
			{
				if (index >= 0)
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
			res.set_var_name(auth.name);
			res.set_var_email(auth.email);
			res.set_var_machineid(machineId);
			res.set_var_machinename(machineModel);
			res.set_var_token(sessionToken);
			res.set_var_is_premium(pNewPlayer->IsPremium());
			res.set_var_max_cameras(pNewPlayer->GetMaxCameras());
			res.set_var_max_stream_minutes(pNewPlayer->GetMaxStreamMinutes());
			REPLY(res);

			pNewPlayer->SetChannel(channel);
			SYSLOG().Write("[HUB/auth] Login success sid=%lu index=%lld machineId=%s premium=%d\n",
				frontSid, index, machineId.c_str(), pNewPlayer->IsPremium() ? 1 : 0);
		});
	});
}

// 재접속: 기기별 장기 세션 토큰 검증(DB 워커) → 새 플레이어 등록, 기존 동일 기기 세션 교체/정리
HUB_PACKET_NOLOGIN(RECONNECT_REQ)
{
	if (Client == NULL || Client->GetConnected() == false)
		return;

	const int dbQueueType = Client->GetMyDBTP();
	const DWORD frontId = Client->GetId();
	const INT64 index = req.var_index();
	std::string machineId = req.var_machine_id();
	std::string machineName = req.var_machine_name();
	std::string email = req.var_email();
	std::string name = req.var_name();
	std::string token = req.var_token();
	std::string ip = req.var_ip();
	const int directPort = req.var_direct_port();

	if (index < 0 || machineId.empty() || token.empty())
	{
		SYSLOG().Write("[HUB/auth] Reconnect rejected (missing fields) sid=%lu index=%lld\n", frontSid, index);
		RECONNECT_RES res;
		res.set_var_index(index);
		res.set_var_code(LoginFailed);
		REPLY(res);
		return;
	}

	const uint64_t loginGen = PLAYERMGR.BeginPendingLogin(frontSid, frontId);
	if (loginGen == 0)
		return;

	Hub::PostDB(dbQueueType, [Client, dbQueueType, frontId, frontSid, loginGen, index, directPort,
		machineId = std::move(machineId),
		machineName = std::move(machineName),
		email = std::move(email),
		name = std::move(name),
		token = std::move(token),
		ip = std::move(ip)](MongoDB& db) mutable
	{
		RECONNECT_RES res;
		res.set_var_index(index);

		if (Client == NULL || Client->GetConnected() == false || !PLAYERMGR.IsPendingLoginActive(frontId, frontSid, loginGen))
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			return;
		}

		std::string dbEmail;
		std::string dbName;
		const int validRet = db.ValidateDeviceSession(index, machineId, token, dbEmail, dbName);
		if (!PLAYERMGR.IsPendingLoginActive(frontId, frontSid, loginGen))
			return;

		if (validRet < 0)
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			SYSLOG().Write("[HUB/auth] Reconnect DB error sid=%lu index=%lld\n", frontSid, index);
			res.set_var_code(DataBaseError);
			REPLY(res);
			return;
		}

		if (validRet != 0)
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			SYSLOG().Write("[HUB/auth] Reconnect failed (invalid session) sid=%lu index=%lld machineId=%s\n",
				frontSid, index, machineId.c_str());
			res.set_var_code(LoginFailed);
			REPLY(res);
			return;
		}

		std::list<std::string> purchaselist = db.GetPurchaseList(index);

		PlayerPtr pNewPlayer = PLAYERMGR.Create();
		pNewPlayer->Initialize();
		pNewPlayer->SetName(!dbName.empty() ? dbName : name);
		pNewPlayer->SetMachineName(machineName);
		pNewPlayer->SetMachineId(machineId);
		pNewPlayer->SetFront(frontId);
		pNewPlayer->SetFrontSid(frontSid);
		pNewPlayer->SetDBIndex(static_cast<DWORD>(index));
		pNewPlayer->SetPair(frontId);
		pNewPlayer->m_AliveTime = GetTickCount();
		pNewPlayer->m_Email = !dbEmail.empty() ? dbEmail : email;
		pNewPlayer->m_Token = token;
		pNewPlayer->m_Ip = ip;
		pNewPlayer->m_DirectPort = directPort;
		pNewPlayer->m_PurchaseList = std::move(purchaselist);

		PlayerPtr existClient;
		if (!PLAYERMGR.CommitPendingLogin(frontId, frontSid, loginGen, pNewPlayer, existClient))
			return;

		if (existClient != NULL)
		{
			const DWORD existFrontId = existClient->GetFront();
			const DWORD existFrontSid = existClient->GetFrontSid();
			BLOG("2.Login Fail Exist player %s and session close\n", machineId.c_str());

			PLAYERMGR.CleanupPlayer(existClient, dbQueueType);

			if (existFrontId != frontId || existFrontSid != frontSid)
			{
				GSCLIENT_PTR pPair = SERVER.GetClient(existFrontId);
				if (pPair != NULL)
				{
					CLIENT_KICK kick;
					SEND_PROTO_BUFFER(kick, pPair, existFrontSid)
				}
			}
		}

		res.set_var_code(Success);
		res.set_var_is_premium(pNewPlayer->IsPremium());
		res.set_var_max_cameras(pNewPlayer->GetMaxCameras());
		res.set_var_max_stream_minutes(pNewPlayer->GetMaxStreamMinutes());
		REPLY(res);

		pNewPlayer->SetChannel(1);
		SYSLOG().Write("[HUB/auth] Reconnect success sid=%lu index=%lld machineId=%s premium=%d\n",
			frontSid, index, machineId.c_str(), pNewPlayer->IsPremium() ? 1 : 0);
	});
}

// Front 가 유저 접속 종료 시 보내는 알림 (Reserve2 = 종료된 유저의 frontSid)
HUB_PACKET_NOLOGIN(CLIENT_LOGOUT_REQ)
{
	const int dbQueueType = Client ? Client->GetMyDBTP() : MSG_TYPE_DB_1;

	HubDirect::Erase(Client->GetId(), frontSid);

	auto removedPlayers = PLAYERMGR.LogoutByFrontSid(Client->GetId(), frontSid);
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
			packageName = std::move(packageName),
			purchaseId = std::move(purchaseId)](MongoDB& db)
		{
			VERIFY_PURCHASE_RES res;
			res.set_var_package_name(packageName);
			res.set_var_purchase_id(purchaseId);
			int nRet = db.InsertPurchase(pPlayer->GetDBIndex(), purchaseId);
			if (nRet == 0)
			{
				if (std::find(pPlayer->m_PurchaseList.begin(), pPlayer->m_PurchaseList.end(), purchaseId) == pPlayer->m_PurchaseList.end())
					pPlayer->m_PurchaseList.push_back(purchaseId);
			}
			res.set_var_code(nRet == 0 ? Success : DataBaseError);
			res.set_var_is_premium(pPlayer->IsPremium());
			res.set_var_max_cameras(pPlayer->GetMaxCameras());
			res.set_var_max_stream_minutes(pPlayer->GetMaxStreamMinutes());
			REPLY(res);
		});
	});
}
