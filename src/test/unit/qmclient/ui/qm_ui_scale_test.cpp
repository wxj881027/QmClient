#include <game/client/ui.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>

TEST(QmUiScale, VirtualHeightUsesClampedPercentage)
{
	EXPECT_FLOAT_EQ(QmUiVirtualScreenHeight(50), 1200.0f);
	EXPECT_FLOAT_EQ(QmUiVirtualScreenHeight(100), 600.0f);
	EXPECT_FLOAT_EQ(QmUiVirtualScreenHeight(200), 300.0f);
	EXPECT_FLOAT_EQ(QmUiVirtualScreenHeight(0), 1200.0f);
	EXPECT_FLOAT_EQ(QmUiVirtualScreenHeight(300), 300.0f);
}

TEST(QmUiScale, FormFactorUsesRuntimeShortSide)
{
	EXPECT_EQ(QmUiResolveFormFactor(false, 0, 0), EQmUiFormFactor::DESKTOP);
	EXPECT_EQ(QmUiResolveFormFactor(false, 3840, 2160), EQmUiFormFactor::DESKTOP);
	EXPECT_EQ(QmUiResolveFormFactor(true, 0, 0), EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiResolveFormFactor(true, 844, 390), EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiResolveFormFactor(true, 390, 844), EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiResolveFormFactor(true, 599, 900), EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiResolveFormFactor(true, 600, 900), EQmUiFormFactor::TABLET);
	EXPECT_EQ(QmUiResolveFormFactor(true, 1024, 768), EQmUiFormFactor::TABLET);
	// 折叠屏展开后短边跨过阈值，下一次读取就会进入平板布局。
	EXPECT_EQ(QmUiResolveFormFactor(true, 1104, 884), EQmUiFormFactor::TABLET);
	// Android/鸿蒙上报物理像素，需要按显示缩放折算逻辑短边；1080p 手机不能误判为平板。
	QmUiSetFormFactor(EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiResolveFormFactorForDisplay(true, 2400, 1080, 2.625f), EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiResolveFormFactorForDisplay(true, 2560, 1600, 2.0f), EQmUiFormFactor::TABLET);
	EXPECT_EQ(QmUiResolveFormFactorForDisplay(true, 896, 414, 1.0f), EQmUiFormFactor::PHONE);
}

TEST(QmUiScale, FormFactorHysteresisKeepsFoldingLayoutStable)
{
	// 手机→平板要跨过 640；平板→手机要跌破 560；中间区间保持上一帧形态。
	EXPECT_EQ(QmUiApplyFormFactorHysteresis(639, EQmUiFormFactor::PHONE), EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiApplyFormFactorHysteresis(640, EQmUiFormFactor::PHONE), EQmUiFormFactor::TABLET);
	EXPECT_EQ(QmUiApplyFormFactorHysteresis(620, EQmUiFormFactor::PHONE), EQmUiFormFactor::PHONE);
	EXPECT_EQ(QmUiApplyFormFactorHysteresis(620, EQmUiFormFactor::TABLET), EQmUiFormFactor::TABLET);
	EXPECT_EQ(QmUiApplyFormFactorHysteresis(561, EQmUiFormFactor::TABLET), EQmUiFormFactor::TABLET);
	EXPECT_EQ(QmUiApplyFormFactorHysteresis(560, EQmUiFormFactor::TABLET), EQmUiFormFactor::PHONE);
	// 折叠屏展开态典型短边（约 690dp）直接进入平板布局。
	EXPECT_EQ(QmUiApplyFormFactorHysteresis(690, EQmUiFormFactor::PHONE), EQmUiFormFactor::TABLET);
}

TEST(QmUiScale, CenteredPopupMarginKeepsUsableContentAtTwoHundredPercent)
{
	const CUIRect DefaultScreen = {0.0f, 0.0f, 1066.0f, 600.0f};
	const CUIRect ScaledScreen = {0.0f, 0.0f, 533.0f, 300.0f};
	const CUIRect NarrowScaledScreen = {0.0f, 0.0f, 375.0f, 300.0f};

	EXPECT_FLOAT_EQ(QmUiCenteredMargin(DefaultScreen, 150.0f, 300.0f, 180.0f), 150.0f);
	EXPECT_FLOAT_EQ(QmUiCenteredMargin(ScaledScreen, 150.0f, 300.0f, 180.0f), 60.0f);
	EXPECT_FLOAT_EQ(QmUiCenteredMargin(NarrowScaledScreen, 150.0f, 300.0f, 180.0f), 37.5f);
	EXPECT_FLOAT_EQ(QmUiCenteredMargin({0.0f, 0.0f, 200.0f, 120.0f}, 150.0f, 300.0f, 180.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmUiCenteredMargin(ScaledScreen, 150.0f, 300.0f, 300.0f), 0.0f);
	EXPECT_EQ(QmUiVisibleRows(52.0f, 20.0f, 20.0f, 4, 4), 1);
	EXPECT_EQ(QmUiVisibleRows(126.0f, 20.0f, 20.0f, 8, 4), 4);
	EXPECT_EQ(QmUiVisibleRows(19.0f, 20.0f, 20.0f, 4, 4), 0);
}
