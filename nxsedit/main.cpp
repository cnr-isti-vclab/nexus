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
#include <stdio.h>
#include <algorithm>
#include <iostream>
#include <limits>
#include <vector>

#include <QStringList>
#include <QImage>
#include <wrap/system/qgetopt.h>

#include "../src/core/qtnexusfile.h"
#include "../src/core/traversal.h"
#include "extractor.h"

#include <QtGui>

using namespace std;
using namespace nx;

void printInfo(NexusData &nexus);
void printNodes(NexusData& nexus, const QString& input);
void printDag(NexusData& nexus);
void printPatches(NexusData& nexus);
void printTextures(NexusData& nexus);
void checks(NexusData &nexus);
void recomputeError(NexusData &nexus, QString mode);

bool show_dag = false;
bool show_nodes = false;
bool show_patches = false;
bool show_textures = false;

//TODO REMOVE unused textures when resizing nexus.
int main(int argc, char *argv[]) {

	// we create a QCoreApplication just so that QT loads image IO plugins (for jpg and tiff loading)
	QCoreApplication myUselessApp(argc, argv);
	setlocale(LC_ALL, "C");
	QLocale::setDefault(QLocale::C);

	QString input;
	QString output;
	QString ply;
	float coord_step = 0.0f; //approxismate step for quantization
	int position_bits = 0;
	float error_q = 0.1;
	int luma_bits = 6;
	int chroma_bits = 6;
	int alpha_bits = 5;
	int norm_bits = 10;
	float tex_step = 0.25;

	double error(-1.0);
	double max_size(0.0);
	int max_triangles(0.0);
	int max_level(-1);
	QString projection("");
	QString matrix("");
	QString imatrix("");

	bool info = false;
	bool check = false;
	bool compress = false;
	bool legacy = false;
	bool deepzoom = false;
	bool drop_level = false;
	QString recompute_error;

	GetOpt opt(argc, argv);
	QString help("ARGS specify a nexus or a ply file");
	opt.setHelp(help);

	opt.allowUnlimitedArguments(true); //able to join several inputs

	//info options
	opt.addSwitch('i', "info", "prints info about the nexus", &info);
	opt.addSwitch('n', "show nodes", "prints info about nodes", &show_nodes);
	opt.addSwitch('q', "show patches", "prints info about patches", &show_patches);
	opt.addSwitch('d', "show dag", "prints info about dag", &show_dag);
//	opt.addSwitch('c', "check", "performs various checks", &check); //DOESN'T WORK, TO CHECK

	//extraction options
	opt.addOption('o', "nexus file", "filename of the nexus output file", &output);
	opt.addOption('p', "ply or stl file", "filename of the ply or stl output file", &ply);

	opt.addOption('s', "size", "size in MegaBytes of the final file [requires -o]", &max_size);
	opt.addOption('e', "error", "remove nodes below this error from the node [requires -o]", &error);
	opt.addOption('t', "triangles", "drop nodes until total number of triangles is < triangles  [requires -o]", &max_triangles);
	opt.addOption('l', "level", "remove nodes above level <level>, (root level is zero)", &max_level);
	opt.addSwitch('L', "last level", "remove nodes from last level [requires -o]", &drop_level);
	opt.addSwitch('g', "legacy format", "write version 2 with planar vertex data", &legacy);
	opt.addSwitch('D', "deepzoom", "write node data and textures to a companion _files directory [requires -o]", &deepzoom);

	//compression and quantization options
	opt.addSwitch('z', "compress", "compress patches", &compress);
	opt.addOption('v', "vertex quantization", "absolute side of quantization grid [requires -z]", &coord_step);
	opt.addOption('V', "vertex bits", "number of bits in vertex coordinates when compressing [requires -z]", &position_bits);
	opt.addOption('Y', "luma bits", "quantization of luma channel, default 6 [requires -z]", &luma_bits);
	opt.addOption('C', "chroma bits", "quantization of chroma channel, default 6 [requires -z]", &chroma_bits);
	opt.addOption('A', "alpha bits", "quantization of alpha channel, default 5 [requires -z]", &alpha_bits);
	opt.addOption('N', "normal bits", "quantization of normals, default 10 [requires -z]", &norm_bits);
	opt.addOption('T', "textures bits", "quantization of textures, default 0.25 [requires -z]", &tex_step);
	opt.addOption('Q', "quantization factor", "quantization as a factor of error, default 0.1 [requires -z]", &error_q);

	//other options
//	opt.addOption('E', "recompute error", "recompute error [average, quadratic, logarithmic, curvature]", &recompute_error); //DOESN'T WORK, TO CHECK
//	opt.addOption('m', "matrix", "multiply by matrix44 in format a:b:c... [requires -o]", &matrix); //DOESN'T WORK, TO CHECK
//	opt.addOption('M', "imatrix", "multiply by inverse of matrix44 in format a:b:c... [requires -o]", &imatrix); //DOESN'T WORK, TO CHECK
//	opt.addOption('P', "project file", "tex taylor project file", &projection); //DOESN'T WORK, TO CHECK

	opt.parse();

	//Check parameters are correct
	QStringList inputs = opt.arguments;
	if (inputs.size() == 0) {
		cerr << "Fatal error: no input files specified" << endl;
		cerr << qPrintable(opt.usage()) << endl;
		return -1;
	}
	else if (inputs.size() > 1) {
		cerr << "Fatal error: too many input files specified" << endl;
		cerr << qPrintable(opt.usage()) << endl;
		return -1;
	}

	NexusData nexus;
	nexus.file = new QTNexusFile();
	bool read_only = true;
	if(!recompute_error.isEmpty())
		read_only = false;

	try {
		if(!nexus.open(inputs[0].toLatin1())) {
			cerr << "Fatal error: could not open file " << qPrintable(inputs[0]) << endl;
			return -1;
		}

		if(info) {
			printInfo(nexus);
			return 0;
		}

		if (show_nodes) {
			printNodes(nexus, inputs[0]);
			return 0;
		}

		if (show_dag) {
			printDag(nexus);
			return 0;
		}

		if (show_patches) {
			printPatches(nexus);
			return 0;
		}

		if (show_textures) {
			printTextures(nexus);
			return 0;
		}

		cout << "Reading " << qPrintable(inputs[0].toLatin1()) << endl;

		if(check) {
			checks(nexus);
			return 0;
		}

		if(!recompute_error.isEmpty()) {
			recomputeError(nexus, recompute_error);
			return 0;
		}

		if(compress && output.isEmpty()) {
			output = inputs[0].left(inputs[0].length()-4) + ".nxz";
		}
		if(deepzoom && output.isEmpty()) {
			cerr << "Fatal error: deepzoom output requires -o" << endl;
			return -1;
		}
		if(output.isEmpty() && ply.isEmpty()) return 0;
		if(!output.isEmpty() && !ply.isEmpty())  {
			cerr << "Fatal error: the output can be a ply file or a nexus file, not both" << endl;
			return -1;
		}
		if(output == inputs[0]) {
			cerr << "Fatal error: output and input file must be different" << endl;
			return -1;
		}
		Extractor extractor(&nexus);

		if(max_size != 0.0)
			extractor.selectBySize(max_size*(1<<20));

		if(error != -1)
			extractor.selectByError(error);

		if(max_triangles != 0)
			extractor.selectByTriangles(max_triangles);

		if(max_level >= 0)
			extractor.selectByLevel(max_level);

		if(drop_level)
			extractor.dropLevel();

		if(!ply.isEmpty()) {       //export to ply
			if(ply.endsWith("stl") || ply.endsWith("STL"))
				extractor.saveStl(ply);
			else
				extractor.saveUnifiedPly(ply);
			cout << "Saving to file " << qPrintable(ply) << endl;
		} else if(!output.isEmpty()) { //export to nexus

			bool invert = false;
			if(!imatrix.isEmpty()) {
				matrix = imatrix;
				invert = true;
			}
			if(!matrix.isEmpty()) {
				QStringList sl = matrix.split(":");
				if(sl.size() != 16) {
					cerr << "Wrong matrix: found only " << sl.size() << " elements" << endl;
					exit(-1);
				}
				vcg::Matrix44f m;
				for(int i = 0; i < sl.size(); i++)
					m.V()[i] = sl.at(i).toFloat();
				//if(invert)
				//    m = vcg::Invert(m);

				extractor.setMatrix(m);
			}

			Signature signature = nexus.header.signature;
			if(deepzoom)
				signature.setFlag(Signature::DEEPZOOM);
			if(compress) {
				signature.flags &= ~(Signature::MECO | Signature::CORTO);
				signature.flags |= Signature::CORTO;
				if(coord_step) {  //global precision, absolute value
					extractor.error_factor = 0.0; //ignore error factor.
					//do nothing
				} else if(position_bits) {
					nx::Sphere &sphere = nexus.header.sphere;
					coord_step = sphere.Radius()/pow(2.0f, position_bits);
					extractor.error_factor = 0.0;

				} else if(error_q) {
					//take node 0:
					uint32_t sink = nexus.header.n_nodes -1;
					coord_step = error_q*nexus.nodes[0].error/2;
					for(unsigned int i = 0; i < sink; i++){
						Node &n = nexus.nodes[i];
						Patch &patch = nexus.patches[n.first_patch];
						if(patch.node != sink)
							continue;
						double e = error_q*n.error/2;
						if(e < coord_step && e > 0)
							coord_step = e; //we are looking at level1 error, need level0 estimate.
					}
					extractor.error_factor = error_q;
				}
				cout << "Vertex quantization step: " << coord_step << endl;
				cout << "Texture quantization step: " << tex_step << endl;
				extractor.coord_q =(int)log2(coord_step);
				extractor.norm_bits = norm_bits;
				extractor.color_bits[0] = luma_bits;
				extractor.color_bits[1] = chroma_bits;
				extractor.color_bits[2] = chroma_bits;
				extractor.color_bits[3] = alpha_bits;
				extractor.tex_step = tex_step; //was (int)log2(tex_step * pow(2, -12));, moved to per node value
				//cout << "Texture step: " << extractor.tex_step << endl;
			}

			cout << "Saving with flag: " << signature.flags;
			if (signature.flags & Signature::CORTO) cout << " (compressed with CORTO)";
			else cout << " (not compressed)";
			cout << endl;

			if(!output.endsWith(".nxs") && !output.endsWith(".nxz")) output += ".nxs";

			extractor.save(output, signature, legacy);
			//builder.copy(nexus, out, selection);

			/*        builder.create(out, signature);
		if(q_position.toDouble() != 0.0)
			builder.encoder.geometry.options.precision = q_position.toDouble();
		if(position_bits.toInt() != 0)
			builder.encoder.geometry.options.coord_q = position_bits.toInt();
		if(matrix != "") {
			QStringList sl = matrix.toString().split(":");
			if(sl.size() != 16) {
				cerr << "Wrong matrix: found only " << sl.size() << " elements.\n";
				exit(-1);
			}
			vcg::Matrix44f m;
			for(int i = 0; i < sl.size(); i++)
				m.V()[i] = sl.at(i).toFloat();
			builder.setMatrix(m);
		}
		builder.process(nexus, selection); */
		cout << "Saving to file " << qPrintable(output) << endl;
		}

/*		if(projection != "") {
			//call function to actually project color.
			texProject(NexusBuilder &builder, QString dat_file);
			//for every patch
			Patch loadPatch(quint32 patch);
			//void unloadPatch(quint32 patch, char *mem); (patch.start)

			//for every image
			//check intersection
			//project

		} */
	}
	catch (QString error) {
		cout << "Fatal error: " << qPrintable(error) << endl;
		return -1;
	}
	catch (const char *error) {
		cout << "Fatal error: " << error << endl;
		return -1;
	}

	return 0;
}

void printInfo(NexusData &nexus) {
	Header &header = nexus.header;
	cout << "\nTot vertices: " << header.nvert << endl;
	cout << "Tot faces   : " << header.nface << endl;

	cout << "Components  :";
	if(!header.signature.face.hasIndex()) cout << " pointcloud";
	else  cout << " mesh";
	if(header.signature.vertex.hasNormals()) cout << " normals";
	if(header.signature.vertex.hasColors()) cout << " colors";
	if (header.signature.vertex.hasTextures()) cout << " textures";
	cout << endl;

	cout << "Flag        : " << header.signature.flags;
	if(header.signature.flags & Signature::MECO) cout << " (MECO compression unsupported)";
	else if(header.signature.flags & Signature::CORTO) cout << " (compressed with CORTO)";
	else cout << " (not compressed)";
	cout << endl;

	const nx::Vector3f &c = header.sphere.Center();
	float r = header.sphere.Radius();
	cout << "Sphere      : c [" << c[0] << "," << c[1] << "," << c[2] << "] r " << r << endl;
	cout << "Nodes       : " << header.n_nodes << endl;
	cout << "Patches     : " << header.n_patches << endl;
	cout << "Textures    : " << header.n_textures << endl;
}

void printNodes(NexusData& nexus, const QString& input) {
	Header& header = nexus.header;
	uint32_t n_nodes = header.n_nodes;
	int last_level_size = 0;
	uint32_t sink = nexus.header.n_nodes - 1;
	std::vector<QSize> texture_sizes(header.n_textures);
	std::vector<bool> texture_sizes_loaded(header.n_textures, false);
	if (show_nodes) {
		cout << "\nNode dump:\n";
		double mean = 0;
		for (uint i = 0; i < n_nodes - 1; i++) {
			nx::Node& node = nexus.nodes[i];

			if (nexus.patches[node.first_patch].node == sink)
				last_level_size += node.getEndOffset() - node.getBeginOffset();

			int n = nexus.header.signature.face.hasIndex() ? node.nface : node.nvert;
			//compute primitives
			cout << "Node: " << i << "\t  Error: " << node.error << "\t"
				<< " Sphere r: " << node.sphere.Radius() << "\t"
				<< "Primitives: " << n << "\t"
				<< "Size: " << node.getSize();

			std::vector<uint32_t> node_textures;
			for (uint32_t p = node.first_patch; p < node.last_patch(); ++p) {
				uint32_t texture = nexus.patches[p].texture;
				if (texture != 0xffffffff &&
					std::find(node_textures.begin(), node_textures.end(), texture) == node_textures.end())
					node_textures.push_back(texture);
			}

			if (!node_textures.empty()) {
				cout << "\tTextures:";
				QSize deepzoom_size;
				bool deepzoom_size_loaded = false;
				for (uint32_t texture_id : node_textures) {
					cout << " [" << texture_id << ": ";
					QSize resolution;
					if (texture_id >= header.n_textures) {
						cout << "invalid]";
						continue;
					}

					if (header.signature.isDeepzoom()) {
						if (!deepzoom_size_loaded) {
							deepzoom_size_loaded = true;
							if (input.size() >= 5) {
								const QString path = input.left(input.size() - 4) + "_files/" +
									QString::number(i) + ".jpg";
								QImage image(path);
								deepzoom_size = image.size();
							}
						}
						resolution = deepzoom_size;
					} else if (!texture_sizes_loaded[texture_id]) {
						texture_sizes_loaded[texture_id] = true;
						nx::Texture& texture = nexus.textures[texture_id];
						uint64_t texture_size = texture.getSize();
						if (texture_size <= static_cast<uint64_t>(std::numeric_limits<int>::max())) {
							auto* data = static_cast<uchar*>(
								nexus.file->map(texture.getBeginOffset(), texture_size));
							if (data) {
								QImage image;
								if (image.loadFromData(data, static_cast<int>(texture_size)))
									texture_sizes[texture_id] = image.size();
								if (!nexus.file->unmap(data))
									cerr << "Failed to unmap texture " << texture_id << endl;
							}
						}
					}

					if (header.signature.isDeepzoom())
						resolution = deepzoom_size;
					else
						resolution = texture_sizes[texture_id];
					if (resolution.isValid())
						cout << resolution.width() << "x" << resolution.height() << "]";
					else
						cout << "unavailable]";
				}
			}
			cout << "\n";

			mean += node.nface;
		}
		cout << endl;
		mean /= n_nodes;
		double std = 0;
		for (uint i = 0; i < n_nodes; i++)
			std += pow(mean - nexus.nodes[i].nface, 2);
		std /= n_nodes;
		std = sqrt(std);
		cout << "Mean faces: " << mean << " Standard deviation: " << std << endl;
		cout << "Last level size: " << last_level_size / (1024 * 1024) << "MB\n";
	}
}

uint32_t readNxs5U32(const char* data) {
	return static_cast<uint8_t>(data[0]) |
		(static_cast<uint32_t>(static_cast<uint8_t>(data[1])) << 8) |
		(static_cast<uint32_t>(static_cast<uint8_t>(data[2])) << 16) |
		(static_cast<uint32_t>(static_cast<uint8_t>(data[3])) << 24);
}

void printNxs5MicronodeDag(NexusData& nexus, uint32_t macro_id) {
	const nx::Macronode& macro = nexus.nxs5_macronodes.at(macro_id);
	const nx::Macronode& next = nexus.nxs5_macronodes.at(macro_id + 1);
	if (next.first_micronode < macro.first_micronode)
		throw std::runtime_error("invalid NXS5 micronode range");

	const uint64_t micronode_count = next.first_micronode - macro.first_micronode;
	const uint64_t micronode_record_bytes = (micronode_count + 1) * 24;
	const uint64_t total_micronodes = nexus.nxs5_macronodes.back().first_micronode;
	if (macro.size < 8)
		throw std::runtime_error("invalid NXS5 macronode payload size");

	auto read_at = [&](uint64_t relative_offset, char* destination, size_t count) {
		if (relative_offset > macro.size || count > macro.size - relative_offset ||
			macro.offset > std::numeric_limits<uint64_t>::max() - relative_offset)
			throw std::runtime_error("NXS5 micronode DAG range is out of bounds");
		const uint64_t offset = macro.offset + relative_offset;
		if (offset > std::numeric_limits<size_t>::max())
			throw std::runtime_error("NXS5 micronode DAG offset is too large");
		std::lock_guard<std::mutex> lock(nexus.file_mutex);
		if (!nexus.file->seek(static_cast<size_t>(offset)) ||
			nexus.file->read(destination, count) != static_cast<long long>(count))
			throw std::runtime_error("could not read NXS5 micronode DAG");
	};

	char size_bytes[4];
	read_at(0, size_bytes, sizeof(size_bytes));
	const uint32_t geometry_size = readNxs5U32(size_bytes);
	if (geometry_size > macro.size - 8)
		throw std::runtime_error("invalid NXS5 geometry size");

	const uint64_t dag_size_offset = 4 + static_cast<uint64_t>(geometry_size);
	read_at(dag_size_offset, size_bytes, sizeof(size_bytes));
	const uint32_t dag_size = readNxs5U32(size_bytes);
	const uint32_t micro_edge_record_size = nexus.nxs5_minor_version == 0 ? 8 : 12;
	if (dag_size > macro.size - dag_size_offset - 4 ||
		micronode_record_bytes > dag_size ||
		(dag_size - micronode_record_bytes) % micro_edge_record_size != 0)
		throw std::runtime_error("invalid NXS5 micronode DAG size");

	const size_t micro_edge_count =
		static_cast<size_t>((dag_size - micronode_record_bytes) / micro_edge_record_size);
	std::vector<char> dag(dag_size);
	read_at(dag_size_offset + 4, dag.data(), dag.size());

	std::vector<uint32_t> first_edges(static_cast<size_t>(micronode_count) + 1);
	for (uint64_t micronode = 0; micronode <= micronode_count; ++micronode) {
		const size_t record_offset = static_cast<size_t>(micronode * 24);
		first_edges[micronode] = readNxs5U32(dag.data() + record_offset + 20);
		if (first_edges[micronode] > micro_edge_count ||
			(micronode && first_edges[micronode] < first_edges[micronode - 1]))
			throw std::runtime_error("invalid NXS5 micronode edge range");
	}
	if (first_edges.back() != micro_edge_count)
		throw std::runtime_error("invalid NXS5 micronode edge sentinel");

	cout << "  Micronode DAG:\n";
	uint32_t legacy_triangle_end = 0;
	const size_t edge_offset = static_cast<size_t>(micronode_record_bytes);
	std::vector<std::pair<uint32_t, uint32_t>> triangle_ranges;
	triangle_ranges.reserve(micro_edge_count);
	for (uint64_t micronode = 0; micronode < micronode_count; ++micronode) {
		const uint32_t source = macro.first_micronode + static_cast<uint32_t>(micronode);
		if (first_edges[micronode] == first_edges[micronode + 1]) {
			cout << "    Micronode " << source << " (no edges)\n";
			continue;
		}
		for (uint32_t edge = first_edges[micronode]; edge < first_edges[micronode + 1]; ++edge) {
			const size_t offset =
				edge_offset + static_cast<size_t>(edge) * micro_edge_record_size;
			const uint32_t target = readNxs5U32(dag.data() + offset);
			const uint32_t triangle_start = nexus.nxs5_minor_version == 0
				? legacy_triangle_end
				: readNxs5U32(dag.data() + offset + 4);
			const uint32_t triangle_end = readNxs5U32(
				dag.data() + offset + (nexus.nxs5_minor_version == 0 ? 4 : 8));
			if (triangle_start > triangle_end ||
				triangle_end > nexus.nodeFaceCount(macro_id))
				throw std::runtime_error("invalid NXS5 micronode triangle range");
			legacy_triangle_end = triangle_end;
			triangle_ranges.emplace_back(triangle_start, triangle_end);

			cout << "    Micronode " << source << " -> ";
			if (target == std::numeric_limits<uint32_t>::max()) {
				cout << "sink (NONE)";
			} else {
				if (target >= total_micronodes)
					throw std::runtime_error("NXS5 microedge references an invalid micronode");
				cout << "Micronode " << target;
			}
			cout << "\tTriangles: [" << triangle_start << ", " << triangle_end << ")\n";
		}
	}
	std::sort(triangle_ranges.begin(), triangle_ranges.end());
	uint32_t covered_triangles = 0;
	for (const auto& range : triangle_ranges) {
		if (range.first != covered_triangles)
			throw std::runtime_error("NXS5 micronode edges do not partition the macronode geometry");
		covered_triangles = range.second;
	}
	if (covered_triangles != nexus.nodeFaceCount(macro_id))
		throw std::runtime_error("NXS5 micronode edges do not cover the macronode geometry");
}

void printDag(NexusData& nexus) {
	Header& header = nexus.header;
	cout << "\nDAG dump:\n";
	const uint32_t sink = header.n_nodes - 1;
	for (uint32_t i = 0; i < sink; ++i) {
		const nx::Node& node = nexus.nodes[i];
		const uint32_t first_edge = node.first_patch;
		const uint32_t end_edge = node.last_patch();
		uint32_t first_triangle = 0;

		if (header.version == 5) {
			const nx::Macronode& macro = nexus.nxs5_macronodes[i];
			const nx::Macronode& next = nexus.nxs5_macronodes[i + 1];
			cout << "Macronode: " << i
				 << "\tMicronodes: [" << macro.first_micronode << ", "
				 << next.first_micronode << ")"
				 << "\tTriangles: [0, " << nexus.nodeFaceCount(i) << ")";
		} else {
			cout << "Node: " << i;
		}

		for (uint32_t edge = first_edge; edge < end_edge; ++edge) {
			const nx::Patch& patch = nexus.patches[edge];
			cout << "\n  " << (header.version == 5 ? "Macronode " : "Node ")
				 << i << " -> ";
			if (patch.node == sink) {
				cout << (header.version == 5 ? "sink (NONE)" : "sink");
			} else {
				cout << (header.version == 5 ? "Macronode " : "Node ")
					 << patch.node;
			}
			cout << "\tTriangles: [" << first_triangle << ", "
				 << patch.triangle_offset << ")";
			first_triangle = patch.triangle_offset;
		}
		cout << "\n";

		if (header.version == 5)
			printNxs5MicronodeDag(nexus, i);
	}

	if (header.version == 5) {
		const nx::Macronode& sentinel = nexus.nxs5_macronodes.back();
		cout << "Macronode sentinel:\tfirst_micronode="
			 << sentinel.first_micronode << "\n";
	} else {
		cout << "Sink node sentinel: " << sink << "\n";
	}
}

void printPatches(NexusData& nexus) {
	if (show_patches) {
		cout << "\nPatch dump:\n";
		for (uint i = 0; i < nexus.header.n_patches; i++) {
			nx::Patch& patch = nexus.patches[i];
			cout << "Patch: " << i << "\t Offset: " << patch.triangle_offset << "\t Texture: " << patch.texture << "\n";
		}
	}
}

void printTextures(NexusData& nexus) {
	if (show_textures) {
			cout << "\nTexture dump: \n";
			for (uint i = 0; i < nexus.header.n_textures; i++) {
				nx::Texture& texture = nexus.textures[i];
				cout << "Texture: " << i << "\t Offset: " << texture.getBeginOffset() << " \t size: " << texture.getSize() << "\n";
			}
		}
}

void recomputeError(NexusData &nexus, QString error_method) {
	enum Method { AVERAGE, QUADRATIC, LOGARITHMIC, CURVATURE };
	Method method;

	if(error_method == "average") {
		method = AVERAGE;
	} else if(error_method == "quadratic") {
		method = QUADRATIC;
	} else if(error_method == "logarithmic") {
		method = LOGARITHMIC;
	} else if(error_method == "curvature") {
		method = CURVATURE;
	} else {
		cerr << "Not a valid error method: " << qPrintable(error_method) << endl;
		exit(0);
	}

	float min_error = 1e20;

	for(uint i = 0; i < nexus.header.n_nodes-1; i++) {
		nx::Node &node = nexus.nodes[i];
		float error = 0;
		int count = 0;
		nexus.loadRam(i);

		NodeData &data = nexus.nodedata[i];
		PlanarVertexData planar(nexus.header.signature.vertex, node.nvert);
		planar.deinterleave(data.memory);
		auto *coords = reinterpret_cast<nx::Vector3f *>(planar.component(VertexElement::COORD));
		uint16_t *faces = data.faces(nexus.header.signature, node.nvert);

		switch(method) {

		case AVERAGE:
			for(int i = 0; i < node.nface; i++) {
				for(int k = 0; k < 3; k++) {
					int v0 = faces[i*3 + k];
					int v1 = faces[i*3 + ((k+1)%3)];
					//this computes average
					float err = (coords[v0] - coords[v1]).squaredNorm();
					error += sqrt(err);
					count++;
				}
			}
			break;

		case QUADRATIC:
			for(int i = 0; i < node.nface; i++) {
				for(int k = 0; k < 3; k++) {
					int v0 = faces[i*3 + k];
					int v1 = faces[i*3 + ((k+1)%3)];
					error +=(coords[v0] - coords[v1]).squaredNorm();
					count++;
				}
			}
			break;

		case LOGARITHMIC:
			for(int i = 0; i < node.nface; i++) {
				for(int k = 0; k < 3; k++) {
					int v0 = faces[i*3 + k];
					int v1 = faces[i*3 + ((k+1)%3)];

					float err = (coords[v0] - coords[v1]).squaredNorm();
					error += log(err); //this is actually 2*error because of the missing square root
					count++;
				}
			}
			break;

		case CURVATURE:
			assert(0);
			break;
		}


		nexus.dropRam(i);
		if(count > 0) {
			switch(method) {
			case AVERAGE: error /= count; break;
			case QUADRATIC: error = sqrt(error/count); break;
			case LOGARITHMIC: error = exp(error/(2*count)); //2 accounts for the square roots
			case CURVATURE: break;
			}
		}
		if(error > 0 && error < min_error)
			min_error = error;
		node.error = error;
	}

	nexus.nodes[nexus.header.n_nodes - 1].error = min_error;

	nexus.file->seek(Header::serializedSize());
	nexus.file->write((char *)nexus.nodes, sizeof(nx::Node)* nexus.header.n_nodes);
	//fseek(nexus.file, Header::serializedSize(), SEEK_SET);
	//fwrite(nexus.nodes, sizeof(nx::Node), nexus.header.n_nodes, nexus.file);
}

void checks(NexusData &nexus) {
	uint32_t n_nodes = nexus.header.n_nodes;
	uint32_t n_patches = nexus.header.n_patches;
	uint32_t n_textures = nexus.header.n_textures;

	for(uint i = 0; i < n_nodes-1; i++) {
		Node &node = nexus.nodes[i];
		if(node.first_patch >= n_patches) {
			cout << "Node " << i << " of " << n_nodes << " First patch " << node.first_patch << " of " << n_patches << endl;
			exit(-1);
		}
		assert(node.offset * (quint64)NEXUS_PADDING < nexus.file->size());
	}
	assert(nexus.nodes[n_nodes-1].first_patch = n_patches);

	for(uint i = 0; i < n_patches-1; i++) {
		Patch &patch = nexus.patches[i];
		assert(patch.node < n_nodes);
		if(patch.texture == 0xffffffff) continue;
		if(patch.texture >= n_textures) {
			cout << "Patch " << i << " of " << n_patches << " Texture " << patch.texture << " of " << n_textures << endl;
			exit(-1);
		}
	}
	if(n_textures)
		assert(nexus.patches[n_patches-1].texture = n_textures);

	for(uint i = 0; i < n_textures-1; i++) {
		Texture &texture = nexus.textures[i];
		if(texture.offset * (quint64)NEXUS_PADDING >= nexus.file->size()) {
			cout << "Texture " << i << " offset " << texture.offset*NEXUS_PADDING << " file size " << nexus.file->size() << endl;
		}
	}
	if(nexus.textures[n_textures-1].offset*NEXUS_PADDING != nexus.file->size()) {
		cout << "Last texture " << nexus.textures[n_textures-1].offset*NEXUS_PADDING <<
				"File size " << nexus.file->size() << endl;
	}
	return;
}

//check bounding spheres
void checkSpheres(NexusData &nexus) {

	uint32_t n_nodes = nexus.header.n_nodes;
	for(int i = n_nodes -2; i >= 0; i--) {
		Node &node = nexus.nodes[i];
			nx::Sphere sphere = node.tightSphere();
		nexus.loadRam(i);
		NodeData &data = nexus.nodedata[i];

		PlanarVertexData planar(nexus.header.signature.vertex, node.nvert);
		planar.deinterleave(data.memory);
		auto *coords = reinterpret_cast<nx::Vector3f *>(planar.component(VertexElement::COORD));
		float new_radius = sphere.Radius();
		for(int k = 0; k < node.nvert; k++) {
			nx::Vector3f &p = coords[k];
			nx::Vector3f delta = p - sphere.Center();
			float dist = delta.norm();
			if(dist > new_radius)
				new_radius = dist;
		}
		if(node.tight_radius != new_radius) {
			if(node.tight_radius*2 < new_radius) {
				cout << "Offset " << node.offset*NEXUS_PADDING << endl;
			}
			cout << "Node " << i << " radius " << node.tight_radius << " -> " << new_radius << endl;
		}
		node.tight_radius = new_radius;
		nexus.dropRam(i);
	}

	//write back nodes.
	nexus.file->seek(Header::serializedSize());
	nexus.file->write((char *)nexus.nodes, sizeof(nx::Node)* nexus.header.n_nodes);
	//fseek(nexus.file, Header::serializedSize(), SEEK_SET);
	//fwrite(nexus.nodes, sizeof(Node), n_nodes, nexus.file);
}
