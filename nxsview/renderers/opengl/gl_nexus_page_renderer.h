#ifndef NX_GL_NEXUS_PAGE_RENDERER_H
#define NX_GL_NEXUS_PAGE_RENDERER_H

#include "../../nexus_cache.h"
#include "../../nexus_renderer.h"
#include "../../renderer.h"

#include <QMatrix4x4>
#include <QOpenGLShaderProgram>
#include <QVector3D>

#include <map>
#include <utility>
#include <vector>

namespace nx {

class GLNexusPageRenderer {
public:
	bool initialize();
	void releaseResources();
	void executeDeviceUpdates(NexusCache &cache);
	void render(const RenderCommandList &commands, const CacheSnapshot &snapshot,
	            const RenderSettings &settings,
	            const std::vector<QMatrix4x4> &model_views,
	            const QMatrix4x4 &projection, const QVector3D &light_direction,
	            Rgba8 mesh_color, Stats &stats);

private:
	struct PageResources {
		uint32_t capacity = 0;
		uint64_t index_bytes_per_node = 0;
		uint64_t vertex_bytes_per_node = 0;
		uint8_t texture_size_exponent = 0;
		uint8_t texture_count = 0;
		GLuint vertex_buffer = 0;
		GLuint index_buffer = 0;
		GLuint texture_array = 0;
	};

	using PageKey = std::pair<ModelCacheId, uint32_t>;

	void execute(const DeviceUpdate &update);
	void createPage(const DeviceUpdate &update);
	void uploadNode(const DeviceUpdate &update);
	void destroyPage(const PageKey &key);

	QOpenGLShaderProgram program;
	GLuint vertex_array = 0;
	bool initialized = false;
	std::map<PageKey, PageResources> pages;
};

} // namespace nx

#endif // NX_GL_NEXUS_PAGE_RENDERER_H
