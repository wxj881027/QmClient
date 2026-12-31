#include "skin.h"

#include <base/dbg.h>
#include <base/math.h>
#include <base/system.h>

#include <game/client/components/qmclient/qm_skin_outline.h>

#include <iterator>
#include <limits>

void CSkin::CSkinTextures::Reset()
{
	m_Body = IGraphics::CTextureHandle();
	m_BodyOutline = IGraphics::CTextureHandle();
	m_Feet = IGraphics::CTextureHandle();
	m_FeetOutline = IGraphics::CTextureHandle();
	m_Hands = IGraphics::CTextureHandle();
	m_HandsOutline = IGraphics::CTextureHandle();
	for(auto &Eye : m_aEyes)
	{
		Eye = IGraphics::CTextureHandle();
	}
	m_QmBodyOutline.reset();
	m_QmFeetOutline.reset();
	m_QmChatAvatar.reset();
}

IGraphics::CTextureHandle &CSkin::TextureSlot(size_t Slot)
{
	dbg_assert(Slot < NUM_TEXTURE_SLOTS, "Invalid skin texture slot");
	auto &Variant = Slot < SPRITES_PER_VARIANT ? m_OriginalSkin : m_ColorableSkin;
	const size_t Index = Slot % SPRITES_PER_VARIANT;
	switch(Index)
	{
	case 0: return Variant.m_Body;
	case 1: return Variant.m_BodyOutline;
	case 2: return Variant.m_Feet;
	case 3: return Variant.m_FeetOutline;
	case 4: return Variant.m_Hands;
	case 5: return Variant.m_HandsOutline;
	default: return Variant.m_aEyes[Index - 6];
	}
}

void CSkin::UnloadTextures(IGraphics *pGraphics)
{
	for(size_t Slot = 0; Slot < NUM_TEXTURE_SLOTS; ++Slot)
	{
		auto &Texture = TextureSlot(Slot);
		if(Texture.IsValid() && (m_TextureAliases & (1u << Slot)) == 0)
			pGraphics->UnloadTexture(&Texture);
		Texture.Invalidate();
	}
	m_TextureAliases = 0;
	for(auto *pVariant : {&m_OriginalSkin, &m_ColorableSkin})
	{
		if(pVariant->m_QmBodyOutline)
			pVariant->m_QmBodyOutline->Unload(pGraphics);
		if(pVariant->m_QmFeetOutline)
			pVariant->m_QmFeetOutline->Unload(pGraphics);
		pVariant->m_QmChatAvatar.reset();
	}
}

CSkin::CSkinMetricVariableInt::operator int() const
{
	return m_Value;
}

CSkin::CSkinMetricVariableInt &CSkin::CSkinMetricVariableInt::operator=(int NewVal)
{
	m_Value = std::min(m_Value, NewVal);
	return *this;
}

CSkin::CSkinMetricVariableInt::CSkinMetricVariableInt()
{
	Reset();
}

void CSkin::CSkinMetricVariableInt::Reset()
{
	m_Value = std::numeric_limits<int>::max();
}

CSkin::CSkinMetricVariableSize::operator int() const
{
	return m_Value;
}

CSkin::CSkinMetricVariableSize &CSkin::CSkinMetricVariableSize::operator=(int NewVal)
{
	m_Value = std::max(m_Value, NewVal);
	return *this;
}

CSkin::CSkinMetricVariableSize::CSkinMetricVariableSize()
{
	Reset();
}

void CSkin::CSkinMetricVariableSize::Reset()
{
	m_Value = std::numeric_limits<int>::lowest();
}

float CSkin::CSkinMetricVariable::WidthNormalized() const
{
	return (float)m_Width / (float)m_MaxWidth;
}

float CSkin::CSkinMetricVariable::HeightNormalized() const
{
	return (float)m_Height / (float)m_MaxHeight;
}

float CSkin::CSkinMetricVariable::OffsetXNormalized() const
{
	return (float)m_OffsetX / (float)m_MaxWidth;
}

float CSkin::CSkinMetricVariable::OffsetYNormalized() const
{
	return (float)m_OffsetY / (float)m_MaxHeight;
}

void CSkin::CSkinMetricVariable::Reset()
{
	m_Width.Reset();
	m_Height.Reset();
	m_OffsetX.Reset();
	m_OffsetY.Reset();
	m_MaxWidth.Reset();
	m_MaxHeight.Reset();
}

CSkin::CSkinMetrics::CSkinMetrics()
{
	Reset();
}

void CSkin::CSkinMetrics::Reset()
{
	m_Body.Reset();
	m_Feet.Reset();
	m_Hand = {};
}

bool CSkin::operator<(const CSkin &Other) const
{
	return str_comp(m_aName, Other.m_aName) < 0;
}

bool CSkin::operator==(const CSkin &Other) const
{
	return !str_comp(m_aName, Other.m_aName);
}

CSkin::CSkin(const char *pName)
{
	str_copy(m_aName, pName);
}

// has to be kept in sync with m_aSkinNameRestrictions
bool CSkin::IsValidName(const char *pName)
{
	if(!pName[0] || str_length(pName) >= MAX_SKIN_LENGTH)
		return false;

	// 同一名称会被角色维护和容器查找反复验证。只复用完整字节相同的成功结果。
	static thread_local char s_aaValidNames[256][MAX_SKIN_LENGTH] = {};
	auto &aName = s_aaValidNames[str_quickhash(pName) % std::size(s_aaValidNames)];
	if(str_comp(aName, pName) == 0)
		return true;
	if(!str_valid_filename(pName))
		return false;
	str_copy(aName, pName);
	return true;
}

const char CSkin::m_aSkinNameRestrictions[] = "Skin names must be valid filenames shorter than 24 characters.";
