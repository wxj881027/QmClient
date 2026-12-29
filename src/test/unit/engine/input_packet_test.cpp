#include <engine/client/input_packet.h>
#include <engine/client/input_ring.h>

#include <generated/protocol7.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <optional>

TEST(QmInputPacket, RecoveryReencodesOnlyProtocolFlagsAndKeepsTheLocalPredictionHistory)
{
	constexpr size_t Words = sizeof(CNetObj_PlayerInput) / sizeof(int);
	constexpr size_t Flags = offsetof(CNetObj_PlayerInput, m_PlayerFlags) / sizeof(int);
	for(const bool Sixup : {false, true})
	{
		SCOPED_TRACE(Sixup);
		CInputRing<Words, 2> Ring;
		auto *pInput = Ring.WriteBuffer();
		std::array<int, Words> Local{};
		for(size_t i = 0; i < Words; ++i)
			Local[i] = static_cast<int>(i) - 3;
		Local[Flags] = PLAYERFLAG_CHATTING | PLAYERFLAG_SCOREBOARD | PLAYERFLAG_AIM | PLAYERFLAG_SPEC_CAM;
		std::copy(Local.begin(), Local.end(), pInput);
		int Submissions = 0;
		const auto Transmit = [&](int Ack, int Tick, std::span<const int> Data) {
			CPacker Packet;
			CUuidManager Uuids;
			EXPECT_TRUE(PackClientInput(Packet, Ack, Tick, Data, Sixup, Uuids));
			EXPECT_FALSE(Packet.Error());
			CUnpacker Read;
			Read.Reset(Packet.Data(), Packet.Size());
			const int MsgId = Sixup ? static_cast<int>(protocol7::NETMSG_INPUT) : NETMSG_INPUT;
			EXPECT_EQ(Read.GetInt(), (MsgId << 1) | 1);
			EXPECT_EQ(Read.GetInt(), Submissions == 0 ? 40 : -1);
			EXPECT_EQ(Read.GetInt(), 44);
			EXPECT_EQ(Read.GetInt(), static_cast<int>(sizeof(CNetObj_PlayerInput)));
			for(size_t i = 0; i < Words; ++i)
			{
				const int Expected = Sixup && i == Flags ? protocol7::PLAYERFLAG_CHATTING | protocol7::PLAYERFLAG_SCOREBOARD | protocol7::PLAYERFLAG_AIM : Local[i];
				EXPECT_EQ(Read.GetInt(), Expected);
			}
			EXPECT_FALSE(Read.Error());
			EXPECT_EQ(Read.RemainingSize(), 0);
			++Submissions;
			return std::optional<int64_t>{100 + Submissions};
		};
		Ring.Send(44, {112, 7}, 40, Words, Transmit);
		Ring.WriteBuffer()[Flags] = 0;
		EXPECT_TRUE(Ring.Resync(44, Transmit));
		EXPECT_EQ(Submissions, 2);
		ASSERT_NE(Ring.Latest(44), nullptr);
		EXPECT_TRUE(std::equal(Local.begin(), Local.end(), Ring.Latest(44)));
	}
}

TEST(QmInputPacket, ShortInputDoesNotReadOrAppendMissingFlags)
{
	const std::array<int, 2> Input = {-1, 37};
	CPacker Packet;
	CUuidManager Uuids;
	ASSERT_TRUE(PackClientInput(Packet, -1, 100, Input, true, Uuids));
	CUnpacker Read;
	Read.Reset(Packet.Data(), Packet.Size());
	EXPECT_EQ(Read.GetInt(), (protocol7::NETMSG_INPUT << 1) | 1);
	EXPECT_EQ(Read.GetInt(), -1);
	EXPECT_EQ(Read.GetInt(), 100);
	EXPECT_EQ(Read.GetInt(), static_cast<int>(2 * sizeof(int)));
	EXPECT_EQ(Read.GetInt(), -1);
	EXPECT_EQ(Read.GetInt(), 37);
	EXPECT_FALSE(Read.Error());
	EXPECT_EQ(Read.RemainingSize(), 0);
}

TEST(QmInputPacket, DirectPacketMatchesGeneralMessageEncodingForBothProtocols)
{
	CUuidManager Uuids;
	std::array<int, sizeof(CNetObj_PlayerInput) / sizeof(int)> Input{};
	Input[0] = -1;
	Input[1] = 237;
	Input[2] = -371;
	Input[offsetof(CNetObj_PlayerInput, m_Fire) / sizeof(int)] = 63;
	constexpr size_t Flags = offsetof(CNetObj_PlayerInput, m_PlayerFlags) / sizeof(int);
	Input[Flags] = PLAYERFLAG_CHATTING | PLAYERFLAG_AIM | PLAYERFLAG_SPEC_CAM;
	for(bool Sixup : {false, true})
	{
		CPacker Direct, General;
		ASSERT_TRUE(PackClientInput(Direct, 15, 20, Input, Sixup, Uuids));
		CMsgPacker Msg(NETMSG_INPUT, true);
		Msg.AddInt(15);
		Msg.AddInt(20);
		Msg.AddInt(sizeof(CNetObj_PlayerInput));
		for(size_t i = 0; i < Input.size(); ++i)
			Msg.AddInt(Sixup && i == Flags ? PlayerFlags_SixToSeven(Input[i]) : Input[i]);
		ASSERT_TRUE(client_message::Repack(Msg, General, Sixup, Uuids, MSGFLAG_FLUSH));
		ASSERT_EQ(Direct.Size(), General.Size());
		EXPECT_TRUE(std::equal(Direct.Data(), Direct.Data() + Direct.Size(), General.Data()));
	}
}

TEST(QmInputPacket, InvalidSizesCannotPublishAnOldHeader)
{
	CUuidManager Uuids;
	std::array<int, MAX_INPUT_SIZE + 1> Input{};
	CPacker Packet;
	ASSERT_TRUE(PackClientInput(Packet, 45, 52, std::span(Input).first(MAX_INPUT_SIZE), false, Uuids));
	EXPECT_FALSE(PackClientInput(Packet, 45, 52, Input, false, Uuids));
	EXPECT_EQ(Packet.Size(), 0);
	EXPECT_FALSE(PackClientInput(Packet, 45, 52, {}, true, Uuids));
	EXPECT_EQ(Packet.Size(), 0);
}
