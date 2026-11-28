// 公模鼠标外形：3D 实体与设置页顶视图共用同一份比例。
// 这里只验证几何契约，不碰绘制层。
#include <game/client/components/qmclient/keyboard3d/mouse_shape.h>

#include <gtest/gtest.h>

#include <cmath>

using namespace qm_mouse_shape;

namespace
{
	constexpr float LEN = 3.44f;

	float HalfW(const float T)
	{
		return HalfWidth(T) * LEN;
	}
} // namespace

// 尾部必须明显窄于腰部。上一轮 3D 版本的尾巴比腰还宽，实机看就是「后边变肥了」
// 的梨形；这条断言把「公模鼠标」的比例钉死。
TEST(QmMouseShape, TailIsNarrowerThanBellySoTheSilhouetteIsNotPearShaped)
{
	const float Belly = HalfW(BELLY_T);
	const float Tail = HalfW(TAIL_SHOULDER_T);
	const float Nose = HalfW(NOSE_T);
	EXPECT_GT(Belly, Tail);
	EXPECT_GT(Tail, Belly * 0.70f) << "tail must still read as a mouse, not a cone";
	EXPECT_GT(Tail, Nose * 0.85f) << "tail is broader than the nose on a real mouse";

	// 单调性：从鼻尖到腰线不能回缩，从腰线到尾端不能回涨。
	float Prev = HalfW(0.0f);
	for(int i = 1; i <= 40; ++i)
	{
		const float T = static_cast<float>(i) / 40.0f * BELLY_T;
		const float Cur = HalfW(T);
		EXPECT_GE(Cur, Prev - 1e-4f) << "width dips on the way to the belly at T=" << T;
		Prev = Cur;
	}
	Prev = HalfW(BELLY_T);
	for(int i = 1; i <= 40; ++i)
	{
		const float T = BELLY_T + static_cast<float>(i) / 40.0f * (1.0f - BELLY_T);
		const float Cur = HalfW(T);
		EXPECT_LE(Cur, Prev + 1e-4f) << "width grows again toward the tail at T=" << T;
		Prev = Cur;
	}
}

// 两端不能收成零宽：零宽截面会让曲面包边退化成三角扇（底部那根刺）。
TEST(QmMouseShape, BothTipsKeepASolidChordInsteadOfCollapsingToAPoint)
{
	EXPECT_GT(HalfW(0.0f), 0.05f);
	EXPECT_GT(HalfW(1.0f), 0.05f);
	// 端点宽度也要够大：只有一两毫米的宽度仍然会在低角度读成尖刺。
	EXPECT_GT(HalfW(0.0f) / HalfW(BELLY_T), 0.25f);
	EXPECT_GT(HalfW(1.0f) / HalfW(BELLY_T), 0.20f);
}

// 侧壁法线必须连续：用相邻段差估法线时，每段接缝都会翻面，低角度看是一排明暗
// 交替的三角（也是「模型粗糙」的来源之一）。
// 椭圆鼻弧在端点处切线趋近竖直，法线在那里本来就旋转最快 —— 这是圆弧收头的
// 真实几何，不是缺陷。断言因此分两档：端头之外要求相邻样本几乎同向；端头处
// 至少不许出现反向（反向才是真正的翻面）。
TEST(QmMouseShape, SideNormalsNeverFlipAndStaySmoothAwayFromTheTips)
{
	float PrevX = 1.0f, PrevY = 0.0f;
	for(int i = 0; i <= 400; ++i)
	{
		const float T = static_cast<float>(i) / 400.0f;
		const vec2 N = SideNormalXZ(T, 1.0f);
		EXPECT_NEAR(std::sqrt(N.x * N.x + N.y * N.y), 1.0f, 1e-3f) << "normal must be unit length at T=" << T;
		EXPECT_GT(N.x, 0.0f) << "right-side normal must point outward at T=" << T;
		const float Dot = N.x * PrevX + N.y * PrevY;
		EXPECT_GT(Dot, 0.0f) << "normal reverses direction (a real seam) at T=" << T;
		if(T > 0.06f && T < 0.94f)
			EXPECT_GT(Dot, 0.90f) << "normal jumps between adjacent samples at T=" << T;
		PrevX = N.x;
		PrevY = N.y;
	}
}

// 顶面高度：中脊高于侧沿，鼻尖明显低于腰线（真实鼠标前低后高）。
TEST(QmMouseShape, SpineSitsAboveTheEdgeAndRisesTowardTheMiddle)
{
	for(int i = 0; i <= 20; ++i)
	{
		const float T = static_cast<float>(i) / 20.0f;
		EXPECT_GT(SpineHeight(T), EdgeHeight(T)) << "spine must crown above the side edge at T=" << T;
	}
	const float NoseCenter = SurfacePoint(0.0f, 0.0f, false).y;
	const float BellyCenter = SurfacePoint(BELLY_T, 0.0f, false).y;
	EXPECT_GT(BellyCenter, NoseCenter * 1.5f) << "the belly must be clearly taller than the nose";
}

// 顶面边缘必须正好落在平面轮廓上：3D 侧壁与顶面共用同一条边界，否则会出现
// 侧壁比顶面宽/窄的错位（「模型错位」的直接来源）。
TEST(QmMouseShape, SurfaceEdgeLandsExactlyOnThePlanformOutline)
{
	for(int i = 0; i <= 20; ++i)
	{
		const float T = static_cast<float>(i) / 20.0f;
		for(const float U : {-1.0f, 1.0f})
		{
			const vec3 P = SurfacePoint(T, U, false);
			EXPECT_NEAR(std::abs(P.x), HalfWidth(T), 1e-4f) << "edge point left the outline at T=" << T;
			EXPECT_NEAR(P.z, T - 0.5f, 1e-4f) << "edge point drifted along the length at T=" << T;
		}
	}
}

// 按键板与滚轮落在轮廓内部：上一版按键板范围是独立常数，轮廓一变就戳到壳体外面。
TEST(QmMouseShape, ButtonPlateAndWheelStayInsideTheOutline)
{
	ASSERT_LT(BUTTON_FRONT_T, BUTTON_BACK_T);
	ASSERT_LT(BUTTON_INNER_U, BUTTON_OUTER_U);
	for(const float T : {BUTTON_FRONT_T, BUTTON_BACK_T})
	{
		for(const float U : {-BUTTON_OUTER_U, BUTTON_OUTER_U})
		{
			const vec3 P = SurfacePoint(T, U, false);
			EXPECT_LE(std::abs(P.x), HalfWidth(T) + 1e-4f) << "button plate pokes out of the shell at T=" << T;
		}
	}
	EXPECT_GT(HalfWidth(WHEEL_CENTER_T), WHEEL_WIDTH) << "wheel is wider than the shell at its own position";
	EXPECT_LT(WHEEL_CENTER_T, BUTTON_FRONT_T + (BUTTON_BACK_T - BUTTON_FRONT_T) * 0.5f) << "wheel sits on the front half";
}

// 顶视图比例：长宽比必须和 3D 一致，否则设置页示意图和实机模型不是同一只鼠标。
TEST(QmMouseShape, WidthAspectMatchesThePlanformBelly)
{
	EXPECT_NEAR(WIDTH_ASPECT, 2.0f * HALF_W_BELLY, 1e-6f);
	// 公模鼠标大致 1 : 1.8 ~ 1 : 1.9（宽 : 长）。
	const float Aspect = WIDTH_ASPECT;
	EXPECT_GT(Aspect, 0.50f);
	EXPECT_LT(Aspect, 0.60f);
}
