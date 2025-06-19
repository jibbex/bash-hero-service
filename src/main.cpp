#include "config.hpp"
#include "clap.hpp"
#include "lxc_manager.hpp"
#include "spdlog/spdlog.h"

int main(int argc, char* argv[]) {
    auto  bash_hero::LxcManager { };
    const auto config = bash_hero::parse_args(argc, argv);
    spdlog::info(fmt::format("{}", config.server.port));
    return 0;
}