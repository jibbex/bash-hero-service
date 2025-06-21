#include "clap.hpp"

namespace bash_hero {

bool ArgRegistry::process(const std::string_view arg, char* argv[], int& i, int argc) {
    for (auto& processor : processors) {
        if (processor(arg, argv, i, argc)) {
            return true;
        }
    }
    return false;
}


Config parse_args(int argc, char* argv[]) {
    Options options;
    ArgRegistry registry;

    registry.register_arg(options.host);
    registry.register_arg(options.port);
    registry.register_arg(options.help);
    registry.register_arg(options.verbose);
    registry.register_arg(options.config_file);

    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];

        if (arg == options.help.get_opt()) {
            std::cout << HELP_TEXT << std::endl;
            exit(0);
        }

        if (!registry.process(arg, argv, i, argc)) {
            spdlog::error("Unknown argument: {}", arg);
            exit(1);
        }
    }

    Config config = Config::load_from_file(options.config_file.value);

    config.server.port = options.port.value;
    config.server.host = options.host.value;
    config.verbose = options.verbose.value;

    return config;
}

}