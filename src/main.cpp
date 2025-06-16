#include "config.hpp"
#include "clap.hpp"
#include "spdlog/spdlog.h"

int main() {
    const auto config = bash_hero::Config::load_from_file("config/server_config.json");
    const auto options = bash_hero::parse_args(0, nullptr);
    spdlog::info(fmt::format("{}", config.server.port));
    return 0;
}