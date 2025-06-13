#include "config.hpp"
#include "spdlog/spdlog.h"

int main() {
    const auto config = bash_hero::Config::load_from_file("config/server_config.json");
    spdlog::info(fmt::format("{}", config.server.port));
    return 0;
}