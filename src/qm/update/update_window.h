#ifndef QM_UPDATE_UPDATE_WINDOW_H
#define QM_UPDATE_UPDATE_WINDOW_H

#include <windows.h>

namespace QmUpdateUi
{
	enum class EAction
	{
		NONE,
		PRIMARY,
		SECONDARY,
	};

	// 更新窗口直接沿用安装器的自绘外观：左侧品牌卡片 + 右侧标题、百分比、进度条，
	// 跟随系统浅色/深色。更新是单向操作，所以没有取消按钮，也没有安装器的选项页。
	// 返回的窗口归调用方管理（DestroyWindow 关闭）；pVersion 显示在左侧品牌区，可为空。
	HWND Create(void *pInstance, const wchar_t *pStatus, const wchar_t *pVersion, bool English);

	// 卸载器复用同一套窗口，但需要自己的标题和确认/完成按钮。
	HWND CreateOperation(void *pInstance, const wchar_t *pWindowTitle, const wchar_t *pHeading, const wchar_t *pStatus, const wchar_t *pVersion, bool English);

	// 切换右侧内容为「说明文字 + 一到两个按钮」，用于卸载确认和完成页。
	void SetHeading(const wchar_t *pText);
	void SetIndeterminateLabel(const wchar_t *pText);
	void ShowActions(const wchar_t *pMessage, const wchar_t *pPrimary, const wchar_t *pSecondary);
	void HideActions();
	EAction RunActionLoop();

	// 左侧品牌区的版本行（例如 "VERSION 3.3"）；传空串就隐藏。
	void SetVersion(const wchar_t *pVersion);

	// 写入阶段标记：置位后关窗被忽略（中途停下会留下半个安装目录）。
	void SetWriting(bool Writing);

	// 下面两个函数可以从解压线程调用：内部只记状态并给窗口投消息。
	void SetStatus(const wchar_t *pText, bool Indeterminate);
	void SetProgress(float Progress);

	// 帧泵：调用方的消息循环每轮调一次 NeedsFrame/FrameTick。需要动画时
	// FrameTick 画一帧并 Present（内部会等垂直同步，自带节拍），静止时什么都不做。
	bool NeedsFrame();
	void FrameTick();

	// 本地验收用：循环播放「等待退出 → 校验 → 写入 → 完成」四个阶段。
	void RunDemo(void *pInstance, const wchar_t *pVersion, bool English);

	// 强制走 Win7 的 D2D1 软件路径（不走 D3D11/DXGI/DirectComposition）。
	// 正常运行时由后端探测自动决定，这个开关只用于验证降级分支。
	void ForceSoftwareBackend(bool Force);
}

#endif // QM_UPDATE_UPDATE_WINDOW_H
