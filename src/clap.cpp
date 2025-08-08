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

Config parse_args(const int argc, char* argv[], const std::unique_ptr<ArgRegistry>& registry) {
    for (int i = 1; i < argc; ++i) {
        if (std::string_view arg = argv[i]; arg == OPTIONS.help.get_opt()) {
            std::cout << HELP_TEXT << std::endl;
            exit(0);
        } else if (!registry->process(arg, argv, i, argc)) {
            spdlog::error("Unknown argument: {}", arg);
            exit(1);
        }
    }

    Config config = Config::load_from_file(OPTIONS.config_file.value);
    config.verbose = OPTIONS.verbose.value;

    if (OPTIONS.verbose.value) {
	    config.logging.level = spdlog::level::debug; 
    }

    if (!OPTIONS.is_default_port()) {
        config.server.port = OPTIONS.port.value;
    }

    spdlog::debug("PORT: {0:d}\nCONFIG PORT: {0:d}", OPTIONS.port.value, config.server.port);

    return config;
}

}
