#include "build_parameters.h"
#include <QCommandLineOption>
#include <QDir>
#include <QFileInfo>
#include <iostream>
#include <cmath>

namespace nx {

bool BuildParameters::parse(int argc, char* argv[]) {
	QCommandLineParser parser;
	parser.setApplicationDescription("Build Nexus 3D files from triangle meshes");
	parser.addHelpOption();
	parser.addVersionOption();

	// Input/Output options
	parser.addOption({{"o", "output"}, "Output file (.nxs)", "file", ""});
	parser.addOption({{"m", "mtl"}, "MTL file (for .obj)", "file", ""});

	// Construction options
	parser.addOption({{"f", "faces"}, "Number of faces per cluster [256]", "n", "128"});
	parser.addOption({{"p", "clusters"}, "Number of clusters per node [4]", "n", "8"});
	parser.addOption({{"F", "macro-faces"}, "Number of faces per macro-node [32768]", "n", "32768"});
	parser.addOption({{"w", "texel-weight"}, "Relative weight for texels [0.05]", "f", "0.05"});
	parser.addOption({{"R", "triangle-texel-ratio"}, "Ideal ratio between triangle count and texel count [6]", "f", "6"});
	parser.addOption({{"s", "scaling"}, "Decimation factor [0.5]", "f", "0.5"});

	// Clustering algorithm
	parser.addOption({"greedy", "Use greedy algorithm for triangle clustering"});

	// Compression options
	parser.addOption({{"q", "vertex-quantization"}, "Vertex quantization [0]", "f", "0"});
	parser.addOption({{"T", "texture-format"}, "Texture format: jpeg|webp|basis|bc7|etc2 [jpeg]", "format", "jpeg"});
	parser.addOption({{"Q", "texture-quality"}, "Quality for lossy formats [95]", "n", "95"});
	parser.addOption({{"P", "texture-padding"}, "Padding between charts in pixels", "n", "2"});

	// Geometry compression
	parser.addOption({"compress", "Compress geometry patches with the Corto codec"});
	parser.addOption({"position-step", "Absolute position quantization step; mutually exclusive with --position-bits and explicit --error-factor", "f", "0"});
	parser.addOption({"position-bits", "Set position precision from the largest scene extent; mutually exclusive with --position-step and explicit --error-factor", "n", "0"});
	parser.addOption({"error-factor", "Position step from the global minimum node error [0.1]", "f", "0.1"});
	parser.addOption({"normal-bits", "Quantization precision for vertex normals [10]", "n", "10"});
	parser.addOption({"luma-bits", "Quantization precision for the red/luma color channel [6]", "n", "6"});
	parser.addOption({"chroma-bits", "Quantization precision for the green and blue/chroma channels [6]", "n", "6"});
	parser.addOption({"alpha-bits", "Quantization precision for the alpha color channel [5]", "n", "5"});
	parser.addOption({"texture-step", "Texture-coordinate quantization step in pixels [0.25]", "f", "0.25"});

	// Format options
	parser.addOption({{"n", "normals"}, "Force per-vertex normals"});
	parser.addOption({"no-normals", "Don't store normals"});
	parser.addOption({{"c", "colors"}, "Force per-vertex colors; missing colors are initialized to zero"});
	parser.addOption({"no-colors", "Don't store colors"});
	parser.addOption({"no-texcoords", "Don't store texture coordinates"});
	parser.addOption({{"d", "deepzoom"}, "Save each node to separate file"});

	// Transform options
	parser.addOption({"translate", "New origin X:Y:Z", "X:Y:Z", ""});
	parser.addOption({"scale", "Scale vector X:Y:Z", "X:Y:Z", ""});
	parser.addOption({"center", "Center bounding box"});
	parser.addOption({"colormap", "For .ts files: property:colormap", "prop:cm", ""});

	// Performance options
	parser.addOption({{"j", "threads"}, "Number of threads [4]", "n", "4"});
	parser.addOption({{"V", "verbosity"}, "Logging verbosity: silent|default|verbose", "level", "default"});

	// Resume option
	parser.addOption({"resume", "Resume build from existing levels.json in current directory"});
	parser.addOption({"legacy", "Write version 2 Nexus files with planar vertex data"});
	parser.addOption({"macronodes", "Export macronodes instead of micronodes to NXS"});
	parser.addOption({"nxs5", "Write NXS5 with macronode and micronode hierarchies"});

	// Add positional arguments
	parser.addPositionalArgument("inputs", "Input mesh file(s)", "<input files>");

	// Process arguments
	if (!parser.parse(QStringList::fromVector(QVector<QString>::fromList(
			QList<QString>() << QString::fromUtf8(argv[0])
			)))) {
		std::cerr << parser.errorText().toStdString() << std::endl;
		return false;
	}

	// Build arg list properly
	QStringList args;
	for (int i = 0; i < argc; ++i) {
		args << QString::fromUtf8(argv[i]);
	}

	if (!parser.parse(args)) {
		std::cerr << parser.errorText().toStdString() << std::endl;
		return false;
	}

	if (parser.isSet("help")) {
		parser.showHelp(0);
	}

	if (parser.isSet("version")) {
		parser.showVersion();
	}

	// Parse values
	output = parser.value("output");
	mtl = parser.value("mtl");
	faces_per_cluster = parser.value("faces").toInt();
	clusters_per_node = parser.value("clusters").toInt();
	macro_node_faces = parser.value("macro-faces").toInt();
	texel_weight = parser.value("texel-weight").toFloat();
	triangle_texel_ratio = parser.value("triangle-texel-ratio").toFloat();
	scaling = parser.value("scaling").toFloat();

	use_greedy = parser.isSet("greedy");

	// Parse texture format
	QString formatStr = parser.value("texture-format").toLower();
	if (formatStr == "jpeg" || formatStr == "jpg") {
		texture_format = TextureFormat::JPEG;
	} else if (formatStr == "png") {
		texture_format = TextureFormat::PNG;
	} else if (formatStr == "webp") {
		texture_format = TextureFormat::WebP;
	} else if (formatStr == "basis" || formatStr == "ktx2") {
		texture_format = TextureFormat::Basis;
	} else if (formatStr == "bc7" || formatStr == "dxt") {
		texture_format = TextureFormat::BC7;
	} else if (formatStr == "astc") {
		texture_format = TextureFormat::ASTC;
	} else if (formatStr == "etc2" || formatStr == "etc") {
		texture_format = TextureFormat::ETC2;
	} else {
		std::cerr << "Warning: unknown texture format '" << formatStr.toStdString()
				  << "', using JPEG\n";
		texture_format = TextureFormat::JPEG;
	}

	texture_quality = parser.value("texture-quality").toInt();
	compress_geometry = parser.isSet("compress");
	position_step = parser.value("position-step").toFloat();
	position_bits = parser.value("position-bits").toInt();
	error_factor = parser.value("error-factor").toFloat();
	normal_bits = parser.value("normal-bits").toInt();
	luma_bits = parser.value("luma-bits").toInt();
	chroma_bits = parser.value("chroma-bits").toInt();
	alpha_bits = parser.value("alpha-bits").toInt();
	texture_step = parser.value("texture-step").toFloat();

	const bool compression_options_set =
        parser.isSet("position-step") || parser.isSet("position-bits") || parser.isSet("error-factor") ||
		parser.isSet("normal-bits") || parser.isSet("luma-bits") ||
		parser.isSet("chroma-bits") || parser.isSet("alpha-bits") ||
		parser.isSet("texture-step");
	if (compression_options_set && !compress_geometry) {
		std::cerr << "Error: geometry quantization options require --compress\n";
		return false;
	}

	normals = parser.isSet("normals");
	no_normals = parser.isSet("no-normals");
	colors = parser.isSet("colors");
	no_colors = parser.isSet("no-colors");
	no_texcoords = parser.isSet("no-texcoords");
	deepzoom = parser.isSet("deepzoom");

	// Parse translate vector (X:Y:Z format)
	QString translateStr = parser.value("translate");
	if (!translateStr.isEmpty()) {
		QStringList parts = translateStr.split(':');
		if (parts.size() == 3) {
			translate.x = parts[0].toDouble();
			translate.y = parts[1].toDouble();
			translate.z = parts[2].toDouble();
		} else {
			std::cerr << "Warning: invalid translate format '" << translateStr.toStdString()
					  << "', expected X:Y:Z\n";
		}
	}

	// Parse scale vector (X:Y:Z format)
	QString scaleStr = parser.value("scale");
	if (!scaleStr.isEmpty()) {
		QStringList parts = scaleStr.split(':');
		if (parts.size() == 3) {
			scale.x = parts[0].toDouble();
			scale.y = parts[1].toDouble();
			scale.z = parts[2].toDouble();
		} else {
			std::cerr << "Warning: invalid scale format '" << scaleStr.toStdString()
					  << "', expected X:Y:Z\n";
		}
	}

	center = parser.isSet("center");
	colormap = parser.value("colormap");

	num_threads = parser.value("threads").toInt();
	QString verbosityStr = parser.value("verbosity").toLower();
	if (verbosityStr == "silent") {
		verbosity = Verbosity::Silent;
	} else if (verbosityStr == "default") {
		verbosity = Verbosity::Default;
	} else if (verbosityStr == "verbose") {
		verbosity = Verbosity::Verbose;
	} else {
		std::cerr << "Warning: unknown verbosity '" << verbosityStr.toStdString()
				  << "', using default\n";
		verbosity = Verbosity::Default;
	}
	LogStream::setVerbosity(verbosity);

	// Get positional arguments (input files)
	inputs = parser.positionalArguments();

	// Resume flag
	resume = parser.isSet("resume");
	legacy = parser.isSet("legacy");
	nxs5 = parser.isSet("nxs5");
	export_macronodes = parser.isSet("macronodes") || nxs5;

	if (inputs.isEmpty()) {
		std::cerr << "Error: no input files specified\n";
		parser.showHelp(1);
		return false;
	}

	// Expand directories
	expandDirectoryInputs();

	// Set default output if not specified
	if (output.isEmpty()) {
		setDefaultOutput();
	}

	// Validate parameters
    if (!validate(parser)) {
		return false;
	}

	return true;
}

bool BuildParameters::validate(QCommandLineParser &parser) const {
	if (nxs5 && legacy) {
		std::cerr << "Error: --nxs5 cannot be combined with --legacy\n";
		return false;
	}
    if (position_step != 0.0f && position_bits != 0.0f) {
		std::cerr << "Error: --position-step and --position-bits are mutually exclusive\n";
		return false;
	}
    if (parser.isSet("error-factor") && (position_step != 0.0f || position_bits != 0.0f)) {
		std::cerr << "Error: --error-factor cannot be combined with --position-step or --position-bits\n";
		return false;
	}
	if (compress_geometry) {
        if (position_step < 0.0f) {
			std::cerr << "Error: --position-step must be greater than zero\n";
			return false;
		}
        if (position_bits != 0.0f && (position_bits < 1 || position_bits > 21)) {
			std::cerr << "Error: --position-bits must be between 1 and 21\n";
			return false;
		}
        if (error_factor <= 0.0f) {
			std::cerr << "Error: --error-factor must be greater than zero\n";
			return false;
		}
		if (normal_bits < 2 || normal_bits > 16) {
			std::cerr << "Error: --normal-bits must be between 2 and 16\n";
			return false;
		}
		if (luma_bits < 1 || luma_bits > 8 ||
			chroma_bits < 1 || chroma_bits > 8 ||
			alpha_bits < 1 || alpha_bits > 8) {
			std::cerr << "Error: color quantization values must be between 1 and 8 bits\n";
			return false;
		}
		if (!std::isfinite(texture_step) || texture_step <= 0.0f) {
			std::cerr << "Error: --texture-step must be greater than zero\n";
			return false;
		}
	}

	// Validate node_faces range
	if (faces_per_cluster < 64 || faces_per_cluster > 8192) {
		std::cerr << "Error: faces per cluster must be between 64 and 8192\n";
		return false;
	}
	if (macro_node_faces <= 0) {
		std::cerr << "Error: faces per macro-node must be greater than zero\n";
		return false;
	}

	// Validate texture quality
	if (texture_quality < 70 || texture_quality > 100) {
		std::cerr << "Error: texture quality must be between 70 and 100\n";
		return false;
	}

	// Validate scaling factor
	if (scaling <= 0.2f || scaling >= 0.8f) {
		std::cerr << "Error: scaling factor must be between 0.2 and 0.8\n";
		return false;
	}

	if (triangle_texel_ratio <= 0.0f) {
		std::cerr << "Error: triangle-texel-ratio must be > 0\n";
		return false;
	}

	// Validate thread count
	if (num_threads < 1) {
		std::cerr << "Error: thread count must be at least 1\n";
		return false;
	}

	// Check output file extension
	if (!output.endsWith(".nxs") && !output.endsWith(".nxz")) {
		std::cerr << "Warning: output file should have .nxs or .nxz extension\n";
	}

	return true;
}

void BuildParameters::printUsage() {
	std::cout << "\nUsage: nxsbuild [options] <input files>\n\n";
	std::cout << "Construction options:\n";
	std::cout << "  -f, --faces <n>           Faces per cluster [256]\n";
	std::cout << "  -c, --clusters <n>        Clusters per node [4]\n";
	std::cout << "  -F, --macro-faces <n>     Faces per macro-node [32768]\n";
	std::cout << "  -w, --texel-weight <f>    Relative weight for texels [0.05]\n";
	std::cout << "  -R, --triangle-texel-ratio <f> Ideal triangle/texel ratio [6]\n";
	std::cout << "  -s, --scaling <f>         Decimation factor [0.5]\n";
	std::cout << "      --metis               Use METIS for triangle clustering\n\n";

	std::cout << "Texture format:\n";
	std::cout << "  -T, --texture-format <format>  Texture format: jpeg|png|webp|basis|bc7|astc|etc2 [jpeg]\n";
	std::cout << "  -Q, --texture-quality <n>      Quality for lossy formats 0-100 [95]\n\n";

	std::cout << "Geometry compression (Corto; use --compress to enable):\n";
	std::cout << "      --compress                 Compress geometry patches (NXS4 and NXS5)\n";
	std::cout << "      --position-step <f>        Absolute position quantization step; exclusive with --position-bits/--error-factor\n";
	std::cout << "      --position-bits <n>        Position precision from scene extent (1-21); exclusive with --position-step/--error-factor\n";
	std::cout << "      --error-factor <f>         Position step from global minimum node error [0.1]\n";
	std::cout << "      --normal-bits <n>          Normal precision in bits [10]\n";
	std::cout << "      --luma-bits <n>            Red/luma color precision in bits [6]\n";
	std::cout << "      --chroma-bits <n>          Green/blue chroma precision in bits [6]\n";
	std::cout << "      --alpha-bits <n>           Alpha precision in bits [5]\n";
	std::cout << "      --texture-step <f>         Texture-coordinate step in pixels [0.25]\n\n";

	std::cout << "Format options:\n";
	std::cout << "  -n, --normals             Force per-vertex normals\n";
	std::cout << "      --no-normals          Don't store normals\n";
	std::cout << "  -c, --colors              Save vertex colors\n";
	std::cout << "      --no-colors           Don't store colors\n";
	std::cout << "      --no-texcoords        Don't store texture coordinates\n";
	std::cout << "      --legacy              Write version 2 with planar vertex data\n";
	std::cout << "      --nxs5                Write NXS5 with macro and micro hierarchies\n";
	std::cout << "  -d, --deepzoom            Save each node to separate file\n\n";

	std::cout << "Transform options:\n";
	std::cout << "      --translate <X:Y:Z>   New origin\n";
	std::cout << "      --scale <X:Y:Z>       Scale vector\n";
	std::cout << "      --center              Center bounding box\n";
	std::cout << "      --colormap <prop:cm>  For .ts files\n\n";

	std::cout << "Performance options:\n";
	std::cout << "  -j, --threads <n>         Number of threads [4]\n\n";
	std::cout << "  -v, --verbosity <level>   Logging verbosity (silent|default|verbose)\n\n";

	std::cout << "Input/Output:\n";
	std::cout << "  -o, --output <file>       Output file (.nxs)\n";
	std::cout << "  -m, --mtl <file>          MTL file (for .obj)\n\n";
}

void BuildParameters::print() const {
	nx::log << "\nBuild Parameters:\n";
	nx::log << "  Input files: " << inputs.size() << " file(s)\n";
	nx::log << "  Output: " << output.toStdString() << "\n";
	nx::log << "  Faces per cluster: " << faces_per_cluster << "\n";
	nx::log << "  Clusters per node: " << clusters_per_node << "\n";
	nx::log << "  Faces per macro-node: " << macro_node_faces << "\n";
	nx::log << "  Scaling: " << scaling << "\n";
	nx::log << "  Texel weight: " << texel_weight << "\n";
	nx::log << "  Triangle/texel ratio: " << triangle_texel_ratio << "\n";

	// Print texture format
	nx::log << "  Texture format: ";
	switch (texture_format) {
	case TextureFormat::JPEG: nx::log << "JPEG"; break;
	case TextureFormat::PNG: nx::log << "PNG"; break;
	case TextureFormat::WebP: nx::log << "WebP"; break;
	case TextureFormat::Basis: nx::log << "Basis Universal"; break;
	case TextureFormat::BC7: nx::log << "BC7"; break;
	case TextureFormat::ASTC: nx::log << "ASTC"; break;
	case TextureFormat::ETC2: nx::log << "ETC2"; break;
	}
	nx::log << " (quality: " << texture_quality << ")\n";

	if (use_greedy) nx::log << "  Using greedy clustering\n";
	if (legacy) nx::log << "  Writing legacy version 2 planar vertex data\n";
	if (nxs5) nx::log << "  Writing NXS5 macro and micro hierarchies\n";
	if (compress_geometry) {
		nx::log << "  Geometry compression: Corto\n";
        if (position_step != 0.0f)
			nx::log << "  Position step: " << position_step << "\n";
        else if (position_bits != 0.0f)
			nx::log << "  Position bits: " << position_bits << "\n";
		else
			nx::log << "  Error factor: " << error_factor << "\n";
	}
	nx::log << "  Threads: " << num_threads << "\n";
	nx::log << "  Translate: (" << translate.x << ", " << translate.y << ", " << translate.z << ")\n";
	nx::log << "  Scale: (" << scale.x << ", " << scale.y << ", " << scale.z << ")\n";
	nx::log << "\n";
}

void BuildParameters::expandDirectoryInputs() {
	QStringList expanded;

	for (const QString& input : inputs) {
		QFileInfo info(input);
		if (info.isDir()) {
			QDir dir(input);
			QStringList filters;
			filters << "*.ply" << "*.obj" << "*.stl" << "*.off";
			QFileInfoList files = dir.entryInfoList(filters, QDir::Files);
			for (const QFileInfo& file : files) {
				expanded.append(file.absoluteFilePath());
			}
		} else {
			expanded.append(input);
		}
	}

	inputs = expanded;
}

void BuildParameters::setDefaultOutput() {
	if (inputs.isEmpty()) {
		output = "output.nxs";
		return;
	}

	// Replace the first input file's extension with the selected geometry format.
	QFileInfo info(inputs.first());
	const QString extension = compress_geometry ? ".nxz" : ".nxs";
	output = QDir::cleanPath(info.dir().filePath(info.completeBaseName() + extension));
}

} // namespace nx
