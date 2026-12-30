#ifndef GAME_CLIENT_QMUI_QMTEXTUREFADE_H
#define GAME_CLIENT_QMUI_QMTEXTUREFADE_H

#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/QmMotion.h>
#include <game/client/QmUi/UiTokens.h>

#include <cstdint>
#include <unordered_map>

namespace qm_motion
{
	// 异步或首次使用才上传的纹理按句柄（id + generation）记录首次绘制时刻。
	// 同一纹理在多个按钮/卡片间共用一次淡入；重新上传会换 generation，自然重播。
	// 测量趟只读，不写入首次绘制时刻。
	inline float ResolveTextureAppearFade(const IGraphics::CTextureHandle &Texture, bool MeasurementOnly = false)
	{
		if(!Texture.IsValid() || Texture.IsNullTexture())
			return 1.0f;
		static std::unordered_map<uint64_t, int64_t> s_aAppearStarts;
		const uint64_t Key = (static_cast<uint64_t>(Texture.Generation()) << 32) | static_cast<uint32_t>(Texture.Id());
		int64_t &AppearStart = s_aAppearStarts[Key];
		return ResolveSmoothAppearFade(&AppearStart, time_get(), time_freq(), g_Config.m_QmUiMotionLevel,
			ui_token::motion::ASSETS_CARD_APPEAR_FADE, ui_token::motion::ASSETS_CARD_APPEAR_FADE_REDUCED, MeasurementOnly);
	}
} // namespace qm_motion

#endif
