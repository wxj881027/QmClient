#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_MESH_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_MESH_H

#include "mouse_shape.h"

#include <cstdint>
#include <string>
#include <vector>

// 公模鼠标的十四个 MouseCAD 实体 + 一条分型缝密封条：mesh 生成函数的逐条移植。
//
// mouse_shape.h 只给「曲面」，这一层给「零件」——机身主壳、左右主键、滚轮
// 槽内衬、滚轮胎与轮毂、前后侧键、底壳、传感器镜片、底部 DIY 键与电源开关、
// 特氟龙脚贴、前置 Type-C。零件边界、倒角、包边、UV 全部照抄 TS 版，
// 不做「按图片重画」的近似。seam_gasket 是本库补的第十五件：MouseCAD 靠不参与
// 渲染的内部微动支架挡住下裙顶沿与按键底面之间那道 0.46mm 的开口，本库没有
// 那层内构件，低角度会透过缝看到下裙内侧的回折唇，所以沿整圈腰线补一条暗色
// 胶条把缝封住；它不改变任何外轮廓。
//
// 输出是毫米制的独立零件缓冲，调用方负责换世界单位、取色与合并到渲染网格。
namespace qm_mouse_mesh
{
	// 与 MouseCAD 的 MaterialRole 一一对应，只用来决定颜色与材质档。
	enum class ERole
	{
		SHELL,
		BUTTON,
		WHEEL_TIRE,
		WHEEL_CORE,
		SIDE_BUTTON,
		ACCENT_TRIM,
		BASE,
		SKATE,
		SENSOR_LENS,
		PORT_METAL,
		BOTTOM_ACCENT,
	};

	// 三角面索引 + 顶点缓冲。法线由 build() 统一按面积加权算好，全部朝外。
	struct SRawMesh
	{
		std::string m_PartId;
		ERole m_Role = ERole::SHELL;
		// 三个 float 一组：位置 / 法线；两个 float 一组：UV
		std::vector<float> m_vPositions;
		std::vector<float> m_vNormals;
		std::vector<float> m_vUvs;
		std::vector<uint32_t> m_vIndices;

		bool Empty() const { return m_vIndices.empty(); }
	};

	struct SModel
	{
		std::vector<SRawMesh> m_vParts;
		// 全部零件的毫米包围盒
		float m_MinX = 0.0f, m_MaxX = 0.0f;
		float m_MinY = 0.0f, m_MaxY = 0.0f;
		float m_MinZ = 0.0f, m_MaxZ = 0.0f;
	};

	enum class ELod
	{
		LOW,
		MEDIUM,
		HIGH,
	};

	// 生成整只鼠标（14 件 MouseCAD 零件 + 1 条分型缝密封条，毫米制）。
	// 同一份参数下结果确定，可重复调用。
	SModel Generate(const qm_mouse_shape::SParams &Params, const ELod Lod = ELod::MEDIUM);

	// 按 partId 找零件，找不到返回 nullptr。调用方用它取某个按键的拾取盒。
	const SRawMesh *FindPart(const SModel &Model, const char *pPartId);
} // namespace qm_mouse_mesh

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_MESH_H
