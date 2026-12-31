#ifndef ENGINE_CLIENT_BACKEND_METAL_METAL_SHADER_MANIFEST_H
#define ENGINE_CLIENT_BACKEND_METAL_METAL_SHADER_MANIFEST_H

#include <array>

// 逻辑 shader family 必须在 OpenGL、Vulkan 和 Metal 资源中保持可追踪。
struct SMetalShaderFamilyManifest
{
	const char *m_pOpenGLName;
	const char *m_pVulkanName;
};

inline constexpr std::array<SMetalShaderFamilyManifest, 13> g_aMetalShaderFamilies{{
	{"prim", "prim"},
	{"pipeline", "prim3d"},
	{"text", "text"},
	{"tile", "tile"},
	{"tile_border", "tile_border"},
	{"quad", "quad"},
	{"primex", "primex"},
	{"spritemulti", "spritemulti"},
	{"procedural_ring", "procedural_ring"},
	{"procedural_entities", "procedural_entities"},
	{"rounded_rect_sdf", "rounded_rect_sdf"},
	{"media_island_sdf", "media_island_sdf"},
	{"gaussian_blur", "gaussian_blur"},
}};

inline constexpr std::array<const char *, 37> g_aMetalShaderEntrypoints{{
	"qmclient_vertex",
	"qmclient_fragment",
	"qmclient_textured_fragment",
	"qmclient_procedural_ring_vertex",
	"qmclient_procedural_ring_fragment",
	"qmclient_entity_instances_vertex",
	"qmclient_procedural_entity_fragment",
	"qmclient_rounded_rect_sdf_vertex",
	"qmclient_rounded_rect_sdf_fragment",
	"qmclient_rounded_rect_texture_fragment",
	"qmclient_media_island_sdf_fragment",
	"qmclient_gaussian_blur_fragment",
	"qmclient_tex_array_vertex",
	"qmclient_tex_array_fragment",
	"qmclient_text_fragment",
	"qmclient_text_stream_vertex",
	"qmclient_text_grid_vertex",
	"qmclient_text_outline_rings_vertex",
	"qmclient_text_outline_fragment",
	"qmclient_tile_vertex",
	"qmclient_tile_border_vertex",
	"qmclient_tile_plain_vertex",
	"qmclient_tile_fragment",
	"qmclient_tile_textured_fragment",
	"qmclient_tile_border_textured_fragment",
	"qmclient_quad_vertex_grouped_stream",
	"qmclient_quad_vertex_ungrouped_stream",
	"qmclient_quad_plain_vertex_grouped_stream",
	"qmclient_quad_plain_vertex_ungrouped_stream",
	"qmclient_quad_fragment",
	"qmclient_quad_textured_fragment",
	"qmclient_quad_container_ex_vertex",
	"qmclient_quad_container_ex_fragment",
	"qmclient_quad_container_ex_textured_fragment",
	"qmclient_sprite_multiple_vertex_stream",
	"qmclient_sprite_multiple_fragment",
	"qmclient_sprite_multiple_textured_fragment",
}};

#endif
