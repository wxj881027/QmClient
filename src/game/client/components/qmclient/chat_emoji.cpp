#include "chat_emoji.h"

#include "chat_emoji_render.h"

#include <engine/engine.h>

#include <game/client/gameclient.h>

void CQmChatEmoji::EnsureTextureLoaded(EQmChatEmoji Emoji) const
{
	if(!QmChatEmojiIsKnown(Emoji))
		return;
	if(m_LoadState.Request(Emoji))
		StartNextLoad();
}

void CQmChatEmoji::StartNextLoad() const
{
	m_LoadState.TryStart([&](EQmChatEmoji Emoji) { return QmCreateChatEmojiLoadJob(Storage(), Emoji); },
		[&](const std::shared_ptr<CQmChatEmojiLoadJob> &pJob) {
			pJob->NotifyOnCompletion(UpdateSignal());
			return Engine() && Engine()->TryAddJob(pJob);
		});
	// 解码交给任务池。已解码但本帧没有上传额度的纹理保留到下一轮。
	const auto &pJob = m_LoadState.Job();
	SetUpdateActive(pJob ? !UpdateSignal() || pJob->Finished() : m_LoadState.PendingCount() != 0);
}

void CQmChatEmoji::OnUpdate()
{
	m_LoadState.Poll([&] { return GameClient()->GpuUploadLimiter()->CanUpload(); },
		[&](CImageInfo &Image, EQmChatEmoji Emoji) {
			const auto Texture = Graphics()->LoadTextureRawMove(Image, 0, QmChatEmojiTexturePath(Emoji));
			if(!Texture.IsValid())
				return false;
			m_aTextures[static_cast<size_t>(Emoji) - 1] = Texture;
			GameClient()->GpuUploadLimiter()->OnUploaded();
			return true;
		});
	StartNextLoad();
}

void CQmChatEmoji::OnShutdown()
{
	SetUpdateActive(false);
	m_LoadState.Clear();
	for(IGraphics::CTextureHandle &Texture : m_aTextures)
	{
		if(Texture.IsValid())
			Graphics()->UnloadTexture(&Texture);
	}
}

bool CQmChatEmoji::CanRender(EQmChatEmoji Emoji) const
{
	if(!QmChatEmojiIsKnown(Emoji))
		return false;
	EnsureTextureLoaded(Emoji);
	const std::size_t TextureIndex = static_cast<std::size_t>(Emoji) - 1;
	return QmChatEmojiShouldRenderImage(Emoji, m_aTextures[TextureIndex].IsValid());
}

uint32_t CQmChatEmoji::ReadyMask(uint32_t Requested) const
{
	if(Requested == 0)
		return 0;
	uint32_t Ready = 0;
	for(const auto &Definition : QM_CHAT_EMOJI_DEFINITIONS)
	{
		const uint32_t Bit = QmChatEmojiBit(Definition.m_Emoji);
		if((Requested & Bit) && CanRender(Definition.m_Emoji))
			Ready |= Bit;
	}
	return Ready;
}

void CQmChatEmoji::Render(EQmChatEmoji Emoji, float X, float Y, float Width, float Height, float Alpha) const
{
	if(!CanRender(Emoji))
		return;

	const std::size_t TextureIndex = static_cast<std::size_t>(Emoji) - 1;
	QmRenderChatEmoji(*Graphics(), m_aTextures[TextureIndex], X, Y, Width, Height, Alpha);
}
