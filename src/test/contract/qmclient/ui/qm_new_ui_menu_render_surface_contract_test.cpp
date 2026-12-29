// QmNewUi 菜单源码合同：render 圆角表面几何与共享绘制路径。运行时行为保留在 qm_new_ui_menu_branch_test.cpp.
#include <engine/client/backend/vulkan/backend_vulkan.h>
#include <engine/client/backend_sdl.h>
#include <engine/client/plausible_sizes.h>
#include <engine/client/rounded_rect_geometry.h>
#include <engine/storage.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/components/camera.h>
#include <game/client/components/controls.h>
#include <game/client/components/menus.h>
#include <game/client/components/nameplate_text_effects.h>
#include <game/client/components/nameplates.h>
#include <game/client/components/qmclient/axiom_auto_login.h>
#include <game/client/components/tclient/statusbar.h>
#include <game/client/components/tooltips.h>
#include <game/client/prediction/gameworld.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <gtest/gtest.h>
#include <test/support/qmclient_source_contract_test.h>
#include <test/test.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <regex>
#include <sstream>
#include <string>

namespace
{

	// Vulkan 用结构数组，OpenGL 用等长的连续 vec4。只统一下标前缀，保留实际地址与所有计算。
	std::string NormalizeRoundedParameters(std::string Shader)
	{
		const std::string Prefix = "gRoundedRectSdfData[";
		for(const std::string Source : {"gBatch.gRects[vInstance].gRoundedRectSdfData[", "gRoundedBatch[vBase + "})
		{
			size_t Position = 0;
			while((Position = Shader.find(Source, Position)) != std::string::npos)
			{
				Shader.replace(Position, Source.size(), Prefix);
				Position += Prefix.size();
			}
		}
		return Shader;
	}

	[[maybe_unused]] size_t CountRoundedRectDirectCalls(const std::string &Source)
	{
		const std::regex CallRegex("Graphics\\(\\)->DrawRect(Ext|Ext4|4)?\\([^;]{0,260}IGraphics::CORNER_(ALL|TL|TR|BL|BR|L|R|T|B)");
		size_t Count = 0;
		for(std::sregex_iterator It(Source.begin(), Source.end(), CallRegex), End; It != End; ++It)
			++Count;
		return Count;
	}

} // namespace

TEST(QmNewUiMenuRenderSurfaceContract, ShutdownReleasesUiResourcesBeforeRendererProviders)
{
	const std::string NameplatesSource = ReadTextFile("src/game/client/components/nameplates.cpp");
	const std::string NameplatesHeader = ReadTextFile("src/game/client/components/nameplates.h");
	const std::string UiSource = ReadTextFile("src/game/client/ui.cpp");
	const std::string UiHeader = ReadTextFile("src/game/client/ui.h");
	const std::string GameClientSource = ReadTextFile("src/game/client/gameclient.cpp");

	const std::string NameplatesShutdown = FunctionBody(NameplatesSource, "void CNamePlates::OnShutdown()");
	const std::string NameplatesDestructor = FunctionBody(NameplatesSource, "CNamePlates::~CNamePlates()");
	ASSERT_FALSE(NameplatesShutdown.empty());
	ASSERT_FALSE(NameplatesDestructor.empty());
	EXPECT_NE(NameplatesHeader.find("void OnShutdown() override;"), std::string::npos);
	EXPECT_NE(NameplatesShutdown.find("ResetNamePlates();"), std::string::npos);
	EXPECT_NE(NameplatesShutdown.find("ResetChatBubbleAnimState(i, true);"), std::string::npos);
	EXPECT_EQ(NameplatesDestructor.find("ResetNamePlates"), std::string::npos);
	EXPECT_EQ(NameplatesDestructor.find("TextRender"), std::string::npos);

	const std::string UiShutdown = FunctionBody(UiSource, "void CUi::OnShutdown()");
	const std::string UiDestructor = FunctionBody(UiSource, "CUi::~CUi()");
	ASSERT_FALSE(UiShutdown.empty());
	ASSERT_FALSE(UiDestructor.empty());
	EXPECT_NE(UiHeader.find("void OnShutdown();"), std::string::npos);
	EXPECT_NE(UiShutdown.find("OnElementsReset();"), std::string::npos);
	EXPECT_NE(UiShutdown.find("if(m_pGraphics == nullptr || m_pTextRender == nullptr)"), std::string::npos);
	EXPECT_EQ(UiDestructor.find("Graphics()"), std::string::npos);
	EXPECT_EQ(UiDestructor.find("TextRender()"), std::string::npos);

	const std::string GameClientShutdown = FunctionBody(GameClientSource, "void CGameClient::OnShutdown()");
	ASSERT_FALSE(GameClientShutdown.empty());
	const size_t ComponentsShutdown = GameClientShutdown.find("pComponent->OnShutdown();");
	const size_t UiShutdownCall = GameClientShutdown.find("m_UI.OnShutdown();");
	ASSERT_NE(ComponentsShutdown, std::string::npos);
	ASSERT_NE(UiShutdownCall, std::string::npos);
	EXPECT_LT(ComponentsShutdown, UiShutdownCall);
}

TEST(QmNewUiMenuRenderSurfaceContract, ShaderBackendsShareContinuousCurvatureCurves)
{
	// 「圆锥曲线角」只在着色器里实现：CPU 侧只透传曲线类型，几何兜底仍画圆弧，
	// 所以这里有意义的稳定观察点是三套着色器都携带同一条曲线公式和三处透传。
	const std::string GlShader = ReadTestSourceFile("data/shader/rounded_rect_sdf.frag");
	const std::string VulkanShader = ReadTestSourceFile("data/shader/vulkan/rounded_rect_sdf.frag");
	const std::string MetalShader = ReadTestSourceFile("data/shader/metal/qmclient.metal");
	for(const std::string *pShader : {&GlShader, &VulkanShader, &MetalShader})
	{
		EXPECT_NE(pShader->find("ConicCornerDistance"), std::string::npos);
		EXPECT_NE(pShader->find("mix(0.70710678, 1.2, Amount)"), std::string::npos);
		// 四次贝塞尔凑不出两端曲率为 0：三次的控制点条件会退化，五次才有足够自由度。
		EXPECT_NE(pShader->find("QuinticCornerDistance"), std::string::npos);
		// 生长上限与强度反解必须在三个后端都是同一套公式，否则换后端就换个圆角。
		// 胶囊判据（半径贴到短边 9/10，且长边明显长于短边）要和 CPU 侧逐字一致：
		// 早先 CPU 用完整判据、着色器只看半径，近方形的大半径控件会在两边拿到
		// 不同的生长上限，几何兜底与 SDF 就此分叉。
		EXPECT_NE(pShader->find("max(HalfSize.x, HalfSize.y) > MinHalf * 1.2"), std::string::npos);
		EXPECT_NE(pShader->find("(Capsule ? 0.8 : 0.5)"), std::string::npos);
		EXPECT_NE(pShader->find("RoundedCornerShape"), std::string::npos);
	}
	EXPECT_NE(GlShader.find("ConicCornerDistance"), std::string::npos);
	EXPECT_NE(VulkanShader.find("gRoundedRectSdfData[17].x"), std::string::npos);
	EXPECT_NE(MetalShader.find("Params[17].x"), std::string::npos);
}

TEST(QmNewUiMenuRenderSurfaceContract, ShaderBackendsKeepRoundedSurfaceComposition)
{
	// 着色器平台分支不能由 CPU 几何单元测试观察；这里只保留对应资源合同。
	const std::string OpenGlSdfShader = NormalizeRoundedParameters(ReadTextFile("data/shader/rounded_rect_sdf.frag"));
	const std::string VulkanSdfShader = NormalizeRoundedParameters(ReadTextFile("data/shader/vulkan/rounded_rect_sdf.frag"));
	EXPECT_NE(OpenGlSdfShader.find("gRoundedBatch[18 * TW_ROUNDED_BATCH];"), std::string::npos);
	EXPECT_NE(VulkanSdfShader.find("gRoundedRectSdfData[18];"), std::string::npos);
	EXPECT_NE(VulkanSdfShader.find("SRoundedRectSdf gRects[12];"), std::string::npos);
	for(const auto *pShader : {&OpenGlSdfShader, &VulkanSdfShader})
	{
		const std::string &Shader = *pShader;
		EXPECT_NE(Shader.find("float CornerRadius(vec2 Point, vec4 CornerRadii)"), std::string::npos);
		EXPECT_NE(Shader.find("float SdfFeather(float DistanceValue, float PixelSize)"), std::string::npos);
		// 方形像素沿法线的足迹是 |dx| + |dy|；欧氏长度只有它的 1/√2（少约 29.3%）。
		EXPECT_NE(Shader.find("return max(PixelSize, abs(dFdx(DistanceValue)) + abs(dFdy(DistanceValue)));"), std::string::npos);
		EXPECT_EQ(Shader.find("length(vec2(dFdx(DistanceValue), dFdy(DistanceValue)))"), std::string::npos);
		EXPECT_NE(Shader.find("return 1.0 - smoothstep(-Feather * 0.5, Feather * 0.5, DistanceValue);"), std::string::npos);
		// 内缘由同一份距离场偏移得到：换成连续曲率后「半径减边框」不再是等距内缩。
		EXPECT_NE(Shader.find("float InnerDistance = OuterDistance + BorderWidth;"), std::string::npos);
		EXPECT_NE(Shader.find("float BorderCoverage = max(OuterCoverage - InnerCoverage, 0.0);"), std::string::npos);
		EXPECT_NE(Shader.find("vec4 GradientColor(vec2 UV, vec4 SolidColor)"), std::string::npos);
		EXPECT_NE(Shader.find("FillColor = GradientColor(GradientUV, "), std::string::npos);
		EXPECT_NE(Shader.find("float OuterCoverage = Coverage(OuterDistance, Params.y);"), std::string::npos);
		EXPECT_NE(Shader.find("InnerCoverage = BorderWidth > 0.0 && min(InnerHalfSize.x, InnerHalfSize.y) > 0.0 ? Coverage(InnerDistance, Params.y) : 0.0;"), std::string::npos);
		// 早期圆角表面把整块颜色乘 0.8/0.9 做暗化，颜色对不上是回归。连续曲率引入后
		// 0.8 合法地出现在半径数学里（胶囊半径比例），所以负向断言必须限定在颜色合成上。
		EXPECT_EQ(Shader.find("FillColor.rgb * 0.8"), std::string::npos);
		EXPECT_EQ(Shader.find("BorderTint.rgb * 0.9"), std::string::npos);
		EXPECT_NE(Shader.find("Rect.zw + vec2(Params.z * 2.0)"), std::string::npos);
		EXPECT_NE(Shader.find("float OutputAlpha = FillAlpha + BorderAlpha;"), std::string::npos);
		// 边框颜色经 BorderTint 中转：默认为单色 BorderColor，Params.w 置位时改用渐变。
		EXPECT_NE(Shader.find("vec4 BorderTint = BorderColor;"), std::string::npos);
		EXPECT_NE(Shader.find("if(BorderCoverage != 0.0 && Params.w > 0.5)"), std::string::npos);
		// 只描边与沿带宽羽化：辉光描边靠这两项才连成渐变，而不是硬边环。
		EXPECT_NE(Shader.find("[14].y > 0.5;"), std::string::npos);
		EXPECT_NE(Shader.find("[14].z;"), std::string::npos);
		EXPECT_NE(Shader.find("float BandT = clamp(InnerDistance / max(BorderWidth, 0.0001), 0.0, 1.0);"), std::string::npos);
		EXPECT_NE(Shader.find("vec3 Premultiplied = FillColor.rgb * FillAlpha + BorderTint.rgb * BorderAlpha;"), std::string::npos);
		EXPECT_EQ(Shader.find("BorderAlpha * (1.0 - FillAlpha)"), std::string::npos);
		EXPECT_EQ(Shader.find("mix(BorderColor, FillColor, InnerCoverage)"), std::string::npos);
	}
	// Metal 是 Apple 平台默认后端，Qm 圆角表面在 iOS/macOS 上走这条路径。
	// Metal 使用 float2/float4 + fwidth + mix 语法，因此断言同一套几何/合成语义的对应写法，
	// 而不是与 GLSL 做字面比对（字面比对会把后端语法差异误判成行为差异）。
	{
		const std::string MetalShader = ReadTextFile("data/shader/metal/qmclient.metal");
		ASSERT_FALSE(MetalShader.empty());
		// 负向断言必须限定在圆角 SDF 片段内：媒体岛片段同样使用 * 0.8/* 0.9 做羽化，
		// 全文件扫描会把它误判成圆角暗化回归。
		const std::string MetalSurface = FunctionBody(MetalShader, "SMetalRoundedSurface RoundedRectSurface(");
		const std::string MetalFill = FunctionBody(MetalShader, "float4 RoundedRectFill(");
		const std::string MetalComposite = FunctionBody(MetalShader, "float4 RoundedRectComposite(");
		const std::string MetalPlain = FunctionBody(MetalShader, "fragment float4 qmclient_rounded_rect_sdf_fragment(");
		const std::string MetalTexture = FunctionBody(MetalShader, "fragment float4 qmclient_rounded_rect_texture_fragment(");
		ASSERT_FALSE(MetalSurface.empty());
		ASSERT_FALSE(MetalFill.empty());
		ASSERT_FALSE(MetalComposite.empty());
		ASSERT_FALSE(MetalPlain.empty());
		ASSERT_FALSE(MetalTexture.empty());
		const std::string MetalSdfFragment = MetalSurface + MetalFill + MetalComposite + MetalPlain + MetalTexture;
		EXPECT_NE(MetalShader.find("fragment float4 qmclient_rounded_rect_sdf_fragment("), std::string::npos);
		EXPECT_NE(MetalShader.find("float4 RoundedRectGradientColor("), std::string::npos);
		EXPECT_NE(MetalShader.find("qmclient_rounded_rect_sdf_vertex("), std::string::npos);
		EXPECT_NE(MetalShader.find("constant float4 *Batch [[buffer(1)]]"), std::string::npos);
		for(const auto *pVariant : {&MetalPlain, &MetalTexture})
		{
			EXPECT_NE(pVariant->find("constant float4 *Params = Batch + Input.m_Base;"), std::string::npos);
			EXPECT_NE(pVariant->find("RoundedRectSurface(Input, Params,"), std::string::npos);
			EXPECT_NE(pVariant->find("RoundedRectComposite(Surface, Params, FillColor)"), std::string::npos);
		}
		// 距离函数多带一个胶囊端头强度：圆角与胶囊端头共用同一条 SDF，接缝强度单独透传。
		EXPECT_NE(MetalShader.find("float RoundedRectDistance(float2 Point, float2 HalfSize, float Radius, float Smoothing, float CurveType, float SeamAmount, float CapsuleStrength)"), std::string::npos);
		EXPECT_NE(MetalShader.find("float RoundedRectCornerRadius(float2 Point, float4 CornerRadii)"), std::string::npos);
		EXPECT_NE(MetalShader.find("float RoundedRectCoverage(float DistanceValue, float PixelSize)"), std::string::npos);
		// Metal 与 GLSL 共用同一套方形像素足迹，不能在 45° 斜边退回欧氏长度。
		EXPECT_NE(MetalShader.find("const float Feather = max(PixelSize, abs(dfdx(DistanceValue)) + abs(dfdy(DistanceValue)));"), std::string::npos);
		EXPECT_EQ(MetalShader.find("length(float2(dfdx(DistanceValue), dfdy(DistanceValue)))"), std::string::npos);
		EXPECT_NE(MetalShader.find("return 1.0 - smoothstep(-Feather * 0.5, Feather * 0.5, DistanceValue);"), std::string::npos);
		EXPECT_NE(MetalShader.find("const float InnerDistance = OuterDistance + BorderWidth;"), std::string::npos);
		EXPECT_NE(MetalSdfFragment.find("float BorderCoverage = BorderWidth > 0.0 ? max(OuterCoverage - InnerCoverage, 0.0) : 0.0;"), std::string::npos);
		EXPECT_NE(MetalSdfFragment.find("const bool BorderOnly = BorderWidth > 0.0 && Params[14].y > 0.5;"), std::string::npos);
		EXPECT_NE(MetalSdfFragment.find("const float OuterCoverage = RoundedRectCoverage(OuterDistance, RenderParams.y);"), std::string::npos);
		EXPECT_NE(MetalSdfFragment.find("const float InnerCoverage = BorderWidth > 0.0 && min(InnerHalfSize.x, InnerHalfSize.y) > 0.0 ? RoundedRectCoverage(InnerDistance, RenderParams.y) : 0.0;"), std::string::npos);
		EXPECT_NE(MetalSdfFragment.find("const float FillCoverage = BorderOnly ? 0.0 : (BorderWidth > 0.0 ? InnerCoverage : OuterCoverage);"), std::string::npos);
		EXPECT_NE(MetalShader.find("Rect.zw + float2(RenderParams.z * 2.0)"), std::string::npos);
		EXPECT_NE(MetalShader.find("const float OutputAlpha = FillAlpha + BorderAlpha;"), std::string::npos);
		// 与 GLSL 一致：边框颜色经 BorderTint 中转，RenderParams.w 控制是否沿用渐变色。
		EXPECT_NE(MetalShader.find("float4 BorderTint = BorderColor;"), std::string::npos);
		EXPECT_NE(MetalShader.find("if(BorderCoverage != 0.0 && RenderParams.w > 0.5)"), std::string::npos);
		EXPECT_NE(MetalShader.find("const float3 Premultiplied = FillColor.rgb * FillAlpha + BorderTint.rgb * BorderAlpha;"), std::string::npos);
		// 与 OpenGL/Vulkan 一致：圆角 SDF 不做 0.8/0.9 暗化，也不做非预乘的 border/fill 插值。
		EXPECT_EQ(MetalSdfFragment.find("* 0.8"), std::string::npos);
		EXPECT_EQ(MetalSdfFragment.find("* 0.9"), std::string::npos);
		EXPECT_EQ(MetalSdfFragment.find("BorderAlpha * (1.0 - FillAlpha)"), std::string::npos);
		EXPECT_EQ(MetalSdfFragment.find("mix(BorderColor, FillColor, InnerCoverage)"), std::string::npos);
	}
	// 两个 GLSL 后端都在覆盖判断前取得 UV 梯度，核心代码现在可直接比较。
	const auto CoreStart = OpenGlSdfShader.find("float RoundedRectSdf");
	const auto VulkanCoreStart = VulkanSdfShader.find("float RoundedRectSdf");
	ASSERT_NE(CoreStart, std::string::npos);
	ASSERT_NE(VulkanCoreStart, std::string::npos);
	EXPECT_EQ(OpenGlSdfShader.substr(CoreStart), VulkanSdfShader.substr(VulkanCoreStart));

	// 纹理变体的 Vulkan 描述符集号是编译期看不出来的接口：图片采样器在 set 0，
	// 参数块在 set 1，与 C++ 侧「图片绑 set 0、UBO 绑 set 1」必须一致。set 号写错时
	// 片元读到的是未绑定内存，会把「启用纹理」当作关闭，照片整块透明——只有实机
	// 才能看出来，所以在这里用静态合同钉住。
	EXPECT_NE(VulkanSdfShader.find("layout(set = 0, binding = 0) uniform sampler2D gTextureSampler;"), std::string::npos);
	EXPECT_NE(VulkanSdfShader.find("layout(std140, set = 1, binding = 1)"), std::string::npos);
	EXPECT_NE(VulkanSdfShader.find("layout(std140, set = 0, binding = 1)"), std::string::npos);
	const std::string VulkanPipelines = ReadTextFile("src/engine/client/backend/vulkan/backend_vulkan_qm_pipelines_impl.h");
	const std::string VulkanVertex = ReadTextFile("data/shader/vulkan/rounded_rect_sdf.vert");
	EXPECT_NE(VulkanVertex.find("layout(std140, set = 1, binding = 1)"), std::string::npos);
	EXPECT_NE(VulkanVertex.find("layout(std140, set = 0, binding = 1)"), std::string::npos);
	EXPECT_NE(VulkanVertex.find("SRoundedRectSdf gRects[12];"), std::string::npos);
	const auto TexturedLayout = FunctionBody(VulkanPipelines, "CCommandProcessorFragment_Vulkan::CreateRoundedRectSdfTextureGraphicsPipeline(");
	EXPECT_NE(TexturedLayout.find("{m_StandardTexturedDescriptorSetLayout, m_QuadUniformDescriptorSetLayout}"), std::string::npos);
	const auto DrawRounded = FunctionBody(VulkanPipelines, "CCommandProcessorFragment_Vulkan::Cmd_RenderRoundedRectSdf(");
	EXPECT_NE(DrawRounded.find("BindTextureAndUniform("), std::string::npos);
	EXPECT_NE(DrawRounded.find("BindDescriptors("), std::string::npos);

	// 跨后端几何核心必须一致：从 SDF 距离函数体里抽出「返回表达式」，
	// 把 Metal 的 float2 语法归一化到 GLSL 的 vec2，再逐字符比对。
	// 这能拦住只改一个后端的圆角/边界数学漂移，而不会把后端方言差异当成回归。
	const auto ExtractSdfReturnExpression = [](const std::string &Shader, const char *pSignature) {
		const size_t SignaturePos = Shader.find(pSignature);
		if(SignaturePos == std::string::npos)
			return std::string{};
		const size_t BodyStart = Shader.find('{', SignaturePos);
		if(BodyStart == std::string::npos)
			return std::string{};
		const size_t BodyEnd = Shader.find('}', BodyStart);
		if(BodyEnd == std::string::npos)
			return std::string{};
		std::string Body = Shader.substr(BodyStart, BodyEnd - BodyStart);
		const size_t ReturnPos = Body.find("return ");
		if(ReturnPos == std::string::npos)
			return std::string{};
		std::string Expression = Body.substr(ReturnPos + 7);
		Expression.erase(std::remove_if(Expression.begin(), Expression.end(), [](unsigned char Character) {
			return Character == ' ' || Character == '\t' || Character == '\n' || Character == '\r';
		}),
			Expression.end());
		// 统一向量类型写法：Metal 的 float2/float4 与 GLSL 的 vec2/vec4 语义相同。
		const char *const apFromTypes[] = {"float2", "float3", "float4"};
		const char *const apToTypes[] = {"vec2", "vec3", "vec4"};
		for(size_t TypeIndex = 0; TypeIndex < std::size(apFromTypes); ++TypeIndex)
		{
			const std::string From = apFromTypes[TypeIndex];
			const std::string To = apToTypes[TypeIndex];
			size_t Position = 0;
			while((Position = Expression.find(From, Position)) != std::string::npos)
			{
				Expression.replace(Position, From.size(), To);
				Position += To.size();
			}
		}
		return Expression;
	};
	const std::string MetalSdfShader = ReadTextFile("data/shader/metal/qmclient.metal");
	ASSERT_FALSE(MetalSdfShader.empty());
	// 三个后端必须共享同一套形状语义：圆弧退化分支、p 范数指数、梯度归一、
	// 以及曲率/外扩两个参数的读取来源。任何一份漏改，那个平台就还是硬折角或错位叠层。
	for(const std::string *pShader : {&OpenGlSdfShader, &VulkanSdfShader, &MetalSdfShader})
	{
		EXPECT_NE(pShader->find("Amount <= 0.001"), std::string::npos);
		EXPECT_NE(pShader->find("mix(2.0, 4.0, Amount)"), std::string::npos);
		// 生长上限只夹生长、不回收已有半径；曲线强度按实际生长反解。
		// 胶囊判据带上「长边明显长于短边」，与 CPU 侧 ResolveRoundedCornerShape 同一条：
		// 之前着色器只看半径，近方形的大半径控件在 SDF 与几何兜底之间生长上限不同。
		EXPECT_NE(pShader->find("(Capsule ? 0.8 : 0.5)"), std::string::npos);
		EXPECT_NE(pShader->find("max(HalfSize.x, HalfSize.y) > MinHalf * 1.2"), std::string::npos);
		EXPECT_NE(pShader->find("clamp(ClampedRadius * (1.0 + 1.3 * Amount), ClampedRadius, MaxRadius)"), std::string::npos);
		// 胶囊接缝软化：胶囊没有生长空间，但半圆端头与直边的曲率跳变要能单独缓，
		// 否则就只能二选一（要么硬接缝，要么整个端头被压方）。
		// 胶囊接缝软化改由 SeamAmount 的第二段编码（>0.9 表示「强度通道」），
		// 只对真正封顶成胶囊的控件启用，避免把普通大圆角也软化。
		EXPECT_NE(pShader->find("if(SeamAmount > 0.9)"), std::string::npos);
		EXPECT_NE(pShader->find("bool SeamCapsule = SeamAmount > 0.001 && EffectiveRadius >= MinHalf * 0.9"), std::string::npos);
		EXPECT_NE(pShader->find("GradientLength"), std::string::npos);
		EXPECT_NE(pShader->find("[14].w"), std::string::npos);
		EXPECT_NE(pShader->find("[16].w"), std::string::npos);
		// 曲率 0 必须严格退回原来的圆弧定理：退化成圆的公式、半径不外扩，
		// 这样默认值关闭时渲染结果与改动前逐像素一致。
		EXPECT_NE(pShader->find("return length(Corner) + Flat - EffectiveRadius;"), std::string::npos);
		EXPECT_NE(pShader->find("if(Amount <= 0.001 ||"), std::string::npos);
	}
	EXPECT_EQ(
		ExtractSdfReturnExpression(OpenGlSdfShader, "float CornerRadius(vec2 Point, vec4 CornerRadii)"),
		ExtractSdfReturnExpression(MetalSdfShader, "float RoundedRectCornerRadius(float2 Point, float4 CornerRadii)"));

	const std::string GraphicsHeader = ReadTextFile("src/engine/graphics.h");
	const std::string GraphicsThreaded = ReadTextFile("src/engine/client/graphics_threaded.cpp");
	EXPECT_NE(GraphicsHeader.find("static_assert(sizeof(SRoundedRectSdfParams) == sizeof(vec4) * 18);"), std::string::npos);
	const std::string RoundedCommand = FunctionBody(GraphicsThreaded, "void CGraphics_Threaded::RenderRoundedRectSdf");
	const auto ThreadedHeader = ReadTextFile("src/engine/client/graphics_threaded.h");
	EXPECT_NE(RoundedCommand.find("if(m_NumVertices > 0)"), std::string::npos);
	EXPECT_NE(RoundedCommand.find("FlushVertices();"), std::string::npos);
	EXPECT_NE(RoundedCommand.find("m_RoundedRectSdfFlushCount++"), std::string::npos);
	EXPECT_NE(ThreadedHeader.find("m_RoundedRectSdfCommandCount++"), std::string::npos);
	EXPECT_NE(GraphicsThreaded.find("rounded_sdf_commands_sum"), std::string::npos);
	EXPECT_NE(GraphicsThreaded.find("rounded_sdf_flushes_sum"), std::string::npos);
	EXPECT_NE(GraphicsThreaded.find("m_RoundedRectSdfCommandCount = 0;"), std::string::npos);
	EXPECT_NE(GraphicsThreaded.find("m_RoundedRectSdfFlushCount = 0;"), std::string::npos);
}

TEST(QmNewUiMenuRenderSurfaceContract, OrdinaryUiRoundedSurfacesUseSharedPath)
{
	const std::string Effects = ReadTextFile("src/game/client/components/ui_effects.cpp");
	const std::string HudEditor = ReadTextFile("src/game/client/components/hud_editor.cpp");

	// 照片卡：照片走共享的圆角贴图路径（四角由圆角覆盖度裁掉），只有能力回退时
	// 才用一帧四边形 + 单独描边。卡片投影已移除，旧的 ShadowRect 直绘不得回归。
	EXPECT_NE(Effects.find("DrawRoundedImage(Ui(), CardRect"), std::string::npos);
	EXPECT_NE(Effects.find("DrawRoundedSurface(Ui(), BorderRect"), std::string::npos);
	EXPECT_EQ(Effects.find("Graphics()->DrawRect(PreviewX + ShadowOffset"), std::string::npos);
	EXPECT_NE(HudEditor.find("DrawRoundedSurface(Ui(), HelpRect"), std::string::npos);
	EXPECT_EQ(HudEditor.find("Graphics()->DrawRect(HelpX, HelpY"), std::string::npos);
}

TEST(QmNewUiMenuRenderSurfaceContract, LegacyRoundedRectDrawSitesRequireExplicitAllowlist)
{
	// 列表只能缩，不能为了过测试把新直绘塞回来。
	// hud.cpp 保留的唯一原因是这些元素根本没有圆角可统一：0.75px 宽的分隔线、
	// 1px 圆角的进度条。亚像素元素走 SDF 既看不出差别，还多一次绘制命令。
	const char *const apAllowlistedFiles[] = {
		"src/game/client/components/hud.cpp",
	};
	for(const char *pPath : apAllowlistedFiles)
	{
		const std::string Source = ReadTextFile(pPath);
		EXPECT_GT(CountRoundedRectDirectCalls(Source), 0u) << pPath;
	}

	const char *const apOrdinaryUiFiles[] = {
		"src/game/client/components/menus.cpp",
		"src/game/client/components/menus_ingame.cpp",
		"src/game/client/components/menus_start.cpp",
		"src/game/client/components/menus_browser.cpp",
		"src/game/client/components/menus_demo.cpp",
		"src/game/client/components/menus_settings.cpp",
		"src/game/client/components/menus_settings7.cpp",
		"src/game/client/components/menus_settings_assets.cpp",
		"src/game/client/components/menus_settings_controls.cpp",
		"src/game/client/components/tclient/menus_tclient.cpp",
		"src/game/client/components/tclient/menus_tclient_preview.cpp",
		"src/game/client/components/qmclient/menus_qmclient.cpp",
		"src/game/client/components/qmclient/menus_qmclient_search.cpp",
		"src/game/client/components/qmclient/menus_qmclient_popups.cpp",
		"src/game/client/components/ui_effects.cpp",
		"src/game/client/components/hud_editor.cpp",
		"src/game/client/ui.cpp",
		"src/game/client/ui_popups.cpp",
		"src/game/client/QmUi/UiButtons.cpp",
		"src/game/client/QmUi/UiForms.cpp",
		"src/game/client/QmUi/UiDiscreteSlider.cpp",
		"src/game/client/QmUi/SettingsCard.cpp",
		"src/game/client/QmUi/SettingsCardDeck.cpp",
		"src/game/client/QmUi/SettingsMenuWidgets.cpp",
		"src/game/client/QmUi/SettingsMenuPrewarm.cpp",
		"src/game/client/QmUi/SettingsRuntimeCache.cpp",
		"src/game/client/QmUi/UiContainers.h",
		"src/game/client/QmUi/UiOverlays.h",
	};
	for(const char *pPath : apOrdinaryUiFiles)
	{
		const std::string Source = ReadTextFile(pPath);
		EXPECT_EQ(CountRoundedRectDirectCalls(Source), 0u) << pPath;
	}

	const std::filesystem::path CardsPath = TestSourcePath("src/game/client/QmUi/cards");
	for(const auto &Entry : std::filesystem::directory_iterator(CardsPath))
	{
		if(!Entry.is_regular_file() || (Entry.path().extension() != ".cpp" && Entry.path().extension() != ".h"))
			continue;
		const std::string Path = "src/game/client/QmUi/cards/" + Entry.path().filename().string();
		EXPECT_EQ(CountRoundedRectDirectCalls(ReadTextFile(Path.c_str())), 0u) << Path;
	}
}

TEST(QmNewUiMenuRenderSurfaceContract, RetinaNameplatesPreferPhysicalPixelAlignment)
{
	EXPECT_FALSE(QmNameplateUsesPhysicalPixelAlignment(1.0f, true));
	EXPECT_TRUE(QmNameplateUsesPhysicalPixelAlignment(1.5f, true));
	EXPECT_TRUE(QmNameplateUsesPhysicalPixelAlignment(2.0f, true));
	EXPECT_FALSE(QmNameplateUsesPhysicalPixelAlignment(2.0f, false));

	const std::string Source = ReadTextFile("src/game/client/components/nameplates.cpp");
	EXPECT_NE(Source.find("#if defined(CONF_PLATFORM_MACOS)"), std::string::npos);
	EXPECT_NE(Source.find("QmNameplateUsesPhysicalPixelAlignment(This.Graphics()->ScreenHiDPIScale(), true)"), std::string::npos);
}

TEST(QmNewUiMenuBranches, NoThemeBackgroundAndFriendRowsUseSharedSdfSurfaces)
{
	const std::string Menus = ReadTextFile("src/game/client/components/menus.cpp");
	const std::string Browser = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const std::string Background = FunctionBody(Menus, "void CMenus::RenderBackground()");
	ASSERT_FALSE(Background.empty());

	EXPECT_NE(Background.find("const bool NoMenuTheme = g_Config.m_ClMenuMap[0] == '\\0';"), std::string::npos);
	EXPECT_NE(Background.find("const ColorRGBA CheckerColor = NoMenuTheme"), std::string::npos);
	EXPECT_NE(Background.find("Graphics()->SetColor(CheckerColor);"), std::string::npos);
	EXPECT_NE(Browser.find("#include <game/client/QmUi/UiSurface.h>"), std::string::npos);
	// 圆角数值已收进 ui_token：好友卡使用 server_browser 的卡片圆角，断言跟着 token 走。
	// 好友列表行头是胶囊（与行选中态同一形状），圆角走 PILL 而不是卡片小圆角。
	EXPECT_NE(Browser.find("DrawRoundedSurface(Ui(), Header, HeaderColor, ui_token::color::COLOR_TRANSPARENT, ui_token::radius::PILL);"), std::string::npos);
	EXPECT_NE(Browser.find("DrawRoundedSurface(Ui(), Card, PlayerBackgroundColor("), std::string::npos);
	EXPECT_NE(Browser.find("ui_token::color::COLOR_TRANSPARENT, FRIENDS_CARD_RADIUS);"), std::string::npos);
	EXPECT_EQ(Browser.find("Rect.Draw(Color, IGraphics::CORNER_ALL, 5.0f);"), std::string::npos);
}

TEST(QmNewUiMenuBranches, SharedListsAndResourceCardsUseRoundedSurfacePath)
{
	const std::string ListBox = ReadTextFile("src/game/client/ui_listbox.cpp");
	const std::string Assets = ReadTextFile("src/game/client/components/menus_settings_assets.cpp");
	EXPECT_NE(ListBox.find("DrawRoundedSurface(Ui(), Item.m_Rect"), std::string::npos);
	EXPECT_NE(ListBox.find("DrawRoundedSurface(Ui(), View"), std::string::npos);
	// 资源卡片壳改由列表卡片组件统一绘制（qm_list_card::DrawStaticShell 内部仍走
	// DrawRoundedSurface），卡片几何与圆角不再散在页面里各写一份。
	EXPECT_NE(Assets.find("#include <game/client/QmUi/QmListCard.h>"), std::string::npos);
	EXPECT_NE(Assets.find("qm_list_card::DrawStaticShell(Ui()"), std::string::npos);
	// PreviewFrame 的第二层圆角底已随"卡片去嵌套"设计移除：卡片壳是唯一容器，
	// 不再断言预览框自己的表面绘制。
	EXPECT_NE(Assets.find("DrawRoundedSurface(Ui(), FallbackRect"), std::string::npos);
	// 状态徽章改由标签组件统一绘制（ui_tag 内部走 DrawRoundedSurface）。
	EXPECT_NE(Assets.find("ui_tag::DrawInRect(pUi, Shell.m_StatusTagRect"), std::string::npos);
	EXPECT_NE(Assets.find("DrawRoundedSurface(Ui(), WorkshopHudView"), std::string::npos);
}
