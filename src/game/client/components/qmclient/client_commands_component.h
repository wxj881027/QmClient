#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CLIENT_COMMANDS_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CLIENT_COMMANDS_COMPONENT_H

#include <base/math.h>

#include <engine/client/enums.h>
#include <engine/shared/console.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>

#include <deque>

template<typename TPickFlagCode>
void QmApplyRandomFlag(int &CountryCode, size_t FlagCount, TPickFlagCode &&PickFlagCode)
{
	if(FlagCount != 0)
		CountryCode = PickFlagCode(FlagCount);
}

// 客户端辅助指令：随机外观、旁观 ID、空救、计算器与表情循环。
class CQmClientCommands : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnMessage(int MsgType, void *pRawMsg) override;

	bool ChatDoSpecId(const char *pInput);
	void UpdateAirRescuePositions();

private:
	std::deque<vec2> m_aAirRescuePositions[NUM_DUMMIES];
	void AirRescue();
	static void ConAirRescue(IConsole::IResult *pResult, void *pUserData);

	static void ConCalc(IConsole::IResult *pResult, void *pUserData);
	static void ConRandomTee(IConsole::IResult *pResult, void *pUserData);
	static void ConchainRandomColor(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void RandomBodyColor();
	static void RandomFeetColor();
	static void RandomSkin(void *pUserData);
	static void RandomFlag(void *pUserData);

	static void ConSpecId(IConsole::IResult *pResult, void *pUserData);
	void SpecId(int ClientId);

	int m_EmoteCycle = 0;
	static void ConEmoteCycle(IConsole::IResult *pResult, void *pUserData);
};

#endif
