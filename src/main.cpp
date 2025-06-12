#include "config.hpp"
#include "spdlog/spdlog.h"

int main() {
    const auto config = bash_hero::Config::load_from_file("config/server_2config.json");
    spdlog::info(fmt::format("{}", config.containers.timeout_sec));
    spdlog::info("Hello World!");
    spdlog::warn("This is a warning message.");
    spdlog::error("This is an error message.");
    spdlog::debug("This is a debug message, which may not appear if the log level is set higher than debug.");
    spdlog::critical("This is a critical message.");
    spdlog::trace("This is a trace message, which is usually the most verbose.");
    return 0;
}