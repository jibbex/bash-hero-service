#include "clap.hpp"

#include <iostream>

namespace {

constexpr std::string_view HELP_TEXT = R"(
Usage: bash-hero-service [OPTIONS]
Options:
  --port <port>                Port for the WebSocket server (default: 8080).
  --host <host>                Host for the WebSocket server (default: "localhost").
  --verbose                    Enable verbose logging (default: false).
  --config <file>              Path to the configuration file (default: "config/server_config.json").
  --help                       Show this help message and exit.
)";

}

namespace bash_hero {

Options parse_args(int argc, char* argv[]) {
    Options options;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];

        if (arg == options.port.get_opt() && i + 1 < argc) {
            options.port.value = std::stoi(argv[++i]);
        } else if (arg == options.host.get_opt() && i + 1 < argc) {
            options.host.value = argv[++i];
        } else if (arg == options.verbose.get_opt()) {
            options.verbose.value = true;
        } else if (arg == options.config_file.get_opt() && i + 1 < argc) {
            options.config_file.value = argv[++i];
        } else if (arg == "--help") {
            std::cout << HELP_TEXT << std::endl;
            exit(0);
        } else {
            std::cerr << "Unknown argument: " << arg << std::endl;
            exit(1);
        }
    }

    return options;
}

}