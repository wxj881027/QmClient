#include <base/system.h>

#include <engine/gfx/image_loader.h>
#include <engine/image.h>
#include <engine/keys.h>

#include <game/client/components/qmclient/bind_key_guide.h>
#include <game/client/components/qmclient/bind_keyboard_2d.h>
#include <game/client/components/qmclient/bind_keyboard_2d_keycap.h>
#include <game/client/components/qmclient/bind_switch_sound.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/support/qm_anim_test_helpers.h>
#include <test/test.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <string>
#include <string_view>

TEST(Keyboard2DModelTest, ShippedKeycapAtlasLoadsWithTransparencyAndWithoutPngliteWarnings)
{
	using namespace qm_bind_studio;
	const std::string Path = TestSourcePath("data/qmclient/ui/bind_keycaps.png");
	CImageInfo Image;
	int Incompatible = -1;
	ASSERT_TRUE(CImageLoader::LoadPng(io_open(Path.c_str(), IOFLAG_READ), Path.c_str(), Image, Incompatible));
	EXPECT_EQ(Incompatible, 0);
	EXPECT_EQ(Image.m_Format, CImageInfo::FORMAT_RGBA);
	EXPECT_EQ(Image.m_Width, KEYCAP_COLUMNS * KEYCAP_TILE);
	EXPECT_EQ(Image.m_Height, KEYCAP_ROWS * KEYCAP_TILE);
	Image.Free();
}

TEST(BindSwitchSoundTest, SynthesizedSwitchAudioProducesValidNonSilentPcmFrames)
{
	const auto vAlpha = qm_bind_studio::SynthesizeSwitchClickPcm(qm_bind_studio::ESwitchSoundVariant::ALPHA, 48000);
	const auto vMod = qm_bind_studio::SynthesizeSwitchClickPcm(qm_bind_studio::ESwitchSoundVariant::MODIFIER, 48000);
	const auto vSpace = qm_bind_studio::SynthesizeSwitchClickPcm(qm_bind_studio::ESwitchSoundVariant::SPACE_THOCK, 48000);
	const auto vMouse = qm_bind_studio::SynthesizeSwitchClickPcm(qm_bind_studio::ESwitchSoundVariant::MOUSE_MICROSWITCH, 48000);
	EXPECT_GT(vAlpha.size(), 1000u);
	EXPECT_EQ(vAlpha.size(), vMod.size());
	EXPECT_EQ(vAlpha.size(), vSpace.size());
	EXPECT_GT(vMouse.size(), 500u);

	int MaxAmp = 0;
	for(const int16_t S : vSpace)
		MaxAmp = std::max(MaxAmp, std::abs(static_cast<int>(S)));
	EXPECT_GT(MaxAmp, 2000);
	EXPECT_NE(vAlpha, vSpace);

	int MouseMaxAmp = 0;
	for(const int16_t S : vMouse)
		MouseMaxAmp = std::max(MouseMaxAmp, std::abs(static_cast<int>(S)));
	EXPECT_GT(MouseMaxAmp, 1500);
}

TEST(BindSwitchSoundTest, FirstClickRegistersOnlyItsVariantAndReleaseForgetsAllIds)
{
	using namespace qm_bind_studio;
	CSwitchSoundCache Cache;
	int Registered = 0;
	const auto Expected = SynthesizeSwitchClickPcm(ESwitchSoundVariant::SPACE_THOCK);
	const auto Register = [&](std::span<const int16_t> Pcm, const char *pName) {
		EXPECT_STREQ(pName, "qm_bind_space");
		EXPECT_TRUE(std::equal(Pcm.begin(), Pcm.end(), Expected.begin(), Expected.end()));
		return Registered++;
	};
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::SPACE_THOCK, Register), 0);
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::SPACE_THOCK, Register), 0);
	EXPECT_EQ(Registered, 1);
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{-1, -1, 0, -1}));
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::SPACE_THOCK, Register), 1);
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{-1, -1, 1, -1}));
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{-1, -1, -1, -1}));
}

TEST(BindSwitchSoundTest, UnavailableVariantUsesAlphaThenRetriesWithoutLosingItsPcm)
{
	using namespace qm_bind_studio;
	CSwitchSoundCache Cache;
	bool Full = true;
	int Calls = 0;
	const int16_t *pPending = nullptr;
	const auto Register = [&](std::span<const int16_t> Pcm, const char *pName) {
		++Calls;
		if(std::string_view(pName) == "qm_bind_alpha")
			return 11;
		EXPECT_STREQ(pName, "qm_bind_mouse");
		if(!pPending)
			pPending = Pcm.data();
		EXPECT_EQ(Pcm.data(), pPending);
		return Full ? -1 : 24;
	};
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::ALPHA, Register), 11);
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::MOUSE_MICROSWITCH, Register), 11);
	Full = false;
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::MOUSE_MICROSWITCH, Register), 24);
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::MOUSE_MICROSWITCH, Register), 24);
	EXPECT_EQ(Calls, 3);
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{11, -1, -1, 24}));
}

TEST(BindSwitchSoundTest, PreparationSkipsLoadedVariantsAndPublishesUnchangedPcmOnce)
{
	using namespace qm_bind_studio;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	CSwitchSoundCache Cache;
	int Registrations = 0;
	const auto Register = [&](std::span<const int16_t> Pcm, const char *pName) {
		if(Registrations == 1)
		{
			EXPECT_STREQ(pName, "qm_bind_space");
			const auto Expected = SynthesizeSwitchClickPcm(ESwitchSoundVariant::SPACE_THOCK);
			EXPECT_TRUE(std::equal(Pcm.begin(), Pcm.end(), Expected.begin(), Expected.end()));
		}
		return ++Registrations;
	};
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::ALPHA, Register), 1);
	std::shared_ptr<CSwitchSoundPreparation> pJob;
	const auto Submit = [&](const auto &pNew) {
		EXPECT_FALSE(pJob);
		pJob = pNew;
		return Pool.TryAdd(pNew);
	};
	Cache.Prepare(Submit);
	Cache.Prepare(Submit);
	ASSERT_NE(pJob, nullptr);
	ASSERT_TRUE(WaitForJobDone(*pJob));
	EXPECT_EQ(Registrations, 1);
	EXPECT_TRUE(pJob->Take(static_cast<size_t>(ESwitchSoundVariant::ALPHA)).empty());
	EXPECT_EQ(pJob->Take(static_cast<size_t>(ESwitchSoundVariant::MODIFIER)), SynthesizeSwitchClickPcm(ESwitchSoundVariant::MODIFIER));
	EXPECT_TRUE(pJob->Take(static_cast<size_t>(ESwitchSoundVariant::MODIFIER)).empty());
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::SPACE_THOCK, Register), 2);
	EXPECT_TRUE(pJob->Take(static_cast<size_t>(ESwitchSoundVariant::SPACE_THOCK)).empty());
	Cache.CancelPreparation();
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::SPACE_THOCK, Register), 2);
	EXPECT_EQ(Registrations, 2);
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{1, -1, 2, -1}));
}

TEST(BindSwitchSoundTest, ClickBeforeDispatchTakesOnlyItsVariantWithoutWaiting)
{
	using namespace qm_bind_studio;
	CSwitchSoundCache Cache;
	std::shared_ptr<CSwitchSoundPreparation> pJob;
	Cache.Prepare([&](const auto &pNew) {
		pJob = pNew;
		return true;
	});
	ASSERT_NE(pJob, nullptr);
	const auto Register = [](std::span<const int16_t> Pcm, const char *pName) {
		EXPECT_STREQ(pName, "qm_bind_mouse");
		const auto Expected = SynthesizeSwitchClickPcm(ESwitchSoundVariant::MOUSE_MICROSWITCH);
		EXPECT_TRUE(std::equal(Pcm.begin(), Pcm.end(), Expected.begin(), Expected.end()));
		return 12;
	};
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::MOUSE_MICROSWITCH, Register), 12);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobDone(*pJob));
	EXPECT_TRUE(pJob->Take(static_cast<size_t>(ESwitchSoundVariant::MOUSE_MICROSWITCH)).empty());
	EXPECT_EQ(pJob->Take(static_cast<size_t>(ESwitchSoundVariant::ALPHA)), SynthesizeSwitchClickPcm(ESwitchSoundVariant::ALPHA));
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{-1, -1, -1, 12}));
}

TEST(BindSwitchSoundTest, FirstClicksRacingPreparationRegisterEachWaveformExactlyOnce)
{
	using namespace qm_bind_studio;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	CSwitchSoundCache Cache;
	std::shared_ptr<CSwitchSoundPreparation> pJob;
	Cache.Prepare([&](const auto &pNew) {
		pJob = pNew;
		return Pool.TryAdd(pNew);
	});
	ASSERT_NE(pJob, nullptr);

	constexpr std::array aVariants{ESwitchSoundVariant::ALPHA, ESwitchSoundVariant::MODIFIER, ESwitchSoundVariant::SPACE_THOCK, ESwitchSoundVariant::MOUSE_MICROSWITCH};
	int Calls = 0;
	for(const auto Variant : aVariants)
	{
		const auto Register = [&](std::span<const int16_t> Pcm, const char *) {
			const auto Expected = SynthesizeSwitchClickPcm(Variant);
			EXPECT_TRUE(std::equal(Pcm.begin(), Pcm.end(), Expected.begin(), Expected.end()));
			return ++Calls;
		};
		const int Id = Cache.Resolve(Variant, Register);
		ASSERT_GT(Id, 0);
		EXPECT_EQ(Cache.Resolve(Variant, Register), Id);
	}
	EXPECT_EQ(Calls, 4);
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
	Cache.CancelPreparation();
	Cache.Prepare([](const auto &) {
		ADD_FAILURE() << "All variants are already registered";
		return false;
	});
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{1, 2, 3, 4}));
}

TEST(BindSwitchSoundTest, RejectedPreparationFallsBackAndReopeningDetachesCancelledWork)
{
	using namespace qm_bind_studio;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	Pool.Shutdown();
	CSwitchSoundCache Cache;
	std::shared_ptr<CSwitchSoundPreparation> pRejected;
	Cache.Prepare([&](const auto &pJob) {
		pRejected = pJob;
		return Pool.TryAdd(pJob);
	});
	ASSERT_NE(pRejected, nullptr);
	ASSERT_EQ(pRejected->State(), IJob::STATE_ABORTED);
	ASSERT_TRUE(pRejected->Finished());
	int Calls = 0;
	const auto Register = [&](std::span<const int16_t> Pcm, const char *) {
		EXPECT_FALSE(Pcm.empty());
		return ++Calls;
	};
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::MODIFIER, Register), 1);
	std::shared_ptr<CSwitchSoundPreparation> pCancelled;
	Cache.Prepare([&](const auto &pJob) {
		pCancelled = pJob;
		return true;
	});
	ASSERT_NE(pCancelled, nullptr);
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{-1, 1, -1, -1}));
	EXPECT_EQ(pCancelled->State(), IJob::STATE_ABORTED);
	std::shared_ptr<CSwitchSoundPreparation> pCurrent;
	Cache.Prepare([&](const auto &pJob) {
		pCurrent = pJob;
		return true;
	});
	ASSERT_NE(pCurrent, nullptr);
	ASSERT_NE(pCurrent, pCancelled);
	pCancelled->Run();
	EXPECT_TRUE(pCancelled->Take(static_cast<size_t>(ESwitchSoundVariant::ALPHA)).empty());
	pCurrent->Run();
	EXPECT_EQ(Cache.Resolve(ESwitchSoundVariant::MODIFIER, Register), 2);
	EXPECT_EQ(Cache.Release(), (std::array<int, 4>{-1, 2, -1, -1}));
}

TEST(Keyboard2DModelTest, EachLayoutHitTestsItsRenderedKeysAndMouseButtons)
{
	using namespace qm_bind_studio;
	const CUIRect Screen{0, 0, 1066.67f, 600};
	const auto Layout = LayoutWorkspace2D(Screen, ResolveBindStudioMetrics(Screen.w).m_UiScale);
	for(int Id = 0; Id < static_cast<int>(EKeyboardModelId::NUM_MODELS); ++Id)
	{
		const auto Model = qm_bind_studio::BuildKeyboardModelSpec(static_cast<EKeyboardModelId>(Id));
		const SKeyboard2D Keyboard(Model, Layout);
		int MouseKeys = 0;
		int Keys = 0;
		Keyboard.ForEachKey([&](int Key, const CUIRect &Rect, const char *) {
			const auto Tile = KeycapImage(Key);
			EXPECT_GE(Tile.m_Solid, 0);
			EXPECT_GE(Tile.m_Outline, 0);
			EXPECT_NE(Tile.m_Solid, Tile.m_Outline);
			EXPECT_EQ(Keyboard.KeyAt(Rect.Center().x, Rect.Center().y), Key);
			if(Key >= KEY_MOUSE_1)
				++MouseKeys;
			else
				++Keys;
		});
		EXPECT_EQ(MouseKeys, 7);
		EXPECT_EQ(Keys, static_cast<int>(Model.m_vKeys.size()));
		for(const auto &Outside : {Layout.m_Inspector, Layout.m_Cfg, Layout.m_Models})
			EXPECT_EQ(Keyboard.KeyAt(Outside.Center().x, Outside.Center().y), KEY_UNKNOWN);
	}
}

TEST(Keyboard2DModelTest, HoverAndLockUseTheProjectedKeysAcrossAllLayouts)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	CScopedQmFullMotion FullMotion;
	g_Config.m_QmUiMotionLevel = 0;
	CUiV2AnimationRuntime Anim;
	const CUIRect Screen{40, 12, 1066.67f, 600};
	const auto Layout = LayoutWorkspace2D(Screen, ResolveBindStudioMetrics(Screen.w).m_UiScale);
	for(int Id = 0; Id < static_cast<int>(EKeyboardModelId::NUM_MODELS); ++Id)
	{
		const auto Model = qm_bind_studio::BuildKeyboardModelSpec(static_cast<EKeyboardModelId>(Id));
		const SKeyboard2D Keyboard(Model, Layout);
		Keyboard.ForEachKey([&](int Key, const CUIRect &Rect, const char *) {
			if(Key == KEY_UNKNOWN)
				return;
			SKeyboard2DPointer Input;
			const vec2 Mouse = Rect.Center() + vec2(0.15f * Rect.w, -0.20f * Rect.h);
			EXPECT_EQ(Input.Track(Anim, Keyboard, Mouse, EPhase::HOVER), Key);
			EXPECT_TRUE(Input.m_CloseUp);
			const auto Camera = Input.Camera(Keyboard.m_Layout);
			EXPECT_TRUE(Camera.Active());
			EXPECT_NEAR(length(Camera.Project(Mouse) - Mouse), 0.0f, 0.001f);
			Input.Update(Input.Track(Anim, Keyboard, Mouse, EPhase::PRESS), false, EPhase::PRESS);
			const auto Result = Input.Update(Input.Track(Anim, Keyboard, Mouse, EPhase::RELEASE), false, EPhase::RELEASE);
			EXPECT_TRUE(Result.m_Clicked);
			EXPECT_EQ(Result.m_Focus, Key);
			EXPECT_EQ(Input.Track(Anim, Keyboard, Layout.m_Inspector.Center(), EPhase::HOVER), KEY_UNKNOWN);
			EXPECT_TRUE(Input.m_CloseUp);
		});
	}
}

TEST(Keyboard2DModelTest, NeighborHoverDoesNotMoveTheCameraAndThePanelPreservesALockedCloseUp)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	const auto Layout = LayoutWorkspace2D({0, 0, 1066, 600}, 1.0f);
	const auto Model = qm_bind_studio::BuildKeyboardModelSpec(qm_bind_studio::EKeyboardModelId::FULL_104);
	const SKeyboard2D Keyboard(Model, Layout);
	CScopedQmFullMotion FullMotion;
	CUiV2AnimationRuntime Anim;
	SKeyboard2DPointer Input;
	const auto Move = [&](vec2 Mouse, EPhase Phase = EPhase::HOVER) {
		const int Hit = Input.Track(Anim, Keyboard, Mouse, Phase);
		return Input.Update(Hit, !Keyboard.CanPick(Mouse), Phase);
	};

	const vec2 Start = Keyboard.KeyBounds(KEY_F).Center();
	EXPECT_EQ(Move(Start).m_Focus, KEY_F);
	AdvanceQmAnimFor(Anim, 0.6f);
	EXPECT_EQ(Move(Start).m_Focus, KEY_F);
	const auto Camera = Input.Camera(Keyboard.m_Layout);
	ASSERT_TRUE(Camera.Active());
	const vec2 Next = Camera.Project(Keyboard.KeyBounds(KEY_G).Center());
	const vec2 Gap = Camera.Project((Start + Keyboard.KeyBounds(KEY_G).Center()) * 0.5f);
	EXPECT_EQ(Move(Gap).m_Focus, KEY_UNKNOWN);
	EXPECT_TRUE(Input.m_CloseUp);
	EXPECT_EQ(Move(Next).m_Focus, KEY_G);
	EXPECT_EQ(Input.Camera(Keyboard.m_Layout).m_Pivot, Camera.m_Pivot);
	Move(Next, EPhase::PRESS);
	EXPECT_TRUE(Move(Next, EPhase::RELEASE).m_Clicked);
	const vec2 Other = Camera.Project(Keyboard.KeyBounds(KEY_H).Center());
	EXPECT_EQ(Move(Other).m_Focus, KEY_UNKNOWN);
	Move(Other, EPhase::PRESS);
	EXPECT_EQ(Move(Other, EPhase::RELEASE).m_Focus, KEY_H);
	Move(Layout.m_Inspector.Center());
	EXPECT_TRUE(Input.Locked());
	EXPECT_TRUE(Input.m_CloseUp);
	EXPECT_EQ(Input.Camera(Keyboard.m_Layout).m_Pivot, Camera.m_Pivot);
	EXPECT_EQ(Move(Next).m_Focus, KEY_UNKNOWN);
	EXPECT_TRUE(Input.Locked());
	EXPECT_EQ(Move(Next, EPhase::PRESS).m_Focus, KEY_UNKNOWN);
	EXPECT_EQ(Move(Next, EPhase::RELEASE).m_Focus, KEY_G);
	Move(Layout.m_Inspector.Center());
	EXPECT_TRUE(Input.m_CloseUp);
}

TEST(Keyboard2DModelTest, ClickDuringAPanKeepsTheDisplayedKeyUntilRelease)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	CScopedQmFullMotion FullMotion;
	CUiV2AnimationRuntime Anim;
	const auto Layout = LayoutWorkspace2D({0, 0, 1066, 600}, 1.0f);
	const auto Model = qm_bind_studio::BuildKeyboardModelSpec(qm_bind_studio::EKeyboardModelId::FULL_104);
	const SKeyboard2D Keyboard(Model, Layout);
	SKeyboard2DPointer Input;
	const auto Move = [&](vec2 Mouse, EPhase Phase) {
		const int Hit = Input.Track(Anim, Keyboard, Mouse, Phase);
		return Input.Update(Hit, false, Phase);
	};

	const vec2 Start = Keyboard.KeyBounds(KEY_F).Center();
	ASSERT_EQ(Move(Start, EPhase::HOVER).m_Focus, KEY_F);
	AdvanceQmAnimFor(Anim, 0.6f);
	Move(Start, EPhase::HOVER);
	const auto Camera = Input.Camera(Keyboard.m_Layout);
	const vec2 Mouse = Camera.Project(Keyboard.KeyBounds(KEY_J).Center());
	ASSERT_EQ(Move(Mouse, EPhase::HOVER).m_Focus, KEY_J);
	Anim.Advance(1.0f / 60.0f);
	EXPECT_EQ(Move(Mouse, EPhase::PRESS).m_Focus, KEY_J);
	AdvanceQmAnimFor(Anim, 0.3f);
	Move(Mouse, EPhase::DRAG);
	EXPECT_EQ(Input.Camera(Keyboard.m_Layout).m_Pivot, Camera.m_Pivot);
	const auto Result = Move(Mouse, EPhase::RELEASE);
	EXPECT_TRUE(Result.m_Clicked);
	EXPECT_EQ(Result.m_Focus, KEY_J);
	EXPECT_TRUE(Input.Locked());
}

TEST(Keyboard2DModelTest, PhysicalSelectionSkipsTypingShortcutsAndKeyRepeat)
{
	qm_bind_studio::SKeyboard2DPointer Pointer;
	const auto Accept = [&](int Key, int Flags, bool Blocked = false) {
		IInput::CEvent Event{};
		Event.m_Key = Key;
		Event.m_Flags = Flags;
		return Pointer.AcceptKey(Event, Key == KEY_LCTRL, Blocked);
	};

	EXPECT_TRUE(Accept(KEY_J, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_J, IInput::FLAG_PRESS | IInput::FLAG_REPEAT));
	EXPECT_FALSE(Accept(KEY_J, IInput::FLAG_RELEASE));
	EXPECT_FALSE(Accept(KEY_J, IInput::FLAG_PRESS, true));
	EXPECT_FALSE(Accept(KEY_MOUSE_1, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_LCTRL, IInput::FLAG_PRESS));
	EXPECT_TRUE(Accept(KEY_LCTRL, IInput::FLAG_RELEASE));
	EXPECT_FALSE(Accept(KEY_LCTRL, IInput::FLAG_PRESS));
	EXPECT_TRUE(Accept(KEY_A, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_LCTRL, IInput::FLAG_RELEASE));
	EXPECT_FALSE(Accept(KEY_LCTRL, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_Z, IInput::FLAG_PRESS, true));
	EXPECT_FALSE(Accept(KEY_LCTRL, IInput::FLAG_RELEASE));
}

TEST(Keyboard2DModelTest, ConfirmedSelectionIgnoresScreenshotKeysUntilBackgroundClick)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	SKeyboard2DPointer Input;
	const auto Accept = [&](int Key, int Flags) {
		IInput::CEvent Event{};
		Event.m_Key = Key;
		Event.m_Flags = Flags;
		return Input.AcceptKey(Event, Key == KEY_LSHIFT || Key == KEY_LGUI, false);
	};

	ASSERT_TRUE(Accept(KEY_T, IInput::FLAG_PRESS));
	Input.LockKey(KEY_T);
	EXPECT_FALSE(Accept(KEY_LSHIFT, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_LSHIFT, IInput::FLAG_RELEASE));
	EXPECT_FALSE(Accept(KEY_LGUI, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_LSHIFT, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_S, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_S, IInput::FLAG_RELEASE));
	EXPECT_FALSE(Accept(KEY_LSHIFT, IInput::FLAG_RELEASE));
	EXPECT_FALSE(Accept(KEY_LGUI, IInput::FLAG_RELEASE));
	EXPECT_FALSE(Accept(KEY_PRINTSCREEN, IInput::FLAG_PRESS));
	EXPECT_TRUE(Input.Locked());

	Input.Update(KEY_Y, false, EPhase::PRESS);
	ASSERT_EQ(Input.Update(KEY_Y, false, EPhase::RELEASE).m_Focus, KEY_Y);
	EXPECT_FALSE(Accept(KEY_T, IInput::FLAG_PRESS));
	EXPECT_FALSE(Accept(KEY_LSHIFT, IInput::FLAG_PRESS));
	Input.Update(KEY_UNKNOWN, false, EPhase::PRESS);
	Input.Update(KEY_UNKNOWN, false, EPhase::RELEASE);
	EXPECT_FALSE(Accept(KEY_LSHIFT, IInput::FLAG_RELEASE));
	EXPECT_TRUE(Accept(KEY_T, IInput::FLAG_PRESS));
}

TEST(Keyboard2DModelTest, PhysicalKeyKeepsItsCloseUpAcrossThePanelUntilBackgroundClick)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	CScopedQmFullMotion FullMotion;
	g_Config.m_QmUiMotionLevel = 0;
	CUiV2AnimationRuntime Anim;
	SKeyboard2DPointer Input;
	const auto Layout = LayoutWorkspace2D({0, 0, 1066, 600}, 1.0f);
	const auto Model = BuildKeyboardModelSpec(EKeyboardModelId::FULL_104);
	const SKeyboard2D Keyboard(Model, Layout);
	const auto Move = [&](vec2 Mouse, EPhase Phase = EPhase::HOVER) {
		const int Hit = Input.Track(Anim, Keyboard, Mouse, Phase);
		return Input.Update(Hit, !Keyboard.CanPick(Mouse), Phase).m_Focus;
	};

	const vec2 First = Keyboard.KeyBounds(KEY_A).Center();
	const vec2 Next = Keyboard.KeyBounds(KEY_KP_5).Center();
	ASSERT_EQ(Move(First), KEY_A);
	ASSERT_GT(Input.Camera(Keyboard.m_Layout).Project(Next).x, Layout.m_Inspector.x);
	Input.LockKey(KEY_KP_5);
	EXPECT_EQ(Move(First), KEY_UNKNOWN);
	EXPECT_TRUE(Input.Locked());
	const auto Camera = Input.Camera(Keyboard.m_Layout);
	EXPECT_NEAR(length(Camera.Project(Next) - Next), 0.0f, 0.001f);
	EXPECT_EQ(Move(Layout.m_Inspector.Center()), KEY_UNKNOWN);
	EXPECT_TRUE(Input.Locked());
	EXPECT_TRUE(Input.m_CloseUp);
	const vec2 Adjacent = Camera.Project(Keyboard.KeyBounds(KEY_KP_4).Center());
	EXPECT_EQ(Move(Adjacent), KEY_UNKNOWN);
	EXPECT_TRUE(Input.Locked());
	for(const vec2 Point : {Layout.m_Inspector.Center(), Layout.m_Models.Center()})
	{
		Move(Point, EPhase::PRESS);
		EXPECT_EQ(Move(Point, EPhase::RELEASE), KEY_UNKNOWN);
		EXPECT_TRUE(Input.Locked());
	}
	const vec2 Background = Layout.m_Canvas.TopLeft() + vec2(1, 1);
	Move(Background, EPhase::PRESS);
	EXPECT_EQ(Move(Background, EPhase::RELEASE), KEY_UNKNOWN);
	EXPECT_FALSE(Input.Locked());
	EXPECT_EQ(Move(Background), KEY_UNKNOWN);
	EXPECT_FALSE(Input.Camera(Keyboard.m_Layout).Active());
	EXPECT_EQ(Move(First), KEY_A);
}

TEST(Keyboard2DModelTest, DraggedPanelConsumesClicksOverKeysAndDoesNotMoveTheBoard)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	const auto Model = BuildKeyboardModelSpec(EKeyboardModelId::FULL_104);
	auto Layout = LayoutWorkspace2D({10, 20, 1066, 600}, 1.0f);
	const SKeyboard2D Before(Model, Layout);
	const vec2 Center = Before.KeyBounds(KEY_J).Center();
	SInspectorPosition Position;
	Position.Begin(Layout, Layout.Grip(1.0f).Center());
	Position.Drag(Layout, Layout.Grip(1.0f).Center() + Center - Layout.m_Inspector.Center());
	const SKeyboard2D After(Model, Layout);
	ASSERT_TRUE(After.InInspector(Center));
	EXPECT_EQ(After.KeyBounds(KEY_J).Center(), Center);
	CUiV2AnimationRuntime Anim;
	SKeyboard2DPointer Input;
	for(const auto Phase : {EPhase::PRESS, EPhase::RELEASE, EPhase::HOVER})
	{
		const int Hit = Input.Track(Anim, After, Center, Phase);
		EXPECT_EQ(Hit, KEY_UNKNOWN);
		const auto Result = Input.Update(Hit, !After.CanPick(Center), Phase);
		EXPECT_FALSE(Result.m_Clicked);
		EXPECT_EQ(Result.m_Focus, KEY_UNKNOWN);
	}
	EXPECT_FALSE(Input.Locked());
	EXPECT_FALSE(Input.m_CloseUp);
}

TEST(Keyboard2DModelTest, MissingHardwareKeyAppearsBesideTheLayoutOnlyWhileLocked)
{
	using namespace qm_bind_studio;
	const auto Model = BuildKeyboardModelSpec(EKeyboardModelId::NUMPAD_21);
	const auto Count = Model.m_vKeys.size();
	for(float X : {0.0f, 0.5f, 1.0f})
	{
		SInspectorPosition Position;
		Position.m_Relative.x = X;
		const auto Layout = LayoutWorkspace2D({20, 35, 1066, 600}, 1.0f, Position);
		const SKeyboard2D Keyboard(Model, Layout);
		EXPECT_EQ(Keyboard.TemporaryKey(KEY_KP_5, true, 1.0f).w, 0.0f);
		EXPECT_EQ(Keyboard.TemporaryKey(KEY_J, false, 1.0f).w, 0.0f);
		for(const int Key : {KEY_J, KEY_SPACE, KEY_F13})
		{
			const auto Temp = Keyboard.TemporaryKey(Key, true, 1.0f);
			ASSERT_GT(Temp.w, 0.0f);
			ASSERT_GT(Temp.h, 0.0f);
			EXPECT_NEAR(Layout.m_Canvas.Intersection(Temp).w, Temp.w, 0.001f);
			EXPECT_NEAR(Layout.m_Canvas.Intersection(Temp).h, Temp.h, 0.001f);
			for(const auto &Obstacle : {Layout.m_Inspector, Keyboard.m_Layout.m_Board, Keyboard.m_Layout.m_Mouse})
			{
				const auto Overlap = Obstacle.Intersection(Temp);
				EXPECT_FLOAT_EQ(Overlap.w * Overlap.h, 0.0f);
			}
			const SKeyboard2DCamera Camera(Keyboard.m_Layout, Temp.Center(), 0.0f);
			const auto Guide = LayoutKeyGuide(Layout.m_Canvas, Layout.m_Inspector, Camera, Temp, 1.0f);
			ASSERT_TRUE(Guide.Visible());
			EXPECT_TRUE(PointInRect(Temp, Guide.m_Anchor.x, Guide.m_Anchor.y));
			EXPECT_EQ(Keyboard.KeyAt(Temp.Center().x, Temp.Center().y), KEY_UNKNOWN);
			EXPECT_FALSE(Keyboard.CanPick(Temp.Center(), Temp));
			EXPECT_FLOAT_EQ(Keyboard.KeyBounds(Key).w, 0.0f);
		}
		EXPECT_EQ(Model.m_vKeys.size(), Count);
	}
}
