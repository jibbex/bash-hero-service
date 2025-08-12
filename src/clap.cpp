/**
 * \file clap.cpp
 * \brief Implementation of command-line argument parsing utilities.
 *
 * This file contains the implementation of the argument parsing system
 * defined in clap.hpp, including the ArgRegistry class methods and
 * the main argument parsing function.
 */
#include "clap.hpp"

#include <cstdlib>
#include <memory>

namespace bash_hero {

bool ArgRegistry::process(const std::string_view arg, char *argv[], int &i, int argc) {
    for (auto &processor : processors) {
        if (processor(arg, argv, i, argc)) {
            return true;
        }
    }
    return false;
}

ParsedOptions parse_args(const int argc, char *argv[]) {
    ParsedOptions options;

    // Create Arg objects for parsing
    Arg<uint32_t> port_arg{"port", "P", options.port};
    Arg<std::string> host_arg{"host", "H", options.host};
    Arg<std::string> config_arg{"config", "c", options.config_file};
    Arg<bool> verbose_arg{"verbose", "V", options.verbose};
    Arg<bool> version_arg{"version", "v", false};
    Arg<bool> help_arg{"help", "h", false};

    // Create and setup registry
    auto registry = std::make_unique<ArgRegistry>();
    registry->register_arg(port_arg);
    registry->register_arg(host_arg);
    registry->register_arg(verbose_arg);
    registry->register_arg(config_arg);
    registry->register_arg(version_arg);
    registry->register_arg(help_arg);


    // Process arguments
    for (int i = 1; i < argc; ++i) {
        if (!registry->process(argv[i], argv, i, argc)) {
            spdlog::error("Unknown argument: {}\n", argv[i]);
            print_usage(argv[0]);
            std::exit(EXIT_FAILURE);
        }
    }

    if (help_arg.value) {
        print_usage(argv[0]);
        std::exit(EXIT_SUCCESS);
    } else if (version_arg.value) {
        print_version();
        std::exit(EXIT_SUCCESS);
    }

    // Extract parsed values
    options.port = port_arg.value;
    options.host = host_arg.value;
    options.verbose = verbose_arg.value;
    options.config_file = config_arg.value;

    return options;
}

}