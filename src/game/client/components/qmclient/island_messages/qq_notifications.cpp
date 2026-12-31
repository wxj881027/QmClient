#include "qq_notifications.h"

#include <base/detect.h>

#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
#include <base/time.h>

#include <engine/engine.h>
#include <engine/shared/jobs.h>

#include <windows.h>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>

#include <atomic>
#include <chrono>
#include <string>
#include <utility>

namespace QmIslandMessages
{
	using winrt::Windows::Foundation::AsyncStatus;
	using winrt::Windows::Foundation::IAsyncOperation;
	using winrt::Windows::UI::Notifications::KnownNotificationBindings;
	using winrt::Windows::UI::Notifications::NotificationKinds;
	using winrt::Windows::UI::Notifications::UserNotification;
	using winrt::Windows::UI::Notifications::Management::UserNotificationListener;
	using winrt::Windows::UI::Notifications::Management::UserNotificationListenerAccessStatus;

	namespace
	{
		class CApartment
		{
		public:
			explicit CApartment(winrt::apartment_type Type)
			{
				try
				{
					winrt::init_apartment(Type);
				}
				catch(const winrt::hresult_error &Error)
				{
					// SDL 或别的组件可能已经初始化了主线程的 COM 单元，沿用原有模型。
					if(Error.code() != RPC_E_CHANGED_MODE || Type != winrt::apartment_type::single_threaded)
						throw;
					winrt::init_apartment(winrt::apartment_type::multi_threaded);
				}
			}
			~CApartment() { winrt::uninit_apartment(); }
			CApartment(const CApartment &) = delete;
			CApartment &operator=(const CApartment &) = delete;
		};

		CQqNotifications::EAccess ReadAccess()
		{
			using EAccess = CQqNotifications::EAccess;
			try
			{
				const CApartment Apartment(winrt::apartment_type::multi_threaded);
				const auto Listener = UserNotificationListener::Current();
				if(!Listener)
					return EAccess::UNAVAILABLE;
				return Listener.GetAccessStatus() == UserNotificationListenerAccessStatus::Allowed ? EAccess::ALLOWED : EAccess::DENIED;
			}
			catch(const winrt::hresult_error &)
			{
				return EAccess::UNAVAILABLE;
			}
		}

		// 只在工作线程枚举通知。先按应用标识筛选，最后只读取最新一条 QQ 的可见文本。
		class CReadJob final : public IJob
		{
			const bool m_Streamer;

			void Run() override
			{
				const int64_t Start = time_get();
				ReadNotifications();
				m_Duration = time_get() - Start;
			}

			void ReadNotifications()
			{
				try
				{
					const CApartment Apartment(winrt::apartment_type::multi_threaded);
					const auto Listener = UserNotificationListener::Current();
					if(!Listener || Listener.GetAccessStatus() != UserNotificationListenerAccessStatus::Allowed)
						return;
					auto Operation = Listener.GetNotificationsAsync(NotificationKinds::Toast);
					if(!Operation)
						return;
					if(Operation.wait_for(std::chrono::seconds(2)) != AsyncStatus::Completed)
					{
						Operation.Cancel();
						return;
					}

					UserNotification Latest{nullptr};
					const auto Items = Operation.GetResults();
					if(!Items)
						return;
					for(const auto &Item : Items)
					{
						if(State() == STATE_ABORTED)
							return;
						if(!Item)
							continue;
						try
						{
							const auto Created = Item.CreationTime().time_since_epoch().count();
							const auto IsQq = [&] {
								const auto App = Item.AppInfo();
								if(!App)
									return false;
								const auto Id = App.AppUserModelId();
								return IsQqApp(std::wstring_view(Id.c_str(), Id.size()));
							};
							if(ConsiderQqToast(m_Cursor, Created, [&] { return Item.Id(); }, IsQq))
								Latest = Item;
						}
						catch(const winrt::hresult_error &)
						{
							// 枚举过程中通知可能被撤回或对应的应用已退出。
						}
					}

					if(!Latest || State() == STATE_ABORTED)
						return;
					m_NewMessage = true;
					if(m_Streamer)
						return;

					const auto Toast = Latest.Notification();
					if(!Toast)
						return;
					const auto Visual = Toast.Visual();
					if(!Visual)
						return;
					const auto Binding = Visual.GetBinding(KnownNotificationBindings::ToastGeneric());
					if(!Binding)
						return;
					const auto Elements = Binding.GetTextElements();
					if(!Elements || Elements.Size() == 0)
						return;
					const auto Header = Elements.GetAt(0);
					const auto Title = Header ? winrt::to_string(Header.Text()) : std::string();
					std::string Body;
					for(uint32_t i = 1; i < Elements.Size() && i < 8 && Body.size() < sizeof(m_Preview.m_aText); ++i)
					{
						if(State() == STATE_ABORTED)
							return;
						const auto Element = Elements.GetAt(i);
						if(!Element)
							continue;
						if(!Body.empty())
							Body += ' ';
						Body += winrt::to_string(Element.Text());
					}
					m_Preview.Set(Title.c_str(), Body.c_str());
				}
				catch(const winrt::hresult_error &)
				{
					// 授权可被随时撤销。无可读正文时只显示通用提示，不记录系统通知。
				}
			}

		public:
			SToastCursor m_Cursor;
			SQqPreview m_Preview;
			int64_t m_Duration = 0;
			bool m_NewMessage = false;
			explicit CReadJob(SToastCursor Cursor, bool Streamer) :
				m_Streamer(Streamer), m_Cursor(Cursor)
			{
				Abortable(true);
			}
		};
	}

	struct CQqNotifications::SImpl
	{
		CApartment m_Apartment{winrt::apartment_type::single_threaded};
		UserNotificationListener m_Listener{UserNotificationListener::Current()};
		IAsyncOperation<UserNotificationListenerAccessStatus> m_Request{nullptr};
		EAccess m_Access = EAccess::OFF;
		CQqAccessPoll m_AccessPoll;

		std::shared_ptr<std::atomic_bool> m_pDirty;
		std::shared_ptr<CReadJob> m_pJob;
		winrt::event_token m_Token{};
		SToastCursor m_Cursor;
		bool m_Streamer = false;
		CQqReadSchedule m_ReadSchedule;

		SImpl()
		{
			if(!m_Listener)
				throw winrt::hresult_error(E_NOINTERFACE);
		}

		~SImpl()
		{
			StopReading();
			if(m_Request)
			{
				try
				{
					m_Request.Cancel();
				}
				catch(const winrt::hresult_error &)
				{
				}
			}
		}

		void StopReading()
		{
			if(m_pJob)
			{
				m_pJob->Abort();
				m_pJob.reset();
			}
			m_pDirty.reset();
			if(m_Token.value != 0)
			{
				m_Listener.NotificationChanged(m_Token);
				m_Token = {};
			}
		}

		void StartReading(bool Streamer)
		{
			StopReading();
			m_Streamer = Streamer;
			m_Cursor.Start(winrt::clock::now().time_since_epoch().count());
			m_pDirty = std::make_shared<std::atomic_bool>(true);
			m_ReadSchedule = {};
			try
			{
				// 系统回调不能持有客户端，取消订阅后到达的旧回调也不能唤醒新会话。
				m_Token = m_Listener.NotificationChanged([Weak = std::weak_ptr(m_pDirty)](const auto &, const auto &) {
					if(const auto pDirty = Weak.lock())
						pDirty->store(true);
				});
			}
			catch(const winrt::hresult_error &)
			{
				// 部分桌面环境允许枚举但不支持事件，回退到低频读取。
			}
		}

		void CheckAccess(IEngine &Engine, int64_t Now)
		{
			if(m_Request)
			{
				if(m_Request.Status() == AsyncStatus::Started)
					return;
				m_Request = nullptr;
			}
			if(m_Access == EAccess::OFF)
				m_Access = EAccess::PENDING;
			if(const auto Result = m_AccessPoll.Update(Now, time_freq(), ReadAccess, [&](const auto &pJob) { return Engine.TryAddJob(pJob); }))
				m_Access = *Result;
		}

		bool Update(IEngine &Engine, bool InGame, bool Streamer, int64_t Now, SQqPreview &Out)
		{
			CheckAccess(Engine, Now);
			if(!InGame || m_Access != EAccess::ALLOWED)
			{
				if(m_pDirty)
					StopReading();
				return false;
			}
			if(!m_pDirty || Streamer != m_Streamer)
				StartReading(Streamer);

			bool Received = false;
			if(m_pJob)
			{
				if(!m_pJob->Finished())
					return false;
				m_ReadSchedule.Complete(m_pJob->m_Duration, time_freq());
				const auto &Cursor = m_pJob->m_Cursor;
				if(m_pJob->State() == IJob::STATE_DONE && m_pJob->m_NewMessage && m_Cursor.Consider(Cursor.m_Created, Cursor.m_Id))
				{
					// 结果返回前权限可能已被撤销，不能只依赖上一次定时检查。
					if(m_Listener.GetAccessStatus() != UserNotificationListenerAccessStatus::Allowed)
					{
						// 丢弃更早发起的权限查询，防止它在撤权后恢复读取。
						m_AccessPoll.Reset();
						m_Access = EAccess::DENIED;
						StopReading();
						return false;
					}
					Out = m_pJob->m_Preview;
					Received = true;
				}
				m_pJob.reset();
			}
			if(m_ReadSchedule.TryBegin(Now, time_freq(), m_Token.value != 0, *m_pDirty))
			{
				auto pJob = std::make_shared<CReadJob>(m_Cursor, Streamer);
				if(Engine.TryAddJob(pJob))
					m_pJob = std::move(pJob);
				else
					m_pDirty->store(true);
			}
			return Received;
		}
	};
}
#else
namespace QmIslandMessages
{
	struct CQqNotifications::SImpl
	{
	};
}
#endif

namespace QmIslandMessages
{
	CQqNotifications::CQqNotifications() = default;
	CQqNotifications::~CQqNotifications() = default;

	void CQqNotifications::Stop()
	{
		m_pImpl.reset();
		m_Unavailable = false;
	}

	void CQqNotifications::SkipOlderNotifications()
	{
#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
		// 枚举异步返回时，早于最新游戏事件的 QQ 消息不能把它重新覆盖。
		if(m_pImpl && m_pImpl->m_pDirty)
			m_pImpl->m_Cursor.Start(winrt::clock::now().time_since_epoch().count());
#endif
	}

	CQqNotifications::EAccess CQqNotifications::Access() const
	{
#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
		if(m_Unavailable)
			return EAccess::UNAVAILABLE;
		return m_pImpl ? m_pImpl->m_Access : EAccess::OFF;
#else
		return EAccess::UNAVAILABLE;
#endif
	}

	void CQqNotifications::RequestAccess()
	{
#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
		m_Unavailable = false;
		try
		{
			if(!m_pImpl)
				m_pImpl = std::make_unique<SImpl>();
			m_pImpl->m_AccessPoll.Reset();
			if(!m_pImpl->m_Request && m_pImpl->m_Listener.GetAccessStatus() != UserNotificationListenerAccessStatus::Allowed)
			{
				m_pImpl->m_Request = m_pImpl->m_Listener.RequestAccessAsync();
				m_pImpl->m_Access = EAccess::PENDING;
			}
		}
		catch(const winrt::hresult_error &)
		{
			Stop();
			m_Unavailable = true;
		}
#endif
	}

	bool CQqNotifications::Update(IEngine &Engine, bool InGame, bool Streamer, int64_t Now, SQqPreview &Out)
	{
#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
		if(m_Unavailable)
			return false;
		try
		{
			if(!m_pImpl)
				m_pImpl = std::make_unique<SImpl>();
			return m_pImpl->Update(Engine, InGame, Streamer, Now, Out);
		}
		catch(const winrt::hresult_error &)
		{
			Stop();
			m_Unavailable = true;
		}
#endif
		return false;
	}
}
