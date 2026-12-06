#include "app/Application.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

namespace {

bool parseResolution(const char* value, uint32_t& width, uint32_t& height) {
    int consumed = 0;
    unsigned int parsedWidth = 0;
    unsigned int parsedHeight = 0;
    if (std::sscanf(value, "%ux%u%n", &parsedWidth, &parsedHeight, &consumed) != 2 ||
        value[consumed] != '\0' || parsedWidth == 0 || parsedHeight == 0) {
        return false;
    }
    width = parsedWidth;
    height = parsedHeight;
    return true;
}

bool parseSegmentCount(const char* value, uint32_t& segmentCount) {
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0 || parsed > UINT32_MAX) {
        return false;
    }
    segmentCount = static_cast<uint32_t>(parsed);
    return true;
}

bool parseFrameCount(const char* value, uint32_t& frameCount) {
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(value, &end, 10);
    if (end == value || *end != '\0' || parsed > UINT32_MAX) {
        return false;
    }
    frameCount = static_cast<uint32_t>(parsed);
    return true;
}

void printUsage() {
    std::puts(
        "Usage: FluidBrushCG [--validation] [--frames N] [--resolution WxH] "
        "[--demo-segments N] [--profile FILE.csv] [--warmup N]\n"
        "         [--integrator midpoint|euler] [--capture FILE.ppm]\n"
        "  --validation  enable the Khronos validation layer (default in Debug builds)\n"
        "  --frames N    exit after N presented frames (smoke testing)\n"
        "  --resolution  evaluate the canvas at WxH (default: match window)\n"
        "  --demo-segments N create a deterministic stroke with N segments\n"
        "  --profile CSV export GPU compute/graphics timestamps after warm-up\n"
        "  --warmup N    frames excluded from profile statistics (default: 30)\n"
        "  --integrator  midpoint (default) or adaptive Euler baseline\n"
        "  --capture PPM save the final GPU canvas as a binary PPM image");
}

bool parseArguments(int argc, char** argv, ApplicationOptions& options) {
#ifndef NDEBUG
    options.validation = true;
#endif
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--validation") == 0) {
            options.validation = true;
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
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            char* end = nullptr;
            options.maxFrames = std::strtoull(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0') {
                return false;
            }
        } else {
            return false;
        }
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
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
