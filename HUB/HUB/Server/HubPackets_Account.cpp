#include "StdAfx.h"
#include "PacketRegistry.h"
#include "GooglePlayBilling.h"
#include "CHANNEL.pb.h"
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

	// DEVICE_SESSIONS 의 기기 키. 같은 폰의 다른 앱이 로그인해도 이 앱의 세션 토큰을 덮어쓰지 않게 채널을 붙인다.
	std::string SessionMachineId(DWORD channel, const std::string& machineId)
	{
		return machineId.empty() ? machineId : std::to_string(channel) + ":" + machineId;
	}

	struct GoogleAuthInfo
	{
		bool valid = false;
		std::string sub;
		std::string aud;	// 이 토큰을 발급받은 앱(구글 웹 클라이언트 ID)
		std::string email;
		std::string name;
		std::string picture;
		std::string locale;
		bool guest = false;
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
				readField(U("aud"), info.aud);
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

	const char GuestTokenPrefix[] = "guest:";	// 구글 ID 토큰(JWT)에는 ':' 가 없어 겹치지 않는다

	bool IsGuestToken(const std::string& token)
	{
		return token.compare(0, sizeof(GuestTokenPrefix) - 1, GuestTokenPrefix) == 0;
	}

	bool IsAlnum(const std::string& text, size_t minLength, size_t maxLength)
	{
		if (text.size() < minLength || text.size() > maxLength)
			return false;
		for (unsigned char c : text)
		{
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
				return false;
		}
		return true;
	}

	// 게스트 계정은 채널(앱) + 기기 ID + 기기 키로 정해진다. 기기 ID 는 카메라 목록 등으로 다른 사용자에게도 알려지므로
	// 그것만으로 로그인시키지 않는다. 앱이 아무에게도 보여 주지 않는 기기 키까지 같아야 같은 계정이다.
	GoogleAuthInfo GetGuestAuth(DWORD channel, const std::string& machineId, const std::string& token)
	{
		GoogleAuthInfo info;
		const std::string key = token.substr(sizeof(GuestTokenPrefix) - 1);
		if (!IsAlnum(machineId, 8, 64) || !IsAlnum(key, 32, 128))
			return info;

		info.valid = true;
		info.guest = true;
		info.sub = GuestTokenPrefix + std::to_string(channel) + ":" + machineId + ":" + key;
		return info;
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

// 로그인의 DB 단계: 계정 찾기(없으면 만들기) → 기기 세션 저장 → 플레이어 등록 → LOGIN_RES
static void PostLoginDB(boost::shared_ptr<GSClient> Client, int dbQueueType, DWORD frontId, DWORD frontSid, uint64_t loginGen,
	DWORD channel, int directPort, std::string machineId, std::string machineModel, std::string ip, GoogleAuthInfo auth)
{
	Hub::PostDB(dbQueueType, [Client, dbQueueType, frontId, frontSid, loginGen, channel, directPort,
		machineId = std::move(machineId),
		machineModel = std::move(machineModel),
		ip = std::move(ip),
		auth = std::move(auth)](MongoDB& db) mutable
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

		if (auth.guest)
			auth.name = u8"게스트" + std::to_string(index);

		std::string sessionToken = GenerateSessionToken();
		if (db.UpsertDeviceSession(index, SessionMachineId(channel, machineId), sessionToken, auth.email, auth.name) != 0)
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			SYSLOG().Write("[HUB/auth] Device session upsert failed sid=%lu index=%lld\n", frontSid, index);

			res.set_var_code(DataBaseError);
			REPLY(res);
			return;
		}

#pragma region OMOK_FEATURE
		db.UpdateAccountProfile(index, auth.picture, auth.locale, auth.name);

		int rank = 0, omokScore = score, win = 0, lose = 0, draw = 0, omokLevel = level;
		std::string dbName;
		db.GetOmokStats(index, rank, omokScore, win, lose, draw, omokLevel, dbName);
		if (dbName.empty())
			dbName = auth.name;
#pragma endregion OMOK_FEATURE

		std::list<std::string> purchaselist = db.GetPurchaseList(index);

		PlayerPtr pNewPlayer = PLAYERMGR.Create();
		pNewPlayer->Initialize();
		pNewPlayer->SetName(dbName);
#pragma region OMOK_FEATURE
		pNewPlayer->m_Char[0].SetName(dbName);
		pNewPlayer->m_Char[0].GetScore().SetScore(rank, omokScore, win, lose, draw);
		pNewPlayer->m_Char[0].SetLevel(omokLevel);
#pragma endregion OMOK_FEATURE
		pNewPlayer->m_Account.SetPicture_url(auth.picture);
		pNewPlayer->SetMachineName(machineModel);
		pNewPlayer->SetMachineId(machineId);
		pNewPlayer->SetChannel(channel);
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
		res.set_var_player_id(pNewPlayer->GetId());
		res.set_var_name(dbName);
#pragma region OMOK_FEATURE
		res.set_var_locale(auth.locale);
#pragma endregion OMOK_FEATURE
		res.set_var_email(auth.email);
		res.set_var_machineid(machineId);
		res.set_var_machinename(machineModel);
		res.set_var_token(sessionToken);
		res.set_var_is_premium(pNewPlayer->IsPremium());
		res.set_var_max_cameras(pNewPlayer->GetMaxCameras());
		res.set_var_max_stream_minutes(pNewPlayer->GetMaxStreamMinutes());
#pragma region OMOK_FEATURE
		res.set_var_win(win);
		res.set_var_lose(lose);
		res.set_var_draw(draw);
		res.set_var_score(omokScore);
		res.set_var_rank(rank);
		res.set_var_level(omokLevel);
#pragma endregion OMOK_FEATURE
		REPLY(res);

		GooglePlayBilling::RefreshUserSubscriptionsIfNeeded(index, dbQueueType);
		SYSLOG().Write("[HUB/auth] Login success sid=%lu channel=%lu index=%lld machineId=%s guest=%d premium=%d\n",
			frontSid, channel, index, machineId.c_str(), auth.guest ? 1 : 0, pNewPlayer->IsPremium() ? 1 : 0);
	});
}

// 로그인: 대기 등록 → Google OAuth 검증(HTTP 워커) → DB 로그인(DB 워커)
// 게스트(var_token = "guest:<기기 키>")는 Google 검증 없이 기기 ID 와 기기 키로 계정을 찾는다.
// 동일 machineId 의 기존 세션이 있으면 정리 후 CLIENT_KICK
HUB_PACKET_NOLOGIN(LOGIN_REQ)
{
	if (req.var_token().empty())
		return;

	const Channel* channelInfo = CHANNELMGR.SessionChannel(Client->GetId(), frontSid);
	if (channelInfo == nullptr)
	{
		LOGIN_RES res;
		res.set_var_code(SystemError);
		REPLY(res);
		return;
	}

	const int dbQueueType = Client->GetMyDBTP();
	const DWORD frontId = Client->GetId();
	const uint64_t loginGen = PLAYERMGR.BeginPendingLogin(frontSid, frontId);
	if (loginGen == 0)
		return;

	const DWORD channel = channelInfo->GetId();
	std::string token = req.var_token();
	std::string machineId = req.var_machine_id();
	std::string machineModel = req.var_cam_name();
	std::string ip = req.var_ip();
	const int directPort = req.var_direct_port();

	if (IsGuestToken(token))
	{
		GoogleAuthInfo guest = GetGuestAuth(channel, machineId, token);
		if (!guest.valid)
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			SYSLOG().Write("[HUB/auth] Guest login rejected (bad machine id or key) sid=%lu channel=%lu\n", frontSid, channel);

			LOGIN_RES res;
			res.set_var_code(LoginFailed);
			REPLY(res);
			return;
		}
		PostLoginDB(Client, dbQueueType, frontId, frontSid, loginGen, channel, directPort,
			std::move(machineId), std::move(machineModel), std::move(ip), std::move(guest));
		return;
	}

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

		// 자녀 위치를 다루는 앱이므로, 다른 앱이 받은 구글 토큰으로는 로그인할 수 없다.
		if (channel == ChannelSafe && auth.aud != INI.SafeGoogleClientId)
			auth.valid = false;

		if (!auth.valid)
		{
			PLAYERMGR.CancelPendingLogin(frontId, frontSid, loginGen);
			SYSLOG().Write("[HUB/auth] Google token validation failed (expired/invalid) sid=%lu\n", frontSid);

			LOGIN_RES res;
			res.set_var_code(LoginFailed);
			REPLY(res);
			return;
		}

		PostLoginDB(Client, dbQueueType, frontId, frontSid, loginGen, channel, directPort,
			std::move(machineId), std::move(machineModel), std::move(ip), std::move(auth));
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

	const Channel* channelInfo = CHANNELMGR.SessionChannel(frontId, frontSid);
	if (channelInfo == nullptr)
	{
		// LoginFailed 를 주면 앱이 저장된 세션을 지우므로, 다시 시도할 수 있는 오류로 알린다.
		RECONNECT_RES res;
		res.set_var_index(index);
		res.set_var_code(DataBaseError);
		REPLY(res);
		return;
	}
	const DWORD channel = channelInfo->GetId();

	const uint64_t loginGen = PLAYERMGR.BeginPendingLogin(frontSid, frontId);
	if (loginGen == 0)
		return;

	Hub::PostDB(dbQueueType, [Client, dbQueueType, frontId, frontSid, loginGen, channel, index, directPort,
		machineId = std::move(machineId),
		machineName = std::move(machineName),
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
		int validRet = db.ValidateDeviceSession(index, SessionMachineId(channel, machineId), token, dbEmail, dbName);
		if (validRet > 0)
		{
			// 채널 도입 전에 로그인한 기기는 채널 없는 키로 저장돼 있다. 통과하면 이 채널의 세션으로 옮겨 적는다.
			validRet = db.ValidateDeviceSession(index, machineId, token, dbEmail, dbName);
			if (validRet == 0 && db.UpsertDeviceSession(index, SessionMachineId(channel, machineId), token, dbEmail, dbName) != 0)
				validRet = -1;
		}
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

#pragma region OMOK_FEATURE
		int rank = 0, omokScore = 0, win = 0, lose = 0, draw = 0, omokLevel = 0;
		std::string omokName;
		db.GetOmokStats(index, rank, omokScore, win, lose, draw, omokLevel, omokName);
		std::string effectiveName = !omokName.empty() ? omokName : (!dbName.empty() ? dbName : name);
#pragma endregion OMOK_FEATURE

		std::list<std::string> purchaselist = db.GetPurchaseList(index);

		PlayerPtr pNewPlayer = PLAYERMGR.Create();
		pNewPlayer->Initialize();
		pNewPlayer->SetName(effectiveName);
#pragma region OMOK_FEATURE
		pNewPlayer->m_Char[0].SetName(effectiveName);
		pNewPlayer->m_Char[0].GetScore().SetScore(rank, omokScore, win, lose, draw);
		pNewPlayer->m_Char[0].SetLevel(omokLevel);
#pragma endregion OMOK_FEATURE
		pNewPlayer->SetMachineName(machineName);
		pNewPlayer->SetMachineId(machineId);
		pNewPlayer->SetChannel(channel);
		pNewPlayer->SetFront(frontId);
		pNewPlayer->SetFrontSid(frontSid);
		pNewPlayer->SetDBIndex(static_cast<DWORD>(index));
		pNewPlayer->SetPair(frontId);
		pNewPlayer->m_AliveTime = GetTickCount();
		pNewPlayer->m_Email = dbEmail;	// 공유 카메라 권한이 이메일로 정해지므로, 앱이 보낸 값은 믿지 않는다 (게스트는 비어 있음)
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

		GooglePlayBilling::RefreshUserSubscriptionsIfNeeded(index, dbQueueType);
		SYSLOG().Write("[HUB/auth] Reconnect success sid=%lu channel=%lu index=%lld machineId=%s premium=%d\n",
			frontSid, channel, index, machineId.c_str(), pNewPlayer->IsPremium() ? 1 : 0);
	});
}

// Front 가 유저 접속 종료 시 보내는 알림 (Reserve2 = 종료된 유저의 frontSid)
HUB_PACKET_NOLOGIN(CLIENT_LOGOUT_REQ)
{
	const int dbQueueType = Client ? Client->GetMyDBTP() : MSG_TYPE_DB_1;

	HubDirect::Erase(Client->GetId(), frontSid);
	CHANNELMGR.EraseSession(Client->GetId(), frontSid);

	auto removedPlayers = PLAYERMGR.LogoutByFrontSid(Client->GetId(), frontSid);
	for (const auto& p : removedPlayers)
	{
		PLAYERMGR.CleanupPlayer(p, dbQueueType);
	}
}

// 인앱 결제 영수증 정식 검증 (Google Play Developer API v3 Subscriptions v2 + Acknowledge) → MongoDB SUBSCRIPTIONS 저장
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

		const auto vr = GooglePlayBilling::VerifySubscription(packageName, token, purchaseId);
		if (!vr.apiSucceeded || !vr.entitled)
		{
			SYSLOG().Write("[HUB/purchase] Verify rejected index=%lld product=%s state=%s err=%s\n",
				static_cast<long long>(pPlayer->GetDBIndex()),
				purchaseId.c_str(),
				vr.subscriptionState.c_str(),
				vr.errorDetail.c_str());

			VERIFY_PURCHASE_RES res;
			res.set_var_package_name(packageName);
			res.set_var_purchase_id(purchaseId);
			res.set_var_code(SystemError);
			res.set_var_is_premium(pPlayer->IsPremium());
			res.set_var_max_cameras(pPlayer->GetMaxCameras());
			res.set_var_max_stream_minutes(pPlayer->GetMaxStreamMinutes());
			REPLY(res);
			return;
		}

		MongoDB::SubscriptionRecord rec;
		rec.index = pPlayer->GetDBIndex();
		rec.packageName = vr.packageName;
		rec.productId = vr.productId.empty() ? purchaseId : vr.productId;
		rec.purchaseToken = token;
		rec.orderId = vr.orderId;
		rec.subscriptionState = vr.subscriptionState;
		rec.expiryTimeMs = vr.expiryTimeMs;
		rec.autoRenewing = vr.autoRenewing;
		rec.acknowledged = vr.acknowledged;

		Hub::PostDB(dbQueueType, [Client, pPlayer, frontSid,
			rec = std::move(rec)](MongoDB& db)
		{
			VERIFY_PURCHASE_RES res;
			res.set_var_package_name(rec.packageName);
			res.set_var_purchase_id(rec.productId);

			int nRet = db.UpsertSubscription(rec);
			if (nRet == 0)
			{
				auto activeList = db.GetPurchaseList(rec.index);
				pPlayer->SetPurchaseList(activeList);
				// 본인 포함 같은 계정의 모든 접속 기기에 즉시 프리미엄 상태 동기화 (VERIFY_PURCHASE_RES 전송)
				PLAYERMGR.UpdateAccountPurchases(rec.index, activeList, rec.packageName, rec.productId);
				return;
			}
			else if (nRet == -2)
			{
				// 다른 계정에 이미 귀속된 purchaseToken 도용 시도 차단
				res.set_var_code(SystemError);
			}
			else
			{
				res.set_var_code(DataBaseError);
			}

			res.set_var_is_premium(pPlayer->IsPremium());
			res.set_var_max_cameras(pPlayer->GetMaxCameras());
			res.set_var_max_stream_minutes(pPlayer->GetMaxStreamMinutes());
			REPLY(res);
		});
	});
}

// 계정 탈퇴: 계정에 귀속된 모든 DB 데이터 삭제 + 다른 기기 세션 강제 종료
HUB_PACKET(DELETE_ACCOUNT_REQ)
{
	const int dbQueueType = Client->GetMyDBTP();
	const INT64 dbIndex = static_cast<INT64>(pPlayer->GetDBIndex());
	const INT64 requesterId = pPlayer->GetId();
	std::string email = pPlayer->m_Email;

	Hub::PostDB(dbQueueType, [Client, pPlayer, dbQueueType, frontSid, dbIndex, requesterId,
		email = std::move(email)](MongoDB& db)
	{
		DELETE_ACCOUNT_RES res;
		const int ret = db.DeleteAccountData(dbIndex);
		res.set_var_code(ret == 0 ? ErrorCode::Success : ErrorCode::DataBaseError);

		if (Client != NULL && Client->GetConnected())
		{
			REPLY(res);
		}

		if (ret == 0)
		{
			SYSLOG().Write("[HUB/auth] Account deleted index=%lld email=%s\n",
				static_cast<long long>(dbIndex), email.c_str());

			// 같은 계정의 다른 접속 기기 모두 강제 로그아웃
			PLAYERMGR.KickAccountSessions(dbIndex, requesterId, dbQueueType);

			// 요청한 세션 자체도 메모리에서 정리
			PlayerPtr self = pPlayer;
			if (PLAYERMGR.Del(self))
				PLAYERMGR.CleanupPlayer(self, dbQueueType);
		}
	});
}
