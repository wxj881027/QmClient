#include <gtest/gtest.h>
#include <test/support/qmclient_source_contract_test.h>

#include <string>

TEST(QmDitherBandingContract, AllShaderBackendsCarryTheStaticIgnDither)
{
	// 无贴图 Quad：OpenGL/GLES、Vulkan、Metal 共用同一 IGN 常量与 0.99/255 幅度。
	for(const char *pPath : {"data/shader/quad.frag", "data/shader/vulkan/quad.frag"})
	{
		const std::string Source = ReadTestSourceFile(pPath);
		EXPECT_NE(Source.find("52.9829189"), std::string::npos) << pPath;
		EXPECT_NE(Source.find("0.99 / 255.0"), std::string::npos) << pPath;
		EXPECT_NE(Source.find("gDitherBand"), std::string::npos) << pPath;
		// 抖动只能出现在无贴图分支，带贴图分支保持原样。
		const size_t TexturedBranch = Source.find("TexColor");
		const size_t DitherUse = Source.find("Ign - 0.5");
		EXPECT_NE(TexturedBranch, std::string::npos) << pPath;
		EXPECT_NE(DitherUse, std::string::npos) << pPath;
		EXPECT_LT(TexturedBranch, DitherUse) << pPath;
	}
	for(const char *pPath : {"data/shader/prim.frag", "data/shader/vulkan/prim.frag"})
	{
		const std::string Source = ReadTestSourceFile(pPath);
		EXPECT_NE(Source.find("52.9829189"), std::string::npos) << pPath;
		EXPECT_NE(Source.find("0.99 / 255.0"), std::string::npos) << pPath;
		EXPECT_NE(Source.find("gDitherBand"), std::string::npos) << pPath;
	}
	const std::string Metal = ReadTestSourceFile("data/shader/metal/qmclient.metal");
	EXPECT_NE(Metal.find("52.9829189"), std::string::npos);
	EXPECT_NE(Metal.find("0.99 / 255.0"), std::string::npos);
	EXPECT_NE(Metal.find("Uniforms.m_Dither"), std::string::npos);
	EXPECT_NE(Metal.find("Uniforms.m_Params.x"), std::string::npos);
	// 半分辨率/中间 Dual Kawase pass 的模糊 shader 不应加入任何输出抖动。
	for(const char *pPath : {"data/shader/gaussian_blur.frag", "data/shader/vulkan/gaussian_blur.frag"})
	{
		const std::string Source = ReadTestSourceFile(pPath);
		EXPECT_EQ(Source.find("gDitherBand"), std::string::npos) << pPath;
		EXPECT_EQ(Source.find("Ign - 0.5"), std::string::npos) << pPath;
	}
}
