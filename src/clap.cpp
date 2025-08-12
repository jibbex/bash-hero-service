/**
 * \file clap.cpp
 * \brief Implementation of command-line argument parsing utilities.
 *
 * This file contains the implementation of the argument parsing system
 * defined in clap.hpp, including the ArgRegistry class methods and
 * the main argument parsing function.
 *
 * \author AI Assistant
 * \date 2025-08-12
 * \copyright MIT License
 */
#include "clap.hpp"

#include <memory>

namespace bash_hero {

bool ArgRegistry::process(const std::string_view arg, char* argv[], int& i, int argc) {
    for (auto& processor : processors) {
        if (processor(arg, argv, i, argc)) {
            return true;
        }
    }
    return false;
}

ParsedOptions parse_args(const int argc, char* argv[]) {
    ParsedOptions options;

    // Create Arg objects for parsing
    Arg port_arg{"port", options.port};
    Arg host_arg{"host", options.host};
    Arg verbose_arg{"verbose", options.verbose};
    Arg config_arg{"config", options.config_file};
    Arg<void*> help_arg{"help", nullptr};

    // Create and setup registry
    auto registry = std::make_unique<ArgRegistry>();
    registry->register_arg(port_arg);
    registry->register_arg(host_arg);
    registry->register_arg(verbose_arg);
    registry->register_arg(config_arg);
    registry->register_arg(help_arg);

    // Process arguments
    for (int i = 1; i < argc; ++i) {
        if (std::string_view arg = argv[i]; arg == help_arg.get_opt()) {
            std::cout << HELP_TEXT << std::endl;
            std::exit(0);
        } else if (!registry->process(arg, argv, i, argc)) {
            spdlog::error("Unknown argument: {}\n", arg);
            std::cout << HELP_TEXT << std::endl;
            std::exit(1);
        }
    }

    // Extract parsed values
    options.port = port_arg.value;
    options.host = host_arg.value;
    options.verbose = verbose_arg.value;
    options.config_file = config_arg.value;

    return options;
}