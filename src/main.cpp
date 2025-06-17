#include "config.hpp"
#include "clap.hpp"
#include "spdlog/spdlog.h"

int main(int argc, char* argv[]) {
    const auto config = bash_hero::parse_args(argc, argv);
    spdlog::info(fmt::format("{}", config.server.port));
    return 0;
}