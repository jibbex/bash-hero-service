#include <server.hpp>


#include "config.hpp"
#include "clap.hpp"
#include "spdlog/spdlog.h"

using namespace bash_hero;

int main(const int argc, char* argv[]) {
    const auto registry = std::make_unique<ArgRegistry>();
    registry->register_arg(OPTIONS.host);
    registry->register_arg(OPTIONS.port);
    registry->register_arg(OPTIONS.help);
    registry->register_arg(OPTIONS.verbose);
    registry->register_arg(OPTIONS.config_file);

    parse_args(argc, argv, registry);

    spdlog::set_pattern(cfg::Config::instance().get_logging().console_format);
    spdlog::set_level(cfg::Config::instance().get_logging().level);

    const Server server{cfg::Config::instance()};
    server.run();

    return 0;
}
