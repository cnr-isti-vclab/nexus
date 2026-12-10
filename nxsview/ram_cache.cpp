/*
Nexus

Copyright(C) 2012 - Federico Ponchio
ISTI - Italian National Research Council - Visual Computing Lab

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License (http://www.gnu.org/licenses/gpl.txt)
for more details.
*/
#include "ram_cache.h"

#include <QDebug>

#include <corto/decoder.h>

using namespace nx;

size_t nx_curl_header_callback( char *, size_t size, size_t nmemb, void *) {
	//ignore headers //should actually report errors
	return size*nmemb;
}
size_t nx_curl_write_callback( char *ptr, size_t size, size_t nmemb, void *userdata) {
	CurlData *data = (CurlData *)userdata;
	uint32_t s = size * nmemb;
	uint32_t missing = data->expected - data->written;
	if(s > missing)
		s = missing;
	memcpy(data->buffer + data->written, ptr, s);
	data->written += s;
	//return some other number to abort.
	return size*nmemb;
}


void RamCache::loadNexus(GLNexus *nexus) {
#ifdef NXSVIEW_DEBUG_NODE_LOADING
	qInfo() << "Loading Nexus index from" << QString::fromStdString(nexus->url);
#endif
	if(nexus->isStreaming()) {
#ifdef USE_CURL
		std::array<char, 12> prefix{};
		CurlData prefix_data(prefix.data(), prefix.size());
		int readed = getCurl(nexus->url.c_str(), prefix_data, 0, prefix.size() - 1);
		if(readed == -1 || prefix_data.written != prefix.size()) {
			cerr << "Failed loading: " << nexus->url << endl;
			return;
		}
		const bool nxs5 = std::memcmp(prefix.data(), "nxs\n", 4) == 0;
		uint64_t header_size = Header::serializedSize();
		if(nxs5) {
			const uint32_t json_size =
				static_cast<uint8_t>(prefix[8]) |
				(static_cast<uint32_t>(static_cast<uint8_t>(prefix[9])) << 8) |
				(static_cast<uint32_t>(static_cast<uint8_t>(prefix[10])) << 16) |
				(static_cast<uint32_t>(static_cast<uint8_t>(prefix[11])) << 24);
			header_size = 12 + static_cast<uint64_t>(json_size);
		}
		if(header_size > std::numeric_limits<uint32_t>::max()) {
			qWarning() << "Nexus header is too large to stream:" << header_size;
			return;
		}
		std::vector<char> header_buffer(static_cast<size_t>(header_size));
		CurlData header_data(header_buffer.data(), static_cast<uint32_t>(header_size));
		readed = getCurl(nexus->url.c_str(), header_data, 0, header_size - 1);
		if(readed == -1 || header_data.written != header_size) {
			cerr << "Failed loading: " << nexus->url << endl;
			return;
		}
		try {
			nexus->loadHeader(header_buffer.data(), header_buffer.size());
		} catch (const char *error) {
			qWarning() << "Failed to load Nexus header from"
			           << QString::fromStdString(nexus->url) << ":" << error;
			return;
		} catch (const std::exception &error) {
			qWarning() << "Failed to load Nexus header from"
			           << QString::fromStdString(nexus->url) << ":" << error.what();
			return;
		}
#ifdef NXSVIEW_DEBUG_NODE_LOADING
		qInfo() << "Nexus header loaded from" << QString::fromStdString(nexus->url)
		        << "with" << nexus->header.n_nodes << "nodes";
#endif

		const uint64_t index_size = nexus->indexSize();
		if(index_size > std::numeric_limits<uint32_t>::max()) {
			qWarning() << "Nexus index is too large to stream:" << index_size;
			return;
		}
		std::vector<char> index_buffer(static_cast<size_t>(index_size));
		CurlData index_data(index_buffer.data(), static_cast<uint32_t>(index_size));

		readed = getCurl(nexus->url.c_str(), index_data, nexus->indexOffset(),
		                 nexus->indexOffset() + index_size - 1);
		if(readed == -1 || index_data.written != index_size) {
			cerr << "Failed loading: " << nexus->url << endl;
			return;
		}

		nexus->loadIndex(index_buffer.data());
#else
		throw "Compiled without curl library";
#endif
	} else {
		try {
			nexus->loadHeader();
#ifdef NXSVIEW_DEBUG_NODE_LOADING
			qInfo() << "Nexus header loaded from" << QString::fromStdString(nexus->url)
			        << "with" << nexus->header.n_nodes << "nodes";
#endif
			nexus->loadIndex();
		} catch (const char *error) {
			qWarning() << "Failed to load Nexus index from"
			           << QString::fromStdString(nexus->url) << ":" << error;
			return;
		} catch (const std::exception &error) {
			qWarning() << "Failed to load Nexus index from"
			           << QString::fromStdString(nexus->url) << ":" << error.what();
			return;
		}
	}
#ifdef NXSVIEW_DEBUG_NODE_LOADING
	qInfo() << "Nexus index ready from" << QString::fromStdString(nexus->url);
#endif
}

int RamCache::get(nx::Token *in) {
	const QString url = QString::fromStdString(in->nexus->url);
#ifdef NXSVIEW_DEBUG_NODE_LOADING
	qInfo() << "Loading node" << in->node << "into RAM from" << url;
#endif
	auto reportResult = [&](int bytes) {
#ifdef NXSVIEW_DEBUG_NODE_LOADING
		if(bytes >= 0)
			qInfo() << "RAM node ready" << in->node << "from" << url
			        << "bytes:" << bytes;
#endif
		if(bytes < 0)
			qWarning() << "RAM node load failed" << in->node << "from" << url;
		return bytes;
	};

	try {
	if(in->nexus->isStreaming()) {
#ifdef USE_CURL
		if(in->nexus->header.version == 5) {
			return reportResult(static_cast<int>(in->nexus->loadNxs5Node(
				in->node, [this, nexus = in->nexus](
					uint64_t offset, char *destination, size_t count) {
					if(!count || count > std::numeric_limits<uint32_t>::max())
						throw std::runtime_error("invalid NXS5 range request size");
					CurlData data(destination, static_cast<uint32_t>(count));
					const uint64_t readed = getCurl(
						nexus->url.c_str(), data, offset, offset + count - 1);
					if(readed == static_cast<uint64_t>(-1) || data.written != count)
						throw std::runtime_error("could not download NXS5 macronode data");
				})));
		}

		auto &signature = in->nexus->header.signature;
		if(signature.flags & Signature::MECO)
			throw "MECO-compressed Nexus files are no longer supported";
		Node &node = in->nexus->nodes[in->node];
		NodeData &nodedata = in->nexus->nodedata[in->node];
		char *downloaded = new char[node.getSize()];
		memset(downloaded, 0, node.getSize());
		nodedata.memory = downloaded;
		nodedata.memory_owned = true;

		CurlData data(downloaded, node.getSize());
		int32_t readed = getCurl(in->nexus->url.c_str(), data, node.getBeginOffset(), node.getEndOffset());
		assert(data.written == node.getSize());
		if(signature.isCompressed()) {
			const std::size_t size = static_cast<std::size_t>(node.nvert) * signature.vertex.vertexSize() +
			                         static_cast<std::size_t>(node.nface) * signature.face.size();
			char *compressed = downloaded;
			nodedata.memory = new char[size]{};
			nodedata.memory_owned = true;

			if(signature.flags & Signature::CORTO) {
				PlanarVertexData planar(signature.vertex, node.nvert);

				crt::Decoder decoder(node.getSize(), reinterpret_cast<unsigned char *>(compressed));

				decoder.setPositions(reinterpret_cast<float *>(planar.component(VertexElement::COORD)));
				if(signature.vertex.hasNormals())
					decoder.setNormals(reinterpret_cast<int16_t *>(planar.component(VertexElement::NORM)));
				if(signature.vertex.hasColors())
					decoder.setColors(reinterpret_cast<unsigned char *>(planar.component(VertexElement::COLOR)));
				if(signature.vertex.hasTextures())
					decoder.setUvs(reinterpret_cast<float *>(planar.component(VertexElement::TEX)));
				if(node.nface)
					decoder.setIndex(nodedata.faces(signature, node.nvert));
				decoder.decode();
				planar.interleave(nodedata.memory);
			}
			delete []compressed;
		} else if(!signature.isInterleaved()) {
			const uint64_t planar_vertex_size =
				static_cast<uint64_t>(node.nvert) * signature.vertex.size();
			const uint64_t interleaved_vertex_size =
				static_cast<uint64_t>(node.nvert) * signature.vertex.vertexSize();
			const uint64_t face_size =
				static_cast<uint64_t>(node.nface) * signature.face.size();
			const uint64_t size = interleaved_vertex_size + face_size;

			PlanarVertexData planar(signature.vertex, node.nvert);
			planar.readPlanar(downloaded);
			nodedata.memory = new char[size]{};
			nodedata.memory_owned = true;
			planar.interleave(nodedata.memory);
			if(face_size)
				memcpy(nodedata.memory + interleaved_vertex_size,
				       downloaded + planar_vertex_size, face_size);
			delete []downloaded;
		}
		return reportResult(readed);
#else
		throw "Compiled without curl library";
#endif
	} else {
		return reportResult(static_cast<int>(in->nexus->loadRam(in->node)));
	}
	} catch(const char *error) {
		qWarning() << "RAM node load failed" << in->node << "from" << url << ":" << error;
		return -1;
	} catch(const std::exception &error) {
		qWarning() << "RAM node load failed" << in->node << "from" << url << ":" << error.what();
		return -1;
	} catch(...) {
		qWarning() << "RAM node load failed" << in->node << "from" << url
		           << "with an unknown exception";
		return -1;
	}
}

int drop(nx::Token *in) {
	if(in->nexus->isStreaming()) {
		NodeData &nodedata = in->nexus->nodedata[in->node];
		delete []nodedata.memory;
		return in->nexus->nodes[in->node].getSize();
	} else
		return in->nexus->dropRam(in->node);
}

//this get called only once the data has been loaded
int RamCache::size(nx::Token *in) {
	Node &node = in->nexus->nodes[in->node];
	Signature &sig = in->nexus->header.signature;

	uint32_t vertex_size = in->nexus->nodeVertexCount(in->node)*sig.vertex.vertexSize();
	uint32_t face_size = in->nexus->nodeFaceCount(in->node)*sig.face.size();
	int size = vertex_size + face_size;
	if(in->nexus->header.n_textures) {
		for(uint32_t p = node.first_patch; p < node.last_patch(); p++) {
			uint32_t t = in->nexus->patches[p].texture;
			if(t == 0xffffffff) continue;
			TextureData &tdata = in->nexus->texturedata[t];
			std::unique_lock<std::mutex> texture_locker(tdata.mutex, std::try_to_lock);
			if(texture_locker.owns_lock() && tdata.width && tdata.height)
				size += tdata.width*tdata.height*4;
			else
				size += in->nexus->textures[t].getSize();
			break;
		}
	}
	return size;
}



uint64_t RamCache::getCurl(const char *url, CurlData &data, uint64_t start, uint64_t end) {
#ifdef USE_CURL
	std::lock_guard<std::mutex> curl_locker(curl_mutex);
	struct curl_slist *header = NULL;
	stringstream range;

	range  << "Range: bytes=" << start << "-" << end;
	header = curl_slist_append(header, range.str().c_str());

	//curl_easy_setopt(curl, CURLOPT_HEADER, true);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header);

	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, nx_curl_header_callback);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&data);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, nx_curl_write_callback);

	CURLcode res = curl_easy_perform(curl);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, nullptr);
	curl_slist_free_all(header);
	if(res != CURLE_OK)
		return -1;

	return data.written;
#endif
	return -1;
}
