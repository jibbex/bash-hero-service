#include <server.hpp>

#include "config.hpp"
#include "clap.hpp"
#include "spdlog/spdlog.h"

using namespace bash_hero;

int main(int argc, char* argv[]) {
    const auto registry = std::make_unique<ArgRegistry>();

    registry->register_arg(OPTIONS.host);
    registry->register_arg(OPTIONS.port);
    registry->register_arg(OPTIONS.help);
    registry->register_arg(OPTIONS.verbose);
    registry->register_arg(OPTIONS.config_file);

    const auto config = parse_args(argc, argv, registry);
    const Server server {config};

    server.run();

    return 0;
}