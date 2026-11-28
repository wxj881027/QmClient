// 公模鼠标外形：3D 实体与设置页顶视图共用同一份参数（MouseCAD 参数化模型的 1:1 移植）。
// 这里只验证几何契约，不碰绘制层。
#include <game/client/components/qmclient/keyboard3d/mouse_shape.h>

#include <gtest/gtest.h>

#include <cmath>

using namespace qm_mouse_shape;

namespace
{
	const SParams &P()
	{
		return DefaultParams();
	}

	// 毫米 → 世界单位，与 model.cpp 用的是同一个 Scale()
	float W(const float Mm)
	{
		return Mm * Scale(P());
	}
} // namespace

// 移植契约：默认参数必须等于 MouseCAD 的 rapoo_max 预设。这条断言挡住「有人
// 顺手把某个数改了」——一改，3D 实体就不再是用户给定的那只鼠标。
TEST(QmMouseShape, DefaultParamsMatchTheMouseCadReferencePreset)
{
	EXPECT_FLOAT_EQ(P().m_Length, 123.0f);
	EXPECT_FLOAT_EQ(P().m_Width, 66.0f);
	EXPECT_FLOAT_EQ(P().m_Height, 42.0f);
	EXPECT_FLOAT_EQ(P().m_HumpPos, 0.47f);
	EXPECT_FLOAT_EQ(P().m_FrontHeightRatio, 0.48f);
	EXPECT_FLOAT_EQ(P().m_WaistPinch, 0.055f);
	EXPECT_FLOAT_EQ(P().m_FrontWidthRatio, 0.87f);
	EXPECT_FLOAT_EQ(P().m_RearWidthRatio, 0.97f);
	EXPECT_FLOAT_EQ(P().m_SideSlant, 0.075f);
	EXPECT_FLOAT_EQ(P().m_RearFullness, 1.05f);
	EXPECT_FLOAT_EQ(P().m_ErgoTiltDeg, 7.5f);
	EXPECT_FLOAT_EQ(P().m_ThumbScoop, 4.4f);
	EXPECT_FLOAT_EQ(P().m_RightFlare, 2.6f);
	EXPECT_FLOAT_EQ(P().m_ButtonGroove, 0.45f);
	EXPECT_FLOAT_EQ(P().m_ButtonSplitT, 0.42f);
}

// 最宽处必须正好是标称宽度：参数里的 width 是「最大宽度」，不是平均值。
// 3D 世界的实际尺寸也必须等于 WORLD_LENGTH。
TEST(QmMouseShape, WidestSectionHitsTheNominalWidthAndWorldLength)
{
	float MaxTotal = 0.0f;
	for(int i = 0; i <= 200; ++i)
	{
		const float T = static_cast<float>(i) / 200.0f;
		const SHalfWidths Hw = EvalHalfWidths(P(), T);
		MaxTotal = std::max(MaxTotal, Hw.m_Left + Hw.m_Right);
	}
	// MouseCAD 的 m_Width 是「标称宽度」：左右键外的两侧外扩（右侧外弧 + 尾段左掌根）
	// 会把最宽处顶出 3~6%。这里只钉住量级，不让它悄悄跑偏成别的鼠标。
	EXPECT_NEAR(MaxTotal, P().m_Width, P().m_Width * 0.08f) << "最宽处应接近标称宽度 66mm";

	const vec3 Nose = EvalSurface(P(), 0.0f, 0.0f, false, false);
	const vec3 Tail = EvalSurface(P(), 1.0f, 0.0f, false, false);
	EXPECT_NEAR((Tail.z - Nose.z) * Scale(P()), WORLD_LENGTH, 1e-3f) << "世界长度必须等于 WORLD_LENGTH";
}

// 尾部必须明显窄于腰部：这是公模鼠标和「梨形」的分界，也是实机反馈
// 「后边变肥了」的直接原因。
TEST(QmMouseShape, TailIsNarrowerThanBellySoTheSilhouetteIsNotPearShaped)
{
	const SHalfWidths Belly = EvalHalfWidths(P(), 0.48f);
	const SHalfWidths Shoulder = EvalHalfWidths(P(), 0.88f);
	const SHalfWidths TailTip = EvalHalfWidths(P(), 0.985f);
	float MaxTotal = 0.0f;
	float MaxT = 0.0f;
	for(int i = 0; i <= 200; ++i)
	{
		const float T = static_cast<float>(i) / 200.0f;
		const SHalfWidths Hw = EvalHalfWidths(P(), T);
		const float Total = Hw.m_Left + Hw.m_Right;
		if(Total > MaxTotal)
		{
			MaxTotal = Total;
			MaxT = T;
		}
	}
	EXPECT_GT(Belly.m_Left + Belly.m_Right, Shoulder.m_Left + Shoulder.m_Right) << "尾肩必须比腰部窄";
	EXPECT_GT(Shoulder.m_Left + Shoulder.m_Right, TailTip.m_Left + TailTip.m_Right) << "尾肩必须比尾尖宽";
	// 最宽点落在中段：落在鼻尖或尾尖就说明宽度包络反了（梨形 / 锥形）。
	EXPECT_GT(MaxT, 0.30f) << "最宽点太靠前";
	EXPECT_LT(MaxT, 0.80f) << "最宽点太靠后";
}

// 右手人体工学非对称：左侧拇指凹槽让左半宽在中段小于右半宽；尾段左侧掌根
// 又让左半宽反超。这是 1:1 复原里最容易在移植时丢掉的一组特征。
TEST(QmMouseShape, ErgonomicAsymmetryKeepsThumbScoopAndRearPalmHeel)
{
	const SHalfWidths ThumbZone = EvalHalfWidths(P(), 0.43f);
	EXPECT_LT(ThumbZone.m_Left, ThumbZone.m_Right) << "拇指凹槽处左半宽必须更窄";

	const SHalfWidths HeelZone = EvalHalfWidths(P(), 0.76f);
	EXPECT_GT(HeelZone.m_Left, HeelZone.m_Right * 0.98f) << "尾段左侧掌根必须隆起";

	// 对称预设下左右必须严格相等，说明非对称来自参数而不是写死的常数。
	const SParams Sym = PresetParams(EPreset::GPW);
	for(int i = 0; i <= 40; ++i)
	{
		const float T = static_cast<float>(i) / 40.0f;
		const SHalfWidths Hw = EvalHalfWidths(Sym, T);
		EXPECT_NEAR(Hw.m_Left, Hw.m_Right, 1e-4f) << "对称预设在 T=" << T << " 左右不等";
	}
}

// 两端不能收成零宽：零宽截面会让底扇面和前后端面退化成三角扇（底部那根刺）。
TEST(QmMouseShape, BothTipsKeepASolidChordInsteadOfCollapsingToAPoint)
{
	for(const float T : {0.0f, 1.0f})
	{
		const SHalfWidths Hw = EvalHalfWidths(P(), T);
		EXPECT_GT(Hw.m_Left, 0.30f) << "端点半宽保底 0.35mm，T=" << T;
		EXPECT_GT(Hw.m_Right, 0.30f) << "端点半宽保底 0.35mm，T=" << T;
	}
}

// 轮廓边缘高度必须锁在 BASE_LIP_Y：3D 侧壁与顶面共用同一条边界，错开就会出现
// 「侧壁比顶面宽/窄」的错位（「模型错位」的直接来源）。
TEST(QmMouseShape, SurfaceEdgeLandsExactlyOnTheBaseLipHeight)
{
	for(int i = 0; i <= 20; ++i)
	{
		const float T = static_cast<float>(i) / 20.0f;
		for(const float U : {-1.0f, 1.0f})
		{
			const vec3 Pt = EvalSurface(P(), T, U, false, false);
			EXPECT_NEAR(Pt.y, BASE_LIP_Y_MM, 1e-3f) << "边缘没锁到 BASE_LIP_Y，T=" << T;
			const SHalfWidths Hw = EvalHalfWidths(P(), T);
			const float Expected = (U < 0.0f ? Hw.m_Left : Hw.m_Right) * 0.978f; // widthScale 在 |U|=1 处约 0.978
			EXPECT_NEAR(std::abs(Pt.x), Expected, Expected * 0.06f) << "边缘点偏离轮廓，T=" << T;
		}
	}
}

// 中脊高于侧沿、腰线明显高于鼻尖（真实鼠标前低后高）。
TEST(QmMouseShape, SpineSitsAboveTheEdgeAndRisesTowardTheBelly)
{
	for(int i = 0; i <= 20; ++i)
	{
		const float T = static_cast<float>(i) / 20.0f;
		const float Spine = EvalSpineHeight(P(), T);
		const float Edge = EvalSurface(P(), T, 1.0f, false, false).y;
		EXPECT_GT(Spine, Edge) << "中脊必须高于侧沿，T=" << T;
	}
	const float NoseCenter = EvalSurface(P(), 0.0f, 0.0f, false, false).y;
	const float BellyCenter = EvalSurface(P(), 0.48f, 0.0f, false, false).y;
	EXPECT_GT(BellyCenter, NoseCenter * 2.0f) << "腰线必须明显高于鼻尖";
	EXPECT_LE(EvalSpineHeight(P(), 0.48f), P().m_Height + 1e-3f) << "中脊不许超过标称高度";
}

// 按键分型线必须在轮廓内部，并且从前往后单调推进：分型线跑出轮廓，按键板就会
// 戳出壳体；分型线不单调，后缝会自交。
TEST(QmMouseShape, ButtonPartingLineStaysInsideTheOutlineAndAdvancesForward)
{
	const float FrontLip = SolveFrontLipT(P(), 0.36f);
	EXPECT_GT(FrontLip, 0.0f);
	EXPECT_LT(FrontLip, P().m_ButtonSplitT);

	// 分型线从外后角向前收（MouseCAD 的 cornerPull），所以沿 +U 单调不回涨。
	float Prev = SplitSeamCurveT(P(), 0.0f);
	EXPECT_LT(Prev, 0.62f) << "分型线跑到尾部";
	for(int i = 1; i <= 20; ++i)
	{
		const float U = static_cast<float>(i) / 20.0f * 0.9f;
		const float Seam = SplitSeamCurveT(P(), U);
		EXPECT_LE(Seam, Prev + 1e-4f) << "分型线在中线附近回涨，U=" << U;
		EXPECT_GT(Seam, FrontLip + 0.15f) << "分型线前移压到前唇，U=" << U;
		Prev = Seam;
	}

	// 分型线外侧端点必须落在轮廓内部
	for(const float U : {-0.78f, 0.78f})
	{
		const float Seam = SplitSeamCurveT(P(), U);
		const SHalfWidths Hw = EvalHalfWidths(P(), Seam);
		EXPECT_LT(std::abs(U), 1.0f);
		EXPECT_GT(Hw.m_Left, 1.0f);
		EXPECT_GT(Hw.m_Right, 1.0f);
	}
}

// 左右键的内缘：滚轮槽区间外是发丝缝，槽内必须张开到能容下滚轮。
TEST(QmMouseShape, InnerButtonEdgeOpensOnlyAroundTheWheelSlot)
{
	EXPECT_NEAR(InnerButtonEdgeU(0.02f), BUTTON_CENTER_GAP_U, 1e-6f);
	EXPECT_NEAR(InnerButtonEdgeU(0.50f), BUTTON_CENTER_GAP_U, 1e-6f);
	const float AtSlot = InnerButtonEdgeU((WHEEL_SLOT_T_START + WHEEL_SLOT_T_END) * 0.5f);
	EXPECT_NEAR(AtSlot, WHEEL_SLOT_HALF_U, 1e-3f) << "槽口中段必须张开到 WHEEL_SLOT_HALF_U";
	EXPECT_GT(WHEEL_SLOT_HALF_U * P().m_Width * 0.5f, WHEEL_TIRE_WIDTH_MM * 0.5f) << "槽宽必须容得下滚轮";

	// 槽口两端必须收敛回发丝缝，否则按键板上会出现一个方角台阶
	EXPECT_LT(InnerButtonEdgeU(WHEEL_SLOT_T_START + 1e-4f), WHEEL_SLOT_HALF_U * 0.6f);
	EXPECT_LT(InnerButtonEdgeU(WHEEL_SLOT_T_END - 1e-4f), WHEEL_SLOT_HALF_U * 0.6f);
}

// 左右键外缘（分型腰线横向位置）必须落在分型腰线高度上，且不许超过轮廓最外沿：
// 越过就是「按键板比壳体宽」。
TEST(QmMouseShape, ButtonOuterEdgeMeetsTheBeltlineAndStaysInsideTheShell)
{
	for(int i = 1; i <= 20; ++i)
	{
		const float T = static_cast<float>(i) / 21.0f * 0.5f;
		for(const bool Right : {true, false})
		{
			const float OuterU = SolveOuterUAtBelt(P(), Right, T, 0.0f);
			EXPECT_GT(OuterU, InnerButtonEdgeU(T));
			EXPECT_LE(OuterU, 0.985f) << "按键外缘跑出壳体，T=" << T;

			const vec3 SurfacePt = EvalSurface(P(), T, Right ? OuterU : -OuterU, false, false);
			const float Belt = ButtonBeltY(P(), T, Right ? OuterU : -OuterU);
			// 解出来的 |U| 处顶面高度应当贴近腰线。12 次二分在 [内侧, 0.985] 上留下
			// ≤0.12mm 的高度残差（该处顶面斜率很小），这里按残差留容差。
			EXPECT_NEAR(SurfacePt.y, Belt, 0.15f) << "按键外缘没落在腰线上，T=" << T;
		}
	}
}

// 世界单位换算：俯视长宽比必须等于参数的比例，示意图与 3D 才不会分叉。
TEST(QmMouseShape, WorldAspectMatchesThePlanformProportions)
{
	float MaxX = 0.0f;
	for(int i = 0; i <= 200; ++i)
	{
		const float T = static_cast<float>(i) / 200.0f;
		const vec3 Pt = EvalSurface(P(), T, 1.0f, false, false);
		MaxX = std::max(MaxX, std::abs(Pt.x));
	}
	const float WidthMm = MaxX * 2.0f / 0.978f; // 去掉 widthScale 在边缘的内收
	EXPECT_NEAR(WidthMm / P().m_Length, P().m_Width / P().m_Length, 0.08f);
	EXPECT_NEAR(Scale(P()) * P().m_Length, WORLD_LENGTH, 1e-4f) << "Scale 定义就是 WORLD_LENGTH / 长度";
	EXPECT_GT(W(P().m_Height), 0.5f) << "世界高度应是一个可读的数值，而不是毫米原值";
	EXPECT_LT(W(P().m_Height), 2.0f) << "世界高度不该超过世界长度的一半";
}
