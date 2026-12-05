#include <iostream>
#include <string>
#include <filesystem>

#include <QCoreApplication>
#include <QLocale>

#include "build_parameters.h"
#include "geometry_compression.h"
#include "../src/core/json.hpp"
#include "../src/core/mappedmesh.h"
#include "../src/core/material.h"
#include "mesh_hierarchy.h"
#include "../loaders/meshloader.h"
#include "export_nxs.h"

namespace fs = std::filesystem;

int main(int argc, char *argv[]) {
	QCoreApplication app(argc, argv);
	QCoreApplication::setApplicationName("nxsbuild");
	QCoreApplication::setApplicationVersion("4.0");
	setlocale(LC_ALL, "C");
	QLocale::setDefault(QLocale::C);

	// Parse command line parameters
	nx::BuildParameters params;
	if (!params.parse(argc, argv)) {
		return 1;
	}

	// Print configuration
	params.print();

	// For now, use first input file
	if (params.inputs.isEmpty()) {
		std::cerr << "Error: No input files specified" << std::endl;
		return 1;
	}

	std::string input_file = params.inputs.first().toStdString();

	try {
			if (!fs::exists(input_file)) {
				std::cerr << "Error: input file does not exist: " << input_file << std::endl;
				return 1;
			}

			nx::MeshHierarchy hierarchy;

			if (params.resume) {
				hierarchy.resumeFromLevelsJson();
			} else {
				// Load the base mesh
				nx::MappedMesh *mesh = new nx::MappedMesh();
				std::vector<nx::Material> materials;
				nx::load_mesh(fs::path(input_file), *mesh, materials);

				// Initialize hierarchy with the preprocessed base mesh
				hierarchy.initialize(mesh, materials);
			}

		// Build the complete hierarchy
		nx::log << "Building mesh hierarchy..." << std::endl;
		hierarchy.build_hierarchy(params);
		nx::resolvePositionStep(params, hierarchy);

		nx::ExportNxs exporter;
		if (params.nxs5) {
			exporter.export_nxs5(hierarchy, params.output.toStdString(), params);
		} else {
			exporter.export_nxs(hierarchy, params.output.toStdString(), params,
								params.legacy, params.export_macronodes);
		}

	} catch (const std::exception &e) {
		std::cerr << "Error: " << e.what() << std::endl;
		return 1;
	}

	return 0;
}
