#ifndef GAME_CLIENT_QMUI_QMUIFORMFACTOR_H
#define GAME_CLIENT_QMUI_QMUIFORMFACTOR_H

// 运行时设备形态。手机与平板/展开态折叠屏共用移动系统，但布局不能共用同一套
// 固定比例：短边达到平板阈值时，字号放大与强制单列都会让可用空间反而变少。
enum class EQmUiFormFactor
{
	DESKTOP,
	PHONE,
	TABLET,
};

// 逻辑短边阈值，单位与 SDL 窗口逻辑坐标一致。600 以下按手机处理，覆盖常见
// 手机横屏短边；折叠屏展开、平板和 iPad 则进入按宽度自适应的平板布局。
inline constexpr int QM_UI_TABLET_MIN_SHORT_SIDE = 600;

// 形态切换迟滞：折叠屏半展开或桌面窗口拖拽时短边会在阈值附近抖动，
// 进入平板要跨过 640，退回手机要跌破 560，避免每帧反复切换布局与字号。
inline constexpr int QM_UI_TABLET_ENTER_SHORT_SIDE = 640;
inline constexpr int QM_UI_TABLET_EXIT_SHORT_SIDE = 560;

inline constexpr EQmUiFormFactor QmUiResolveFormFactor(bool MobilePlatform, int Width, int Height)
{
	if(!MobilePlatform)
		return EQmUiFormFactor::DESKTOP;
	// 图形系统尚未给出尺寸时保持旧的移动端行为，避免首帧闪回桌面布局。
	if(Width <= 0 || Height <= 0)
		return EQmUiFormFactor::PHONE;
	const int ShortSide = Width < Height ? Width : Height;
	return ShortSide >= QM_UI_TABLET_MIN_SHORT_SIDE ? EQmUiFormFactor::TABLET : EQmUiFormFactor::PHONE;
}

inline constexpr EQmUiFormFactor QmUiApplyFormFactorHysteresis(int ShortSide, EQmUiFormFactor Current)
{
	if(ShortSide <= 0)
		return Current;
	if(Current == EQmUiFormFactor::TABLET)
		return ShortSide > QM_UI_TABLET_EXIT_SHORT_SIDE ? EQmUiFormFactor::TABLET : EQmUiFormFactor::PHONE;
	return ShortSide >= QM_UI_TABLET_ENTER_SHORT_SIDE ? EQmUiFormFactor::TABLET : EQmUiFormFactor::PHONE;
}

// Android/鸿蒙窗口尺寸是物理像素，iOS 是逻辑点；先按 SDL 显示缩放折算成
// 逻辑短边，避免 1080p 手机被 600 阈值误判为平板。缩放无效时保持原尺寸。
inline int QmUiLogicalShortSide(int Width, int Height, float DisplayScale)
{
	if(DisplayScale > 0.0f && DisplayScale != 1.0f)
	{
		Width = static_cast<int>(Width / DisplayScale + 0.5f);
		Height = static_cast<int>(Height / DisplayScale + 0.5f);
	}
	if(Width <= 0 || Height <= 0)
		return 0;
	return Width < Height ? Width : Height;
}

// 供 CUi 每帧根据窗口逻辑尺寸刷新。使用内联静态量是为了让只链接 UI 组件的
// 测试目标也能读取，而不必把整个 ui.cpp 拉进链接。
inline EQmUiFormFactor &QmUiFormFactorStorage()
{
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS) || defined(CONF_PLATFORM_HARMONYOS)
	static EQmUiFormFactor s_FormFactor = EQmUiFormFactor::PHONE;
#else
	static EQmUiFormFactor s_FormFactor = EQmUiFormFactor::DESKTOP;
#endif
	return s_FormFactor;
}

inline EQmUiFormFactor QmUiFormFactor()
{
	return QmUiFormFactorStorage();
}

inline void QmUiSetFormFactor(EQmUiFormFactor FormFactor)
{
	QmUiFormFactorStorage() = FormFactor;
}

// 实时路径：读取上一帧形态做迟滞，ui.cpp 每帧调用后写回结果。
inline EQmUiFormFactor QmUiResolveFormFactorForDisplay(bool MobilePlatform, int Width, int Height, float DisplayScale)
{
	if(!MobilePlatform)
		return EQmUiFormFactor::DESKTOP;
	const int ShortSide = QmUiLogicalShortSide(Width, Height, DisplayScale);
	if(ShortSide <= 0)
		return QmUiFormFactor() == EQmUiFormFactor::DESKTOP ? EQmUiFormFactor::PHONE : QmUiFormFactor();
	return QmUiApplyFormFactorHysteresis(ShortSide, QmUiFormFactor());
}

inline bool QmUiMobilePlatform()
{
	return QmUiFormFactor() != EQmUiFormFactor::DESKTOP;
}

inline bool QmUiPhoneLayout()
{
	return QmUiFormFactor() == EQmUiFormFactor::PHONE;
}

// 手机屏幕物理尺寸小，同一套虚拟尺寸看着明显偏小；平板不需要这层放大。
inline float QmUiMobileScaleBoost()
{
	return QmUiPhoneLayout() ? 1.3f : 1.0f;
}

#endif
