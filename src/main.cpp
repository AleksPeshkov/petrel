#include <csignal>
#include "io.hpp"
#include "nnue.hpp"
#include "Uci.hpp"

using io::cerr;

namespace { void on_sigint(int) { std::exit(0); } }

int main(int argc, const char* argv[]) {
    std::signal(SIGINT, on_sigint);

    // speed tricks
    std::ios_base::sync_with_stdio(false);
    std::cin.tie(nullptr);
    cerr.tie(nullptr);

    std::string_view appName{"petrel"};
    if (argc > 0 && argv[0] != nullptr) {
        std::string_view path{argv[0]};
        auto pos = path.find_last_of("/\\");
        appName = (pos == std::string_view::npos) ? path : path.substr(pos + 1);
        if (!appName.empty()) { the_uci.setAppName(appName); }
    }

    nnue.validate_embedded();

    const char* initFileName = nullptr;
    bool runBench = false;
    std::string benchLimits;

    for (int i = 1; i < argc; ++i) {
        std::string_view option{argv[i]};

        if (option == "--file" || option == "-f") {
            if (++i >= argc) {
                cerr << appName << ": option '" << option << "' requires a filename\n";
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

        cerr << appName << ": unknown option " << option << '\n';
        return EXIT_FAILURE;
    }

    if (initFileName != nullptr) {
        std::ifstream initFile{initFileName};
        if (!initFile) {
            cerr << appName << ": error opening config file: " << initFileName << '\n';
            return EXIT_FAILURE;
        }

        the_uci.processInput(initFile);
    }

    if (runBench) {
        the_uci.bench(benchLimits);
        return EXIT_SUCCESS;
    }

    the_uci.processInput(std::cin);
    return EXIT_SUCCESS;
}
