#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WATERMARK_COMPOSITOR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WATERMARK_COMPOSITOR_H

#include <engine/image.h>

struct SQmWatermarkLayer
{
	// 位置表示旋转后包围盒在可移动空间中的比例，九宫格与拖动共用此坐标。
	int m_X = 1000;
	int m_Y = 1000;
	int m_Size = 35;
	// 水印本体四周的留白，占水印短边的百分比；增大时内容尺寸不变，选框向外扩张，
	// 对齐到图像边缘时通过它把内容自然推离边缘。
	int m_Padding = 0;
	int m_Opacity = 75;
	int m_Angle = 0;
	bool m_Tile = false;
	// 文字印章已按图像尺寸栅格化到最终像素大小；几何变换不再按总宽度拉伸，
	// 否则短文本会被放大成巨型字，而长文本反而显得小。
	bool m_NativeStampSize = false;
};

struct SQmWatermarkGeometry
{
	float m_Width, m_Height, m_Cos, m_Sin, m_BoundsWidth, m_BoundsHeight;
};

struct SQmWatermarkBounds
{
	float m_X, m_Y, m_Width, m_Height;
};

SQmWatermarkGeometry QmWatermarkGeometry(int Width, int Height, int StampWidth, int StampHeight, const SQmWatermarkLayer &Layer);
SQmWatermarkBounds QmWatermarkBounds(int Width, int Height, int LayerWidth, int LayerHeight, const SQmWatermarkLayer &Layer);
// 输入均为 RGBA；支持透明底图，按源覆盖规则合成，不修改图层像素。
bool QmCompositeWatermark(CImageInfo &Image, const CImageInfo &Stamp, const SQmWatermarkLayer &Layer);

#endif
