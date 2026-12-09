#include "app/Application.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <charconv>
#include <cmath>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {

template <typename T>
bool parseUnsigned(const char* begin, const char* end, T& result) {
    const auto parsed = std::from_chars(begin, end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

bool parseResolution(const char* value, uint32_t& width, uint32_t& height) {
    const char* separator = std::strchr(value, 'x');
    const char* end = value + std::strlen(value);
    if (separator == nullptr || !parseUnsigned(value, separator, width) ||
        !parseUnsigned(separator + 1, end, height) || width == 0 || height == 0) {
        return false;
    }
    return true;
}

bool parseSegmentCount(const char* value, uint32_t& segmentCount) {
    return parseUnsigned(value, value + std::strlen(value), segmentCount) && segmentCount != 0;
}

bool parseFrameCount(const char* value, uint32_t& frameCount) {
    return parseUnsigned(value, value + std::strlen(value), frameCount);
}

bool parseBrushRadius(const char* value, float& radius) {
    char* end = nullptr;
    radius = std::strtof(value, &end);
    return end != value && *end == '\0' && std::isfinite(radius) &&
           radius >= BrushRenderer::kMinBrushRadius && radius <= BrushRenderer::kMaxBrushRadius;
}

void printUsage() {
    std::puts(
        "Usage: FluidBrushCG [--validation] [--frames N] [--resolution WxH] "
        "[--demo-segments N] [--profile FILE.csv] [--warmup N]\n"
        "         [--integrator midpoint|euler] [--capture FILE.ppm] [--brush-radius N]\n"
        "         [--image FILE] [--no-vsync] [--repeated-resampling]\n"
        "  --validation  enable the Khronos validation layer (default in Debug builds)\n"
        "  --frames N    exit after N presented frames (smoke testing)\n"
        "  --resolution  evaluate the canvas at WxH (default: match window)\n"
        "  --demo-segments N create a deterministic stroke with N segments\n"
        "  --profile CSV export GPU compute/graphics timestamps after warm-up\n"
        "  --no-vsync    use immediate presentation if supported (may tear)\n"
        "  --repeated-resampling  experiment: resample the previous canvas for each segment\n"
        "  --warmup N    frames excluded from profile statistics (default: 30)\n"
        "  --integrator  midpoint (default) or adaptive Euler baseline\n"
        "  --capture PPM save the final GPU canvas as a binary PPM image\n"
        "  --brush-radius N set brush radius in canvas units (0.02-0.22; default 0.07)\n"
        "  --image FILE  use an image as the starting canvas (default: procedural marble)");
}

bool parseArguments(int argc, char** argv, ApplicationOptions& options) {
#ifndef NDEBUG
    options.validation = true;
#endif
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--validation") == 0) {
            options.validation = true;
        } else if (std::strcmp(argv[i], "--no-vsync") == 0) {
            options.noVsync = true;
        } else if (std::strcmp(argv[i], "--repeated-resampling") == 0) {
            options.repeatedResampling = true;
        } else if (std::strcmp(argv[i], "--resolution") == 0 && i + 1 < argc) {
            if (!parseResolution(argv[++i], options.canvasWidth, options.canvasHeight)) {
                return false;
            }
        } else if (std::strcmp(argv[i], "--demo-segments") == 0 && i + 1 < argc) {
            if (!parseSegmentCount(argv[++i], options.demoSegmentCount)) {
                return false;
            }
        } else if (std::strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
            options.profileCsv = argv[++i];
            if (options.profileCsv.empty()) {
                return false;
            }
        } else if (std::strcmp(argv[i], "--warmup") == 0 && i + 1 < argc) {
            if (!parseFrameCount(argv[++i], options.warmupFrames)) {
                return false;
            }
        } else if (std::strcmp(argv[i], "--integrator") == 0 && i + 1 < argc) {
            const char* integrator = argv[++i];
            if (std::strcmp(integrator, "midpoint") == 0) {
                options.eulerBaseline = false;
            } else if (std::strcmp(integrator, "euler") == 0) {
                options.eulerBaseline = true;
            } else {
                return false;
            }
        } else if (std::strcmp(argv[i], "--capture") == 0 && i + 1 < argc) {
            options.capturePpm = argv[++i];
            if (options.capturePpm.empty()) {
                return false;
            }
        } else if (std::strcmp(argv[i], "--image") == 0 && i + 1 < argc) {
            options.sourceImage = argv[++i];
            if (options.sourceImage.empty()) {
                return false;
            }
        } else if (std::strcmp(argv[i], "--brush-radius") == 0 && i + 1 < argc) {
            if (!parseBrushRadius(argv[++i], options.brushRadius)) {
                return false;
            }
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            const char* value = argv[++i];
            if (!parseUnsigned(value, value + std::strlen(value), options.maxFrames)) {
                return false;
            }
        } else {
            return false;
        }
    }
    return true;
}

}  // namespace

int runApplication(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--help") == 0) {
        printUsage();
        return 0;
    }

    ApplicationOptions options;
    if (!parseArguments(argc, argv, options)) {
        printUsage();
        return 2;
    }

    try {
        Application application(options);
        application.run();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Fatal error: %s\n", error.what());
        return 1;
    }
    return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> arguments;
    std::vector<char*> pointers;
    arguments.reserve(static_cast<size_t>(argc));
    pointers.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1,
                                                nullptr, 0, nullptr, nullptr);
        if (length == 0) {
            std::fprintf(stderr, "Fatal error: Cannot convert command-line argument to UTF-8\n");
            return 1;
        }
        std::string value(static_cast<size_t>(length), '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, value.data(),
                                length, nullptr, nullptr) == 0) {
            std::fprintf(stderr, "Fatal error: Cannot convert command-line argument to UTF-8\n");
            return 1;
        }
        value.pop_back();
        arguments.push_back(std::move(value));
    }
    for (std::string& value : arguments) {
        pointers.push_back(value.data());
    }
    return runApplication(argc, pointers.data());
}
#else
int main(int argc, char** argv) {
    return runApplication(argc, argv);
}
#endif
