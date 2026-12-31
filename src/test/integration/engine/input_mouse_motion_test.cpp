#include <base/detect.h>

#include <engine/client/input_mouse_motion.h>

#include <SDL3/SDL_init.h>
#include <gtest/gtest.h>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>

#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include <memory>
#endif

namespace
{
	class CSdlMouseMotionTest : public testing::Test
	{
		bool m_Initialized = false;
		bool m_Original = false;

	protected:
		void SetUp() override
		{
			ASSERT_EQ(SDL_WasInit(SDL_INIT_EVENTS), 0u);
			m_Initialized = SDL_InitSubSystem(SDL_INIT_EVENTS);
			ASSERT_TRUE(m_Initialized) << SDL_GetError();
			m_Original = SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION);
		}

		void TearDown() override
		{
			if(m_Initialized)
			{
				SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, m_Original);
				SDL_QuitSubSystem(SDL_INIT_EVENTS);
			}
		}
	};
}

TEST_F(CSdlMouseMotionTest, RestoresOnlyMotionAndPreservesButtonAndWheelOrder)
{
	SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, true);
	CSdlMouseMotionQueue Queue;
	Queue.UseRelativeState();
	Queue.UseRelativeState();
	EXPECT_FALSE(SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION));
	constexpr SDL_EventType aTypes[] = {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_MOUSE_BUTTON_UP};
	for(auto Type : aTypes)
	{
		EXPECT_TRUE(SDL_EventEnabled(Type));
		SDL_Event Event{};
		Event.type = Type;
		ASSERT_TRUE(SDL_PushEvent(&Event));
	}
	Queue.Restore();
	Queue.Restore();
	EXPECT_TRUE(SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION));
	for(auto Type : aTypes)
	{
		SDL_Event Event{};
		ASSERT_EQ(SDL_PeepEvents(&Event, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_WHEEL), 1);
		EXPECT_EQ(Event.type, Type);
	}
}

TEST_F(CSdlMouseMotionTest, KeepsExternallyDisabledMotionDisabled)
{
	SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, false);
	{
		CSdlMouseMotionQueue Queue;
		Queue.UseRelativeState();
		Queue.Restore();
		Queue.UseRelativeState();
	}
	EXPECT_FALSE(SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION));
}

TEST_F(CSdlMouseMotionTest, RestoresOnShutdownWhileGrabbed)
{
	SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, true);
	{
		CSdlMouseMotionQueue Queue;
		Queue.UseRelativeState();
		EXPECT_FALSE(SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION));
	}
	EXPECT_TRUE(SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION));
}

#if defined(CONF_FAMILY_WINDOWS)
TEST_F(CSdlMouseMotionTest, MotionStillAccumulatesOnceWithoutQueueEntries)
{
	ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_VIDEO)) << SDL_GetError();
	struct CVideoGuard
	{
		~CVideoGuard() { SDL_QuitSubSystem(SDL_INIT_VIDEO); }
	} Guard;
	if(SDL_strcmp(SDL_GetCurrentVideoDriver(), "windows") != 0)
		GTEST_SKIP() << "需要 SDL Windows 视频驱动";

	// 同步消息只发给隐藏的测试窗口，不移动桌面鼠标，也不依赖前台焦点。
	std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> pWindow(
		SDL_CreateWindow("mouse", 512, 512, SDL_WINDOW_HIDDEN), SDL_DestroyWindow);
	ASSERT_NE(pWindow, nullptr) << SDL_GetError();
	const auto Window = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(pWindow.get()), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
	ASSERT_NE(Window, nullptr);
	const auto Move = [Window](int X, int Y) {
		SendMessageW(Window, WM_MOUSEMOVE, 0, MAKELPARAM(X, Y));
	};
	SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, true);
	Move(250, 250);
	Move(256, 256);
	SDL_GetRelativeMouseState(nullptr, nullptr);
	ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));

	CSdlMouseMotionQueue Queue;
	Queue.UseRelativeState();
	Move(257, 256);
	Move(260, 254);
	Move(255, 257);
	EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
	float X, Y;
	SDL_GetRelativeMouseState(&X, &Y);
	EXPECT_FLOAT_EQ(X, -1.0f);
	EXPECT_FLOAT_EQ(Y, 1.0f);
	SDL_GetRelativeMouseState(&X, &Y);
	EXPECT_FLOAT_EQ(X, 0.0f);
	EXPECT_FLOAT_EQ(Y, 0.0f);
	Queue.Restore();
	Move(256, 256);
	EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
}
#endif

TEST(ActionMotion, OutAndBackFlickKeepsTheDirectionAtEachPress)
{
	CSdlActionMotion Path;
	Path.Begin(true);
	IInput::CEvent aEvents[3]{};
	aEvents[0].m_Flags = aEvents[1].m_Flags = IInput::FLAG_PRESS;
	aEvents[2].m_Flags = IInput::FLAG_RELEASE;
	Path.Motion(25.5f, 5.0f);
	Path.Attach(aEvents[0]);
	Path.Motion(-30.5f, -12.0f);
	Path.Attach(aEvents[1]);
	Path.Motion(5.0f, 7.0f);
	Path.Attach(aEvents[2]);
	Path.Confirm(vec2(0, 0), aEvents);
	ASSERT_TRUE(aEvents[0].m_HasMouseSample);
	EXPECT_EQ(aEvents[0].m_MouseAtEvent, vec2(25.5f, 5.0f));
	ASSERT_TRUE(aEvents[1].m_HasMouseSample);
	EXPECT_EQ(aEvents[1].m_MouseAtEvent, vec2(-5, -7));
	ASSERT_TRUE(aEvents[2].m_HasMouseSample);
	EXPECT_EQ(aEvents[2].m_MouseAtEvent, vec2(0, 0));
}

TEST(ActionMotion, ReleaseOnlySwitchCanBeCancelledWithoutLosingTheRelease)
{
	CSdlActionMotion Path;
	Path.Begin(true);
	IInput::CEvent aEvents[1]{};
	aEvents[0].m_Flags = IInput::FLAG_RELEASE;
	Path.Motion(-5, 12);
	Path.Attach(aEvents[0]);
	ASSERT_TRUE(aEvents[0].m_HasMouseSample);
	EXPECT_EQ(aEvents[0].m_MouseAtEvent, vec2(-5, 12));
	Path.Confirm(vec2(40, 5), aEvents);
	EXPECT_FALSE(aEvents[0].m_HasMouseSample);
	EXPECT_EQ(aEvents[0].m_Flags, IInput::FLAG_RELEASE);
}

TEST(ActionMotion, RelativeStateMismatchAndFocusResetDiscardOnlyMouseSamples)
{
	CSdlActionMotion Path;
	IInput::CEvent aEvents[2]{};
	aEvents[0].m_Flags = IInput::FLAG_PRESS;
	aEvents[1].m_Flags = IInput::FLAG_PRESS | IInput::FLAG_REPEAT;
	Path.Begin(true);
	Path.Motion(1, -2);
	Path.Attach(aEvents[0]);
	Path.Attach(aEvents[1]);
	EXPECT_FALSE(aEvents[1].m_HasMouseSample);
	Path.Confirm(vec2(4, -2), aEvents);
	EXPECT_FALSE(aEvents[0].m_HasMouseSample);
	EXPECT_EQ(aEvents[0].m_Flags, IInput::FLAG_PRESS);
	Path.Begin(true);
	Path.Attach(aEvents[0]);
	EXPECT_EQ(aEvents[0].m_MouseAtEvent, vec2(0, 0));
	Path.Cancel(aEvents);
	EXPECT_FALSE(aEvents[0].m_HasMouseSample);
	Path.Attach(aEvents[0]);
	EXPECT_FALSE(aEvents[0].m_HasMouseSample);
}

TEST(ActionMotion, ConsecutiveReportsResolveOneWindowAndKeepEachPressAtItsOwnPosition)
{
	CSdlActionMotion Path;
	Path.Begin(true);
	IInput::CEvent aEvents[3]{};
	aEvents[0].m_Flags = IInput::FLAG_PRESS;
	aEvents[1].m_Flags = IInput::FLAG_PRESS | IInput::FLAG_REPEAT;
	aEvents[2].m_Flags = IInput::FLAG_PRESS | IInput::FLAG_RELEASE;
	SDL_MouseMotionEvent Motion{};
	Motion.windowID = 7;
	Motion.xrel = 0.25f;
	Motion.yrel = -0.5f;
	int Lookups = 0;
	SDL_WindowID Window = 7;
	const auto ReadWindow = [&] {
		++Lookups;
		return Window;
	};
	for(int i = 0; i < 256; ++i)
		Path.Motion(Motion, ReadWindow);
	EXPECT_EQ(Lookups, 1);
	Path.EndMotionRun();
	Path.Attach(aEvents[0]);
	Path.Attach(aEvents[1]);

	Window = 9;
	Path.Motion(Motion, ReadWindow);
	Motion.windowID = Window;
	Motion.xrel = -70.0f;
	Motion.yrel = 129.25f;
	Path.Motion(Motion, ReadWindow);
	EXPECT_EQ(Lookups, 2);
	Path.EndMotionRun();
	Path.Attach(aEvents[2]);
	Path.Confirm(vec2(-6, 1.25f), aEvents);
	ASSERT_TRUE(aEvents[0].m_HasMouseSample);
	EXPECT_EQ(aEvents[0].m_MouseAtEvent, vec2(64, -128));
	EXPECT_FALSE(aEvents[1].m_HasMouseSample);
	ASSERT_TRUE(aEvents[2].m_HasMouseSample);
	EXPECT_EQ(aEvents[2].m_MouseAtEvent, vec2(-6, 1.25f));
}

TEST(ActionMotion, FocusResetDropsCachedWindowAndIgnoresMovementUntilNextBegin)
{
	CSdlActionMotion Path;
	IInput::CEvent aEvents[2]{};
	aEvents[0].m_Flags = aEvents[1].m_Flags = IInput::FLAG_PRESS;
	SDL_MouseMotionEvent Motion{};
	Motion.windowID = 5;
	Motion.xrel = 1;
	Motion.yrel = -2;
	int Lookups = 0;
	const auto ReadWindow = [&] {
		++Lookups;
		return Motion.windowID;
	};
	Path.Begin(true);
	Path.Motion(Motion, ReadWindow);
	Path.Attach(aEvents[0]);
	Path.Cancel(aEvents);
	Motion.windowID = 8;
	Path.Motion(Motion, ReadWindow);
	EXPECT_EQ(Lookups, 1);
	EXPECT_FALSE(aEvents[0].m_HasMouseSample);
	Path.Begin(true);
	Path.Motion(Motion, ReadWindow);
	Path.Attach(aEvents[1]);
	Path.Confirm(vec2(1, -2), aEvents);
	EXPECT_EQ(Lookups, 2);
	ASSERT_TRUE(aEvents[1].m_HasMouseSample);
	EXPECT_EQ(aEvents[1].m_MouseAtEvent, vec2(1, -2));
}
