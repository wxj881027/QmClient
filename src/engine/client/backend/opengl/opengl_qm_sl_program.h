// This file can be included several times.
#if (!defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_OPENGL_QM_SL_PROGRAM_H)) || \
	(defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_OPENGL_QM_SL_PROGRAM_H_AS_ES))

#if !defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_OPENGL_QM_SL_PROGRAM_H)
#define ENGINE_CLIENT_BACKEND_OPENGL_OPENGL_QM_SL_PROGRAM_H
#endif

#if defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_OPENGL_QM_SL_PROGRAM_H_AS_ES)
#define ENGINE_CLIENT_BACKEND_OPENGL_OPENGL_QM_SL_PROGRAM_H_AS_ES
#endif

#include "opengl_sl_program.h"

class CGLSLMediaIslandSdfProgram : public CGLSLTWProgram
{
public:
	CGLSLMediaIslandSdfProgram() :
		m_LocData(-1)
	{
	}

	int m_LocData;
};

class CGLSLRoundedRectSdfProgram : public CGLSLTWProgram
{
public:
	CGLSLRoundedRectSdfProgram() :
		m_LocData(-1)
	{
	}

	int m_LocData;
	unsigned m_BatchCapacity = 1;
};

class CGLSLProceduralRingProgram : public CGLSLTWProgram
{
public:
	static constexpr int ATTR_UV = 0;
	static constexpr int ATTR_POS_01 = 1;
	static constexpr int ATTR_POS_23 = 2;
	static constexpr int ATTR_RING = 3;
	static constexpr int ATTR_COLOR = 4;
};

class CGLSLProceduralEntityProgram : public CGLSLTWProgram
{
public:
	static constexpr int ATTR_UV = 0;
	static constexpr int ATTR_BOUNDS = 1;
	static constexpr int ATTR_MATERIAL = 2;

	CGLSLProceduralEntityProgram() :
		m_LocParams(-1)
	{
	}

	int m_LocParams;
};

class CGLSLGaussianBlurProgram : public CGLSLTWProgram
{
public:
	CGLSLGaussianBlurProgram() :
		m_LocTexelOffset(-1),
		m_LocRadius(-1),
		m_LocMode(-1),
		m_LocPass(-1),
		m_LocWeights(-1)
	{
	}

	int m_LocTexelOffset;
	int m_LocRadius;
	int m_LocMode;
	int m_LocPass;
	int m_LocWeights;
};

class CGLSLRender3DProgram : public CGLSLTWProgram
{
public:
	int m_LocViewProj = -1;
	int m_LocModel = -1;
	int m_LocPressScale = -1;
	int m_LocKeyPress = -1;
	int m_LocCameraPos = -1;
	int m_LocLightDir = -1;
	int m_LocLightColor = -1;
	int m_LocSkyColor = -1;
	int m_LocGroundColor = -1;
	int m_LocExposure = -1;
	int m_LocKeyBrightness = -1;
	int m_LocHoverKey = -1;
	int m_LocSelectedKey = -1;
	int m_LocUseAtlas = -1;
	int m_LocAtlas = -1;
	int m_LocKeyColor = -1;
};

#endif
