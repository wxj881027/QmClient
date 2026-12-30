#include <gtest/gtest.h>
#include <qm/setup/setup_options.h>

TEST(QmSetupResult, FileErrorAbortIsNotReportedAsUserCancellation)
{
	EXPECT_FALSE(QmSetup::IsCancelled(5, false));
	EXPECT_TRUE(QmSetup::IsCancelled(5, true));
	EXPECT_TRUE(QmSetup::IsCancelled(2, false));
	EXPECT_FALSE(QmSetup::IsCancelled(0, true));
	EXPECT_FALSE(QmSetup::IsCancelled(4, true));
}

TEST(QmSetupResult, ConfirmedCancellationAppliesWhileInstallIsActive)
{
	EXPECT_TRUE(QmSetup::ConfirmCancellation([] { return true; }, [] { return true; }));
}

TEST(QmSetupResult, InstallCompletionDuringConfirmationKeepsTheFinalState)
{
	bool Installing = true;
	const bool Cancel = QmSetup::ConfirmCancellation([&] { return Installing; }, [&] {
		Installing = false;
		return true; });
	EXPECT_FALSE(Cancel);
}

TEST(QmSetupOptions, InteractiveInstallStartsWithNativeUi)
{
	const auto Options = QmSetup::ParseOptions({});
	EXPECT_TRUE(Options.m_UseNativeUi);
	EXPECT_TRUE(Options.m_Directory.empty());
}

TEST(QmSetupOptions, DriveRootGetsTheApplicationDirectory)
{
	EXPECT_EQ(QmSetup::NormalizeInstallDirectory(L"D:\\"), L"D:\\QmClient");
	EXPECT_EQ(QmSetup::NormalizeInstallDirectory(L"E:/"), L"E:/QmClient");
}

TEST(QmSetupOptions, ExistingInstallDirectoryIsPreserved)
{
	EXPECT_EQ(QmSetup::NormalizeInstallDirectory(L" D:\\QmClient\\ "), L"D:\\QmClient");
	EXPECT_EQ(QmSetup::NormalizeInstallDirectory(L"D:\\Games\\QmClient"), L"D:\\Games\\QmClient");
}

TEST(QmSetupOptions, EmptyDirectoryRemainsEmptyAfterTrimming)
{
	EXPECT_TRUE(QmSetup::NormalizeInstallDirectory(L" \t\r\n").empty());
}

TEST(QmSetupOptions, DirectoryOverrideRemainsEditableAndUsesLastArgument)
{
	const auto Options = QmSetup::ParseOptions({L"/DIR=C:\\old", L"/Dir=D:\\游戏 客户端", L"/NORESTART", L"/NOICONS"});
	EXPECT_TRUE(Options.m_UseNativeUi);
	EXPECT_EQ(Options.m_Directory, L"D:\\游戏 客户端");
}

TEST(QmSetupOptions, FinalDirectoryExpansionUsesTheOriginalEngine)
{
	const std::vector<std::wstring> vArguments{L"/DIR=C:\\old", L"/Dir=expand:{localappdata}\\Programs\\QmClient"};
	const auto Options = QmSetup::ParseOptions(vArguments);
	EXPECT_FALSE(Options.m_UseNativeUi);
	EXPECT_EQ(Options.m_vArguments, vArguments);
}

TEST(QmSetupOptions, FinalLiteralDirectoryRemainsEditableAfterEarlierExpansion)
{
	const auto Options = QmSetup::ParseOptions({L"/DIR=expand:{localappdata}\\QmClient", L"/DIR=D:\\游戏 客户端"});
	EXPECT_TRUE(Options.m_UseNativeUi);
	EXPECT_EQ(Options.m_Directory, L"D:\\游戏 客户端");
}

TEST(QmSetupOptions, SilentUnattendedUpdatesPreserveAllOriginalParameters)
{
	const std::vector<std::wstring> vArguments{L"/SILENT", L"/SUPPRESSMSGBOXES", L"/NORESTART", L"/CLOSEAPPLICATIONS", L"/NORESTARTAPPLICATIONS", L"/DIR=D:\\已有 客户端"};
	const auto Options = QmSetup::ParseOptions(vArguments);
	EXPECT_FALSE(Options.m_UseNativeUi);
	EXPECT_FALSE(Options.m_AutoUpdate);
	EXPECT_EQ(Options.m_vArguments, vArguments);
}

TEST(QmSetupOptions, AutomaticUpdateUsesSelfDrawnUiAndStartsImmediately)
{
	const std::vector<std::wstring> vArguments{L"/NORESTART", L"/CLOSEAPPLICATIONS", L"/NORESTARTAPPLICATIONS", L"/QMAUTOUPDATE=1", L"/DIR=D:\\已有 客户端"};
	const auto Options = QmSetup::ParseOptions(vArguments);
	EXPECT_TRUE(Options.m_UseNativeUi);
	EXPECT_TRUE(Options.m_AutoUpdate);
	EXPECT_EQ(Options.m_Directory, L"D:\\已有 客户端");
	EXPECT_EQ(Options.m_vArguments, vArguments);
}

TEST(QmSetupOptions, AdvancedAndUnattendedCommandsUseTheOriginalEngine)
{
	for(const auto *pArgument : {L"/VERYSILENT", L"/silent", L"/HELP", L"/?", L"/LOADINF=previous.ini", L"/SAVEINF=next.ini", L"/TASKS=desktopicon", L"/LANG=en", L"/LOG", L"/future-option"})
	{
		SCOPED_TRACE(QmSetup::Lower(pArgument));
		const auto Options = QmSetup::ParseOptions({pArgument});
		EXPECT_FALSE(Options.m_UseNativeUi);
		EXPECT_EQ(Options.m_vArguments, std::vector<std::wstring>{pArgument});
	}
}

TEST(QmSetupOptions, EditedPathAndUncheckedDesktopOverridePreviousChoices)
{
	const auto Options = QmSetup::ParseOptions({L"/DIR=C:\\old", L"/NOICONS", L"/LOG=D:\\日志 文件.log"});
	const auto Arguments = QmSetup::NativeArguments(Options, L"D:\\新的 安装", false, false, false);
	const std::vector<std::wstring> Expected{L"/NOICONS", L"/LOG=D:\\日志 文件.log", L"/VERYSILENT", L"/SUPPRESSMSGBOXES", L"/SP-", L"/NORESTART", L"/NORESTARTAPPLICATIONS", L"/DIR=D:\\新的 安装", L"/TASKS="};
	EXPECT_EQ(Arguments, Expected);
	EXPECT_EQ(Options.m_Directory, L"C:\\old");
}

TEST(QmSetupOptions, CheckedDesktopRequestsTheExistingInnoTask)
{
	const auto Arguments = QmSetup::NativeArguments({}, L"C:\\QmClient", true, false, false);
	EXPECT_EQ(Arguments.back(), L"/TASKS=desktopicon");
}

TEST(QmSetupOptions, CheckedComponentsRequestTheirInnoTasks)
{
	const auto MediaHooks = QmSetup::NativeArguments({}, L"C:\\QmClient", false, false, true);
	EXPECT_EQ(MediaHooks.back(), L"/TASKS=mediahooks");
	const auto All = QmSetup::NativeArguments({}, L"C:\\QmClient", true, true, true);
	EXPECT_EQ(All.back(), L"/TASKS=desktopicon,tools,mediahooks");
}

TEST(QmSetupArguments, KeepsTheOriginalDirectorySeparatorWhenForwardingToInno)
{
	const std::wstring Expected = LR"("/DIR=D:\游戏 客户端\" "/NORESTART")";
	EXPECT_EQ(QmSetup::CommandLine({L"/DIR=D:\\游戏 客户端\\", L"/NORESTART"}), Expected);
}

TEST(QmSetupArguments, QuotesEmptyArgument)
{
	EXPECT_EQ(QmSetup::QuoteArgument(L""), L"\"\"");
}

TEST(QmSetupArguments, EscapesEmbeddedQuotesWithoutChangingOrdinarySlashes)
{
	// 原始字符串先交给编译器解析，避免 MSVC 传统预处理器在断言宏内误读引号。
	const std::wstring Argument = LR"(a\"b)";
	const std::wstring Expected = LR"("a\\\"b")";
	EXPECT_EQ(QmSetup::QuoteArgument(Argument), Expected);
	EXPECT_EQ(QmSetup::CommandLine({L"/DIR=D:\\游戏 客户端", L"/NORESTART"}), L"\"/DIR=D:\\游戏 客户端\" \"/NORESTART\"");
}
