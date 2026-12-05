#include <csignal>
#include "io.hpp"
#include "Bb.hpp"
#include "Hyperbola.hpp"
#include "nnue.hpp"
#include "PiMask.hpp"
#include "Score.hpp"
#include "Tt.hpp"
#include "Uci.hpp"

/**
* Startup constant initialization
*/
const Nnue nnue;
constexpr const InBetween inBetween; // 32k 64*64*8, used by constexpr CastlingRules
constinit const HyperbolaDir hyperbolaDir; // 4k 64*4*16
constinit const HyperbolaSq hyperbolaSq; // 1k 64*16
constinit const AttacksFrom attacksFrom; // 3k 6*64*8
constinit const PiOneMask piOneMask; // 256
constinit const CastlingRules castlingRules; // 128
constinit const PieceCountTable pieceCountTable; // 48 6*8

// global TT instance
Tt The_transpositionTable{64 * 1024 * 1024};

// global Uci instance
Uci The_uci{std::cout};

void io::error(std::string_view message) {
    The_uci.error(message);
}

#ifndef NDEBUG
void assert_fail(const char* assertion, const char* file, unsigned int line, const char* func) {
    io::error( std::string("Assertion failed (") + file + ":" + std::to_string(line) + "): " + func + ": " + assertion);
    std::exit(EXIT_FAILURE); // graceful exit without core dump
    __builtin_unreachable();
}
#endif

namespace { void on_sigint(int) { std::exit(0); } }

int main(int argc, const char* argv[]) {
    std::signal(SIGINT, on_sigint);

    // speed tricks
    std::ios_base::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::cerr.tie(nullptr);

    std::string_view appName{"petrel"};
    if (argc > 0 && argv[0] != nullptr) {
        std::string_view path{argv[0]};
        auto pos = path.find_last_of("/\\");
        appName = (pos == std::string_view::npos) ? path : path.substr(pos + 1);
        if (!appName.empty()) { The_uci.setAppName(appName); }
    }

    const char* initFileName = nullptr;
    bool runBench = false;
    std::string benchLimits;

    for (int i = 1; i < argc; ++i) {
        std::string_view option{argv[i]};

        if (option == "--file" || option == "-f") {
            if (++i >= argc) {
                std::cerr << appName << ": option '" << option << "' requires a filename\n";
                return EXIT_FAILURE;
            }

            initFileName = argv[i];
            continue;
        }

        if (option == "bench" || option == "--bench" || option == "-b") {
            // collect all remaining arguments
            while (++i < argc) {
                benchLimits += argv[i];
                benchLimits += " ";
            }

            runBench = true;
            continue;
        }

        if (option == "--version" || option == "-v") {
            std::cout << io::app_version << '\n';
            return EXIT_SUCCESS;
        }

        if (option == "--help" || option == "-h") {
            std::cout
                << "    Petrel: UCI chess engine\n"
                << "\nOptions:\n"
                << "    -f|--file [FILE]                Read and execute initial UCI commands from the specified file.\n"
                << "    -b|--bench|bench [GO LIMITS]    Search a set of benchmark positions, report total nodes and nps, and exit.\n"
                << "    -v|--version                    Display version information and exit.\n"
                << "    -h|--help                       Show this help message and exit.\n"
                << "\n"
            ;
            return EXIT_SUCCESS;
        }

        std::cerr << appName << ": unknown option " << option << '\n';
        return EXIT_FAILURE;
    }

    if (initFileName != nullptr) {
        std::ifstream initFile{initFileName};
        if (!initFile) {
            std::cerr << appName << ": error opening config file: " << initFileName << '\n';
            return EXIT_FAILURE;
        }

        The_uci.processInput(initFile);
    }

    if (runBench) {
        The_uci.bench(benchLimits);
        return EXIT_SUCCESS;
    }

    The_uci.processInput(std::cin);
    return EXIT_SUCCESS;
}
