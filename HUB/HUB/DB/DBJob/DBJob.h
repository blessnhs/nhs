#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <utility>

namespace Hub
{
	// Dedicated worker queue type for external HTTP calls (avoids blocking DB workers).
	constexpr int MSG_TYPE_HTTP = 4000;

	/**
	 * @brief 스레드 안전한 mongocxx::pool 기반의 단일 MongoDB 인스턴스를 관리하는 싱글톤 클래스입니다.
	 */
	// Single MongoDB manager backed by thread-safe mongocxx::pool.
	class DBManager
	{
	public:
		/**
		 * @brief DBManager 싱글톤 인스턴스 참조를 반환합니다.
		 *
		 * @return DBManager 전역 싱글톤 참조.
		 */
		static DBManager& Instance()
		{
			static DBManager instance;
			return instance;
		}

		/**
		 * @brief MongoDB 커넥션 풀 URI와 데이터베이스 이름을 설정하고 준비 상태로 전환합니다.
		 *
		 * @param uri MongoDB 연결 URI 문자열.
		 * @param dbName 사용할 데이터베이스 이름 (비어 있으면 기본값 "CCA" 사용).
		 */
		void Initialize(const std::string& uri, const std::string& dbName = "CCA")
		{
			MongoDB::ConfigurePool(uri);
			m_DB.SetDatabaseName(dbName.empty() ? "CCA" : dbName);
			m_Ready.store(true, std::memory_order_release);
			printf("MongoDB Activate (db=%s)\n", m_DB.GetDatabaseName().c_str());
		}

		/**
		 * @brief DBManager 초기화가 완료되었는지 여부를 반환합니다.
		 *
		 * @return 초기화 완료 상태이면 true, 아니면 false를 반환합니다.
		 */
		bool IsReady() const
		{
			return m_Ready.load(std::memory_order_acquire);
		}

		/**
		 * @brief 내부 MongoDB 데이터 액세스 객체 참조를 반환합니다.
		 *
		 * @return MongoDB 객체 참조.
		 */
		MongoDB& GetDB()
		{
			return m_DB;
		}

	private:
		DBManager() : m_DB("CCA") {}
		~DBManager() = default;

		DBManager(const DBManager&) = delete;
		DBManager& operator=(const DBManager&) = delete;

		MongoDB m_DB;
		std::atomic<bool> m_Ready{ false };
	};

	/**
	 * @brief DB 워커 큐에서 MongoDB 인스턴스를 인자로 받아 람다 작업을 실행하는 비동기 메시지 클래스입니다.
	 */
	class DBLambdaJob : public IMESSAGE
	{
	public:
		/**
		 * @brief DBLambdaJob 기본 생성자입니다.
		 */
		DBLambdaJob() = default;

		/**
		 * @brief DBLambdaJob 소멸자입니다.
		 */
		~DBLambdaJob() override = default;

		std::function<void(MongoDB&)> Task;

		/**
		 * @brief DBManager 준비 상태를 확인한 뒤 등록된 MongoDB 람다 작업(Task)을 실행합니다.
		 *
		 * @note DBManager가 초기화되지 않았으면 시스템 로그를 남기고 작업을 건너뜁니다.
		 */
		void Execute(LPVOID /*Param*/) override
		{
			if (!DBManager::Instance().IsReady())
			{
				SYSLOG().Write("[HUB/DB] DBManager not initialized queue=%d\n", Type);
				return;
			}

			if (Task)
				Task(DBManager::Instance().GetDB());
		}
	};

	/**
	 * @brief 로직 워커 또는 전용 HTTP 워커 큐에서 일반 람다 작업을 실행하는 비동기 메시지 클래스입니다.
	 */
	class AsyncLambdaJob : public IMESSAGE
	{
	public:
		/**
		 * @brief AsyncLambdaJob 기본 생성자입니다.
		 */
		AsyncLambdaJob() = default;

		/**
		 * @brief AsyncLambdaJob 소멸자입니다.
		 */
		~AsyncLambdaJob() override = default;

		std::function<void()> Task;

		/**
		 * @brief 등록된 비동기 람다 작업(Task)이 유효하면 실행합니다.
		 */
		void Execute(LPVOID /*Param*/) override
		{
			if (Task)
				Task();
		}
	};

	/**
	 * @brief MongoDB 접근 람다 작업을 지정한 DB 워커 큐에 비동기 등록합니다.
	 *
	 * @param dbQueueType 작업을 처리할 DB 워커 큐 타입(예: MSG_TYPE_DB_1 또는 Client->GetMyDBTP()).
	 * @param task DB 워커 스레드에서 MongoDB 참조를 받아 실행할 콜백 함수.
	 */
	// Enqueue a MongoDB lambda task onto a DB worker queue.
	inline void PostDB(int dbQueueType, std::function<void(MongoDB&)> task)
	{
		boost::shared_ptr<DBLambdaJob> job = ALLOCATOR.Create<DBLambdaJob>();
		job->Type = dbQueueType;
		job->SubType = ONQUERY;
		job->Task = std::move(task);
		MAINPROC.RegisterCommand(job);
	}

	/**
	 * @brief 후속 처리용 람다 작업을 지정한 로직 워커 큐에 비동기 등록합니다.
	 *
	 * @param logicQueueType 작업을 처리할 로직 워커 큐 타입.
	 * @param task 로직 워커 스레드에서 실행할 콜백 함수.
	 */
	// Enqueue a follow-up lambda task onto a logic worker queue.
	inline void PostLogic(int logicQueueType, std::function<void()> task)
	{
		boost::shared_ptr<AsyncLambdaJob> job = ALLOCATOR.Create<AsyncLambdaJob>();
		job->Type = logicQueueType;
		job->SubType = ONQUERY_RES;
		job->Task = std::move(task);
		MAINPROC.RegisterCommand(job);
	}

	/**
	 * @brief 블로킹 외부 HTTP 호출 람다 작업을 전용 HTTP 워커 큐(MSG_TYPE_HTTP)에 비동기 등록합니다.
	 *
	 * @param task HTTP 워커 스레드에서 실행할 콜백 함수.
	 */
	// Enqueue a blocking external HTTP lambda task onto the dedicated HTTP worker queue.
	inline void PostHttp(std::function<void()> task)
	{
		boost::shared_ptr<AsyncLambdaJob> job = ALLOCATOR.Create<AsyncLambdaJob>();
		job->Type = MSG_TYPE_HTTP;
		job->SubType = ONQUERY;
		job->Task = std::move(task);
		MAINPROC.RegisterCommand(job);
	}
}
