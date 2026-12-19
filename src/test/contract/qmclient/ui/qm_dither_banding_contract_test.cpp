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
}
