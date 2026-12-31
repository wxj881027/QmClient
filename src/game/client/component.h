/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENT_H
#define GAME_CLIENT_COMPONENT_H

#if defined(CONF_VIDEORECORDER)
#include <engine/shared/video.h>
#endif

#include <engine/completion_signal.h>
#include <engine/input.h>

#include <cstdint>

class CGameClient;

class CComponentInterfaces
{
public:
	virtual void OnInterfacesInit(CGameClient *pClient);
	virtual ~CComponentInterfaces() = default;

protected:
	bool InterfacesInitialized() const { return m_pClient != nullptr; }

	/**
	 * Get a pointer to the game client.
	 */
	class CGameClient *GameClient() const { return m_pClient; }

	/**
	 * Get the client interface.
	 */
	class IClient *Client() const;

	/**
	 * Get the kernel interface.
	 */
	class IKernel *Kernel() const;

	/**
	 * Get the engine interface.
	 */
	class IEngine *Engine() const;

	/**
	 * Get the graphics interface.
	 */
	class IGraphics *Graphics() const;

	/**
	 * Get the text rendering interface.
	 */
	class ITextRender *TextRender() const;

	/**
	 * Get the input interface.
	 */
	class IInput *Input() const;

	/**
	 * Get the storage interface.
	 */
	class IStorage *Storage() const;

	/**
	 * Get the ui interface.
	 */
	class CUi *Ui() const;

	/**
	 * Get the sound interface.
	 */
	class ISound *Sound() const;

	/**
	 * Get the render tools interface.
	 */
	class CRenderTools *RenderTools() const;

	/**
	 * Get the render map interface.
	 */
	class CRenderMap *RenderMap() const;

	/**
	 * Get the config manager interface.
	 */
	class IConfigManager *ConfigManager() const;

	/**
	 * Get the config interface.
	 */
	class CConfig *Config() const;

	/**
	 * Get the console interface.
	 */
	class IConsole *Console() const;

	/**
	 * Get the demo player interface.
	 */
	class IDemoPlayer *DemoPlayer() const;

	/**
	 * Get the demo recorder interface.
	 *
	 * @param Recorder A member of the RECORDER_x enum
	 * @see RECORDER_MANUAL
	 * @see RECORDER_AUTO
	 * @see RECORDER_RACE
	 * @see RECORDER_REPLAYS
	 */
	class IDemoRecorder *DemoRecorder(int Recorder) const;

	/**
	 * Get the favorites interface.
	 */
	class IFavorites *Favorites() const;

	/**
	 * Get the server browser interface.
	 */
	class IServerBrowser *ServerBrowser() const;

	/**
	 * Get the layers interface.
	 */
	class CLayers *Layers() const;

	/**
	 * Get the collision interface.
	 */
	class CCollision *Collision() const;

#if defined(CONF_AUTOUPDATE)
	/**
	 * Get the updater interface.
	 */
	class IUpdater *Updater() const;
#endif

	/**
	 * Gets the current time.
	 * @see time_get()
	 */
	int64_t time() const;

	/**
	 * Gets the local time.
	 */
	double LocalTime() const;

	/**
	 * Get the HTTP interface
	 */
	class IHttp *Http() const;

private:
	CGameClient *m_pClient = nullptr;
};

/**
 * This class is inherited by all the client components.
 *
 * These components can implement the virtual methods such as OnInit(), OnMessage(int Msg, void *pRawMsg) to provide their functionality.
 */
class CComponent : public CComponentInterfaces
{
public:
	/**
	 * Gets the size of the non-abstract component.
	 */
	virtual int Sizeof() const = 0;

	/**
	 * This method is called when the client changes state, e.g from offline to online.
	 * @see IClient::STATE_CONNECTING
	 * @see IClient::STATE_LOADING
	 * @see IClient::STATE_ONLINE
	 */
	virtual void OnStateChange(int NewState, int OldState)
	{
	}

	/**
	 * Called to let the components register their console commands.
	 */
	virtual void OnConsoleInit()
	{
	}

	/**
	 * Called to let the components run initialization code.
	 */
	virtual void OnInit()
	{
	}

	/**
	 * Called to cleanup the component.
	 * This method is called when the client is closed.
	 */
	virtual void OnShutdown()
	{
	}

	/**
	 * Called to reset the component.
	 * This method is usually called on your component constructor to avoid code duplication.
	 * @see CHud::CHud()
	 * @see CHud::OnReset()
	 */
	virtual void OnReset()
	{
	}

	/**
	 * Called when the window has been resized.
	 */
	virtual void OnWindowResize()
	{
	}

	/**
	 * Called when the component should get updated.
	 *
	 * The update order depends on the component insertion order.
	 */
	virtual void OnUpdate()
	{
	}

	/**
	 * Called when the component should get rendered.
	 *
	 * The render order depends on the component insertion order.
	 */
	virtual void OnRender()
	{
	}

	/**
	 * Called when a new snapshot is received.
	 */
	virtual void OnNewSnapshot()
	{
	}

	/**
	 * Called when the input gets released, for example when a text box loses focus.
	 */
	virtual void OnRelease()
	{
	}

	/**
	 * Called on map load.
	 */
	virtual void OnMapLoad()
	{
	}

	/**
	 * Called when receiving a network message.
	 * @param Msg The message type.
	 * @param pRawMsg The message data.
	 * @see NETMSGTYPE_SV_DDRACETIME
	 * @see CNetMsg_Sv_DDRaceTime
	 */
	virtual void OnMessage(int Msg, void *pRawMsg)
	{
	}

	/**
	 * Called on mouse movement, where the x and y values are deltas.
	 *
	 * @param x The amount of change in the x coordinate since the last call.
	 * @param y The amount of change in the y coordinate since the last call.
	 * @param CursorType The type of cursor that caused the movement.
	 */
	virtual bool OnCursorMove(float x, float y, IInput::ECursorType CursorType)
	{
		return false;
	}

	/**
	 * Called on a input event.
	 * @param Event The input event.
	 */
	virtual bool OnInput(const IInput::CEvent &Event)
	{
		return false;
	}

	/**
	 * Called with all current touch finger states.
	 *
	 * @param vTouchFingerStates The touch finger states to be handled. The component may remove
	 * fingers from the vector which following components in the input order should not handle.
	 * A component that returns `true` must clear the vector.
	 *
	 * @return `true` if the component used the touch events, `false` otherwise.
	 */
	virtual bool OnTouchState(std::vector<IInput::CTouchFingerState> &vTouchFingerStates)
	{
		return false;
	}
};

// 主线程直接发布唤醒位。组件可在注册前请求运行，调度表扩容也不移动已经绑定的字。
class CComponentActivity
{
	uint64_t *m_pReady = nullptr;
	uint64_t m_Bit = 0;
	bool m_Requested = false;

public:
	CComponentActivity() = default;
	CComponentActivity(const CComponentActivity &) = delete;
	CComponentActivity &operator=(const CComponentActivity &) = delete;

	void Bind(uint64_t &Ready, uint64_t Bit)
	{
		m_pReady = &Ready;
		m_Bit = Bit;
		Set(m_Requested);
	}

	void Set(bool Active)
	{
		m_Requested = Active;
		if(!m_pReady)
			return;
		if(Active)
			*m_pReady |= m_Bit;
		else
			*m_pReady &= ~m_Bit;
	}
};

class COnDemandComponent : public CComponent
{
	friend class CComponentDispatch;
	CComponentActivity m_RenderActivity;

protected:
	void SetRenderActive(bool Active) { m_RenderActivity.Set(Active); }
};

class COnDemandUpdateComponent : public CComponent
{
	friend class CComponentDispatch;
	mutable CComponentActivity m_UpdateActivity;
	CCompletionSignal m_UpdateSignal;

public:
	// 允许前序组件唤醒后续服务，由服务完成清理后自行休眠。
	void RequestUpdate() const { SetUpdateActive(true); }

protected:
	void SetUpdateActive(bool Active) const { m_UpdateActivity.Set(Active); }
	// 未注册到调度表时信号为空，独立使用者仍可主动轮询。
	const CCompletionSignal &UpdateSignal() const { return m_UpdateSignal; }
};

#endif
