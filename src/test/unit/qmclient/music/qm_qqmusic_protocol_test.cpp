#include <gtest/gtest.h>
#include <qm/music/qm_qqmusic_protocol.h>

#include <array>
#include <cstring>
#include <iterator>
#include <vector>

using namespace QmMusicHook::QQMusic;

namespace
{
	// 合成的已加载代码片段，数据段从 0x02af0000 开始。曲目对象与会话的位置均不在旧版表里。
	constexpr uint32_t MODULE_BASE = 0x02000000;
	constexpr uint32_t DATA_RVA = 0x00af0000;
	constexpr uint8_t PLAYING[] = {
		0x59, 0x8b, 0xe5, 0x5d, 0xc3, 0xb8, 0x10, 0x00, 0xaf, 0x02, 0x8b, 0x4d, 0xf4, 0x64,
		0x89, 0x0d, 0, 0, 0, 0, 0x59, 0x8b, 0xe5, 0x5d, 0xc3, 0x68, 0x0c, 0x00, 0xaf, 0x02,
		0x90, 0x90, 0x90,
		0x83, 0x3d, 0x0c, 0x00, 0xaf, 0x02, 0xff, 0x75, 0x12, 0xb9, 0x10, 0x00, 0xaf, 0x02,
		0xc7, 0x45, 0xfc, 0, 0, 0, 0, 0xe8, 0x44, 0x55, 0x23, 0x01, 0x68, 0x90, 0x92, 0x30, 0x02, 0xe8};
	constexpr uint8_t SESSION_A[] = {
		0x8d, 0x4d, 0xd4, 0x0f, 0x57, 0xc0, 0xa3, 0x88, 0x01, 0xaf, 0x02, 0x66, 0x0f, 0x13, 0x05,
		0x80, 0x01, 0xaf, 0x02, 0x0f, 0x28, 0x05, 0x30, 0x30, 0xaa, 0x02, 0x0f, 0x29, 0x05,
		0x90, 0x01, 0xaf, 0x02, 0x0f, 0x57};
	constexpr uint8_t SESSION_B[] = {
		0x0f, 0x57, 0xc0, 0x89, 0x45, 0xe4, 0x66, 0x0f, 0x13, 0x05, 0x80, 0x01, 0xaf, 0x02,
		0x0f, 0x28, 0x05, 0x40, 0x40, 0xaa, 0x02, 0x0f, 0x11, 0x05, 0x88, 0x01, 0xaf, 0x02,
		0xc7, 0x45, 0xe8, 0x0f, 0, 0, 0};

	std::vector<uint8_t> PlayerCode(std::span<const uint8_t> Session)
	{
		std::vector<uint8_t> vCode(std::begin(PLAYING), std::end(PLAYING));
		vCode.insert(vCode.end(), Session.begin(), Session.end());
		return vCode;
	}
}

TEST(QQMusicProtocol, UnlistedPlayerCanAttachWithEitherSessionLayout)
{
	for(const auto &vCode : {PlayerCode(SESSION_A), PlayerCode(SESSION_B)})
	{
		const auto Layout = FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x1000);
		ASSERT_TRUE(Layout);
		const auto Attachment = ResolveAttachment(EAttachProbe::IDENTIFIED, 16 * 1024 * 1024, 22, 91, Layout);
		ASSERT_TRUE(Attachment);
		ASSERT_TRUE(Attachment->m_Layout);
		EXPECT_EQ(Attachment->m_Layout->m_PlayingIdRva, DATA_RVA + 0x10);
		EXPECT_EQ(Attachment->m_Layout->m_SessionRva, DATA_RVA + 0x180);
		EXPECT_EQ(Attachment->m_pOffsets, nullptr);
		EXPECT_TRUE(Attachment->m_Error.empty());
	}
}

TEST(QQMusicProtocol, RelocatedPlayerDoesNotNeedAVersionResource)
{
	auto vCode = PlayerCode(SESSION_B);
	// 只修改引用数据段的六个绝对地址的最高字节。
	for(const int Index : {9, 29, 38, 46, 78, 92})
		vCode[Index] = 0x41;
	const auto Layout = FindPlayerLayout(vCode, 0x41000000, DATA_RVA, 0x1000);
	ASSERT_TRUE(Layout);
	EXPECT_EQ(Layout->m_PlayingIdRva, DATA_RVA + 0x10);
	EXPECT_EQ(Layout->m_SessionRva, DATA_RVA + 0x180);
	const auto Attachment = ResolveAttachment(EAttachProbe::IDENTIFIED, 16 * 1024 * 1024, 0, 0, Layout);
	ASSERT_TRUE(Attachment);
	ASSERT_TRUE(Attachment->m_Layout);
	EXPECT_TRUE(Attachment->m_Error.empty());
}

TEST(QQMusicProtocol, SameVersionWithMovedSessionIgnoresStaleTable)
{
	const auto Layout = FindPlayerLayout(PlayerCode(SESSION_B), MODULE_BASE, DATA_RVA, 0x1000);
	ASSERT_TRUE(Layout);
	const auto Attachment = ResolveAttachment(EAttachProbe::IDENTIFIED, 16 * 1024 * 1024, 22, 60, Layout);
	ASSERT_TRUE(Attachment);
	ASSERT_TRUE(Attachment->m_Layout);
	EXPECT_EQ(Attachment->m_pOffsets, nullptr);
	EXPECT_TRUE(Attachment->m_Error.empty());
}

TEST(QQMusicProtocol, MatchingLegacyLayoutCanStillSupplyMetadata)
{
	const SOffsets *pLegacy = FindOffsets(22, 60);
	ASSERT_NE(pLegacy, nullptr);
	const SPlayerLayout Layout{0x123000, pLegacy->m_Struct + pLegacy->m_SongId};
	const auto Attachment = ResolveAttachment(EAttachProbe::IDENTIFIED, 16 * 1024 * 1024, 22, 60, Layout);
	ASSERT_TRUE(Attachment);
	EXPECT_TRUE(Attachment->m_Layout);
	EXPECT_EQ(Attachment->m_pOffsets, pLegacy);
}

TEST(QQMusicProtocol, DiscoveryCannotOverrideUnsupportedImageOrEscapeModule)
{
	const SPlayerLayout Layout{0x1000, 0x2000};
	const auto Unsupported = ResolveAttachment(EAttachProbe::UNSUPPORTED, 0x4000, 0, 0, Layout);
	ASSERT_TRUE(Unsupported);
	EXPECT_FALSE(Unsupported->m_Layout);
	EXPECT_FALSE(Unsupported->m_Error.empty());
	const auto Truncated = ResolveAttachment(EAttachProbe::IDENTIFIED, 0x2004, 0, 0, Layout);
	ASSERT_TRUE(Truncated);
	EXPECT_FALSE(Truncated->m_Layout);
	EXPECT_FALSE(Truncated->m_Error.empty());
}

TEST(QQMusicProtocol, ConflictingPlayingObjectOrBrokenNeighborRejectsLayout)
{
	auto vCode = PlayerCode(SESSION_A);
	vCode[35] = 0x1c;
	vCode[43] = 0x20;
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x1000));
	vCode = PlayerCode(SESSION_A);
	vCode[sizeof(PLAYING) + 29] = 0x94;
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x1000));
}

TEST(QQMusicProtocol, AmbiguousSessionIsNotChosenByMatchOrder)
{
	auto vCode = PlayerCode(SESSION_A);
	vCode.insert(vCode.end(), std::begin(SESSION_B), std::end(SESSION_B));
	ASSERT_TRUE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x1000));
	const size_t Second = sizeof(PLAYING) + sizeof(SESSION_A);
	vCode[Second + 10] = 0xa0;
	vCode[Second + 24] = 0xa8;
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x1000));
	vCode = PlayerCode(SESSION_B);
	vCode.insert(vCode.end(), std::begin(SESSION_B), std::end(SESSION_B));
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x1000));
}

TEST(QQMusicProtocol, IncompleteCodeAndOutOfBoundsSessionAreRejected)
{
	auto vCode = PlayerCode(SESSION_B);
	EXPECT_TRUE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x190));
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x18f));
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, UINT32_MAX));
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA + 0x20, 0x1000));
	vCode.pop_back();
	EXPECT_FALSE(FindPlayerLayout(vCode, MODULE_BASE, DATA_RVA, 0x1000));
	EXPECT_FALSE(FindPlayerLayout({}, MODULE_BASE, DATA_RVA, 0x1000));
}

TEST(QQMusicProtocol, SessionMustCatchUpWithTheCurrentSongBeforeFetchingLyrics)
{
	SPlayerSession Session{42, 0, 181234, 35000};
	EXPECT_TRUE(IsCurrentSession(0x20000002aULL, Session));
	EXPECT_FALSE(IsCurrentSession(0, Session));
	EXPECT_FALSE(IsCurrentSession(0x20000002bULL, Session));
	Session.m_SongId = 43;
	EXPECT_TRUE(IsCurrentSession(0x20000002bULL, Session));
	Session.m_PositionMs = 0;
	EXPECT_TRUE(IsCurrentSession(43, Session));
	Session.m_SongId = 0;
	EXPECT_FALSE(IsCurrentSession(0x200000000ULL, Session));
}

TEST(QQMusicProtocol, BrokenSessionTimingNeverDrivesLyrics)
{
	EXPECT_FALSE(IsCurrentSession(9, {9, 0, 0, 0}));
	EXPECT_FALSE(IsCurrentSession(9, {9, 0, UINT32_MAX, 0}));
	EXPECT_FALSE(IsCurrentSession(9, {9, 0, 180000, 182001}));
	EXPECT_TRUE(IsCurrentSession(9, {9, 0, 180000, 180000}));
}

TEST(QQMusicProtocol, UnknownVersionsNeverBorrowOffsets)
{
	EXPECT_NE(FindOffsets(22, 60), nullptr);
	EXPECT_NE(FindOffsets(20, 5), nullptr);
	EXPECT_EQ(FindOffsets(22, 61), nullptr);
	EXPECT_EQ(FindOffsets(0, 0), nullptr);
}

TEST(QQMusicProtocol, UnavailableAttachProbeCanRetryWhenTheVersionBecomesReadable)
{
	constexpr uint32_t ModuleSize = 32 * 1024 * 1024;
	EXPECT_FALSE(ResolveAttachment(EAttachProbe::UNAVAILABLE, ModuleSize, 0, 0).has_value());

	const auto Attachment = ResolveAttachment(EAttachProbe::IDENTIFIED, ModuleSize, 22, 60);
	ASSERT_TRUE(Attachment.has_value());
	ASSERT_NE(Attachment->m_pOffsets, nullptr);
	EXPECT_EQ(Attachment->m_pOffsets->m_Minor, 60);
	EXPECT_TRUE(Attachment->m_Error.empty());
}

TEST(QQMusicProtocol, DefinitiveAttachMismatchRetainsAnUnsupportedDiagnostic)
{
	constexpr uint32_t ModuleSize = 32 * 1024 * 1024;
	const auto UnsupportedImage = ResolveAttachment(EAttachProbe::UNSUPPORTED, ModuleSize, 0, 0);
	ASSERT_TRUE(UnsupportedImage.has_value());
	EXPECT_EQ(UnsupportedImage->m_pOffsets, nullptr);
	EXPECT_EQ(UnsupportedImage->m_Error, "QQ Music version is unsupported");

	const auto UnknownVersion = ResolveAttachment(EAttachProbe::IDENTIFIED, ModuleSize, 22, 61);
	ASSERT_TRUE(UnknownVersion.has_value());
	EXPECT_EQ(UnknownVersion->m_pOffsets, nullptr);
	EXPECT_EQ(UnknownVersion->m_Error, "QQ Music version is unsupported (22.61)");
}

TEST(QQMusicProtocol, KnownVersionWithOffsetsOutsideTheModuleIsUnsupported)
{
	const auto Attachment = ResolveAttachment(EAttachProbe::IDENTIFIED, 2 * 1024 * 1024, 22, 60);
	ASSERT_TRUE(Attachment.has_value());
	EXPECT_EQ(Attachment->m_pOffsets, nullptr);
	EXPECT_EQ(Attachment->m_Error, "QQ Music version is unsupported");
}

TEST(QQMusicProtocol, MidMustComeFromAnExactPlayerField)
{
	EXPECT_EQ(ExtractSongMid("https://stream.qqmusic.qq.com/00281PXu4DHKNp.wma", ""), "00281PXu4DHKNp");
	EXPECT_EQ(ExtractSongMid("", "0=00281PXu4DHKNp&2=123|456"), "00281PXu4DHKNp");
	EXPECT_TRUE(ExtractSongMid("C:/Music/local-song.flac", "").empty());
	EXPECT_TRUE(ExtractSongMid("https://example.com/00281PXu4DHKNp.wma", "").empty());
	EXPECT_TRUE(ExtractSongMid("", "10=00281PXu4DHKNp").empty());
}

TEST(QQMusicProtocol, ClearedHeapSsoIsNeverReadAsInlineText)
{
	std::array<unsigned char, 24> aData{};
	const uint32_t Pointer = 0x12345678;
	const uint32_t Capacity = 128;
	std::memcpy(aData.data(), &Pointer, sizeof(Pointer));
	std::memcpy(aData.data() + 20, &Capacity, sizeof(Capacity));
	SSsoLayout Layout;
	EXPECT_FALSE(DecodeSsoLayout(aData.data(), aData.size(), Layout));
	aData[16] = 9;
	ASSERT_TRUE(DecodeSsoLayout(aData.data(), aData.size(), Layout));
	EXPECT_EQ(Layout.m_Pointer, Pointer);
	EXPECT_EQ(Layout.m_Length, 9u);
}

TEST(QQMusicProtocol, ApiResponseMustBelongToRequestedSong)
{
	SLyrics Lyrics;
	EXPECT_FALSE(ParseLyricsResponse(R"({"req_0":{"code":0,"data":{"songID":2,"lyric":"[00:01.00]wrong"}}})", 1, false, Lyrics));
	EXPECT_TRUE(Lyrics.m_Content.empty());
	// 歌词/翻译里含 `你好")`，默认分隔符会提前终止字面量，这里用自定义分隔符 json。
	ASSERT_TRUE(ParseLyricsResponse(R"json({"req_0":{"code":0,"data":{"songID":1,"crypt":1,"lyric":"[0,1000]hello(0,1000)","trans":"[00:00.00]你好"}}})json", 1, false, Lyrics));
	EXPECT_EQ(Lyrics.m_Type, "qrc");
	EXPECT_EQ(Lyrics.m_Translation, "[00:00.00]你好");
}

TEST(QQMusicProtocol, EmptyLyricsAndErrorsHaveDifferentOutcomes)
{
	SLyrics Lyrics;
	EXPECT_TRUE(ParseLyricsResponse(R"({"req_0":{"code":0,"data":{"songID":7,"lyric":""}}})", 7, false, Lyrics));
	EXPECT_TRUE(Lyrics.m_Content.empty());
	EXPECT_FALSE(ParseLyricsResponse(R"({"req_0":{"code":0}})", 7, false, Lyrics));
	EXPECT_FALSE(ParseLyricsResponse(R"({"retcode":-1,"lyric":""})", 0, true, Lyrics));
	EXPECT_FALSE(ParseLyricsResponse(R"({"req_0":{"code":0,"data":{"songID":7,"crypt":1,"lyric":"0123456789abcdef0123456789abcdef"}}})", 7, false, Lyrics));
}

TEST(QQMusicProtocol, DecryptsNetworkQrcHexWithoutLocalFileEnvelope)
{
	// 从 music_lyrics_qrc_test 的固定文件向量逆 QMC1 XOR，再移除 11 字节头，得到接口密文。
	const char *pHex =
		"0c8d67dd3e549974b64ed2680459f13881aa15d10db4cc8324b86311d0d741bd6af5d8724f2b75716c3a763afd2e1295b3cff519e519a8452bd4adef858f341ee513f672c9a048fe071bd4104bd0b390cd1ce4cf8e78ef35d4b28e652174291c58dbff887b1a5f903d5b3170a53be1c31866a43373ecd554e5593f10336dd9802100317eb0d4981e1e8be1567dac673d7c49601705ffec85e8cde00212cc1d01d529338ca029d41112a1bb96516438aa10003f1dda2a26593de198fae28edaa82f899b30f89a97adc838179f0e6e02f7e1dae83fba6ff54ce6178784a19b448605a8a439202f0f1fdc31bbb27079f8d50f05f30c4cfa570a09c3588084f8cf82";
	SLyrics Lyrics;
	const std::string Response = "{\"req_0\":{\"code\":0,\"data\":{\"songID\":7,\"crypt\":1,\"lyric\":\"" + std::string(pHex) + "\"}}}";
	ASSERT_TRUE(ParseLyricsResponse(Response, 7, false, Lyrics));
	EXPECT_EQ(Lyrics.m_Type, "qrc");
	EXPECT_NE(Lyrics.m_Content.find("停(0,274)下(274,274)"), std::string::npos);
	EXPECT_NE(Lyrics.m_Content.find("[4390,2000]"), std::string::npos);
}

TEST(QQMusicProtocol, MidResponseUnescapesLyrics)
{
	SLyrics Lyrics;
	ASSERT_TRUE(ParseLyricsResponse(R"({"retcode":0,"lyric":"[00:01.00]Tom &amp; Jerry &#39;ok&#39;"})", 0, true, Lyrics));
	EXPECT_EQ(Lyrics.m_Type, "lrc");
	EXPECT_EQ(Lyrics.m_Content, "[00:01.00]Tom & Jerry 'ok'");
}

TEST(QQMusicProtocol, PlaybackClockStopsResumesAndSeeksWithoutInventingProgress)
{
	CPlaybackClock Clock;
	EXPECT_FALSE(Clock.Update("one", 1000, 0));
	EXPECT_TRUE(Clock.Update("one", 1100, 100));
	EXPECT_TRUE(Clock.Update("one", 1100, 500));
	EXPECT_FALSE(Clock.Update("one", 1100, 1300));
	EXPECT_TRUE(Clock.Update("one", 1200, 1400));
	EXPECT_FALSE(Clock.Update("one", 80000, 1500));
	EXPECT_TRUE(Clock.Update("one", 80100, 1600));
	EXPECT_FALSE(Clock.Update("two", 0, 1700));
}

TEST(QQMusicProtocol, SongSwitchRejectsPreviousIdUntilItCatchesUp)
{
	CSongIdentity Identity;
	EXPECT_TRUE(Identity.Update("title A", "artist A", 180000, "id:1", 0).empty());
	EXPECT_EQ(Identity.Update("title A", "artist A", 180000, "id:1", 300), "id:1");
	EXPECT_TRUE(Identity.Update("title B", "artist B", 180000, "id:1", 400).empty());
	EXPECT_TRUE(Identity.Update("title B", "artist B", 180000, "id:1", 800).empty());
	EXPECT_TRUE(Identity.Update("title B", "artist B", 180000, "id:2", 900).empty());
	EXPECT_EQ(Identity.Update("title B", "artist B", 180000, "id:2", 1200), "id:2");
}

TEST(QQMusicProtocol, StartupMetadataMayFinishBeforeIdentityIsAccepted)
{
	CSongIdentity Identity;
	EXPECT_TRUE(Identity.Update("title", "", 180000, "id:1", 0).empty());
	EXPECT_TRUE(Identity.Update("title", "artist", 180000, "id:1", 100).empty());
	EXPECT_EQ(Identity.Update("title", "artist", 180000, "id:1", 400), "id:1");
}

TEST(QQMusicProtocol, MultiStageSongSwitchKeepsRejectingLastConfirmedId)
{
	CSongIdentity Identity;
	Identity.Update("title A", "artist A", 180000, "id:1", 0);
	ASSERT_EQ(Identity.Update("title A", "artist A", 180000, "id:1", 300), "id:1");
	EXPECT_TRUE(Identity.Update("title B temporary", "", 200000, "id:1", 400).empty());
	Identity.Suspend();
	EXPECT_TRUE(Identity.Update("title B", "artist B", 210000, "id:1", 600).empty());
	EXPECT_TRUE(Identity.Update("title B", "artist B", 210000, "id:1", 900).empty());
	EXPECT_TRUE(Identity.Update("title B", "artist B", 210000, "id:2", 1000).empty());
	EXPECT_EQ(Identity.Update("title B", "artist B", 210000, "id:2", 1300), "id:2");
}

TEST(QQMusicProtocol, AcceptedSongAllowsArtistToArriveLater)
{
	CSongIdentity Identity;
	Identity.Update("title", "", 180000, "id:1", 0);
	ASSERT_EQ(Identity.Update("title", "", 180000, "id:1", 300), "id:1");
	EXPECT_EQ(Identity.Update("title", "artist", 180000, "id:1", 400), "id:1");
	EXPECT_EQ(Identity.Update("title", "", 180000, "id:1", 500), "id:1");
	EXPECT_TRUE(Identity.Update("title", "different artist", 180000, "id:1", 600).empty());
	EXPECT_TRUE(Identity.Update("title", "different artist", 180000, "id:1", 900).empty());
}

TEST(QQMusicProtocol, TemporaryMetadataDoesNotPermanentlyRejectTheConfirmedSong)
{
	CSongIdentity Identity;
	Identity.Update("title", "artist", 180000, "id:1", 0);
	ASSERT_EQ(Identity.Update("title", "artist", 180000, "id:1", 300), "id:1");
	EXPECT_TRUE(Identity.Update("temporary", "other", 190000, "id:1", 400).empty());
	EXPECT_TRUE(Identity.Update("temporary", "other", 190000, "id:1", 30000).empty());
	EXPECT_TRUE(Identity.Update("title", "artist", 180000, "id:1", 30100).empty());
	EXPECT_EQ(Identity.Update("title", "artist", 180000, "id:1", 30400), "id:1");
}

TEST(QQMusicProtocol, DurationRoundingKeepsTheSongButAnotherRecordingIsRejected)
{
	CSongIdentity Identity;
	Identity.Update("title", "artist", 180000, "mid:one", 0);
	ASSERT_EQ(Identity.Update("title", "artist", 180000, "mid:one", 300), "mid:one");
	EXPECT_EQ(Identity.Update("title", "artist", 180700, "mid:one", 400), "mid:one");
	EXPECT_TRUE(Identity.Update("title", "artist", 181400, "mid:one", 500).empty());
	EXPECT_TRUE(Identity.Update("title", "artist", 181400, "mid:one", 5000).empty());
	EXPECT_TRUE(Identity.Update("title", "artist", 181400, "mid:two", 5100).empty());
	EXPECT_EQ(Identity.Update("title", "artist", 181400, "mid:two", 5400), "mid:two");
}

TEST(QQMusicProtocol, NewIdBeforeTitleWaitsForConsistentMetadata)
{
	CSongIdentity Identity;
	Identity.Update("first", "artist", 180000, "id:1", 0);
	ASSERT_EQ(Identity.Update("first", "artist", 180000, "id:1", 300), "id:1");
	EXPECT_TRUE(Identity.Update("first", "artist", 180000, "id:2", 400).empty());
	EXPECT_TRUE(Identity.Update("second", "artist", 180000, "id:2", 600).empty());
	EXPECT_TRUE(Identity.Update("second", "artist", 180000, "id:2", 700).empty());
	EXPECT_EQ(Identity.Update("second", "artist", 180000, "id:2", 900), "id:2");
}

TEST(QQMusicProtocol, SuspendedSongCanResumeWithTheSameIdentity)
{
	CSongIdentity Identity;
	Identity.Update("title", "artist", 180000, "id:1", 0);
	ASSERT_EQ(Identity.Update("title", "artist", 180000, "id:1", 300), "id:1");
	Identity.Suspend();
	EXPECT_TRUE(Identity.Update("title", "artist", 180000, "id:1", 400).empty());
	EXPECT_EQ(Identity.Update("title", "artist", 180000, "id:1", 700), "id:1");
}
