#include "config.hpp"

#include <fstream>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include "spdlog/spdlog.h"

namespace bash_hero {

spdlog::level::level_enum Config::get_level(const std::string_view level) {
    if (level == "trace") {
        return spdlog::level::trace;
    } else if (level == "debug") {
        return spdlog::level::debug;
    } else if (level == "info") {
        return spdlog::level::info;
    } else if (level == "warn") {
        return spdlog::level::warn;
    } else if (level == "error") {
        return spdlog::level::err;
    } else if (level == "critical") {
        return spdlog::level::critical;
    } else if (level == "off") {
        return spdlog::level::off;
    }

    return spdlog::level::debug; // Default level
}

Config Config::load_from_file(std::string_view filename) {
    Config config;
    try {
        std::ifstream file(filename.data());
        if (!file.is_open()) {
            throw std::runtime_error("Could not open config file: " + std::string(filename));
        }
        nlohmann::json json;
        file >> json;

        // Load server configuration
        const auto server_json = json.value("server", nlohmann::json::object());
        config.server.host = server_json.value("bind_address", config.server.host);
        config.server.port = server_json.value("port", config.server.port);
        config.server.max_connections = server_json.value("max_connections", config.server.max_connections);
        config.server.timeout_sec = server_json.value("idle_timeout", config.server.timeout_sec);
        config.server.auth_timeout_sec = server_json.value("auth_timeout", config.server.auth_timeout_sec);

        // Load containers configuration
        const auto containers_json = json.value("containers", nlohmann::json::object());
        config.containers.base_template = containers_json.value("base_template", config.containers.base_template);
        config.containers.max_containers = containers_json.value("max_containers", config.containers.max_containers);
        config.containers.cpu_limit = containers_json.value("cpu_limit", config.containers.cpu_limit);
        config.containers.memory_limit = containers_json.value("memory_limit", config.containers.memory_limit);
        config.containers.storage_limit = containers_json.value("storage_limit", config.containers.storage_limit);
        config.containers.timeout_sec = containers_json.value("timeout_seconds", config.containers.timeout_sec);
        config.containers.distribution = containers_json.value("distribution", config.containers.distribution);
        config.containers.release = containers_json.value("release", config.containers.release);
        config.containers.arch = containers_json.value("arch", config.containers.arch);

        // Load authentication configuration
        const auto auth_json = json.value("authentication", nlohmann::json::object());
        config.authentication.secret = auth_json.value("jwt_secret", config.authentication.secret);
        config.authentication.api_key_hash = auth_json.value("authentication_api_key_hash", config.authentication.api_key_hash);
        config.authentication.timeout_sec = auth_json.value("session_timeout", config.authentication.timeout_sec);

        // Load logging configuration
        const auto log_json = json.value("logging", nlohmann::json::object());
        config.logging.level = Config::get_level(log_json.value("logging.level", "info"));
        config.logging.log_format = log_json.value("log_format", config.logging.log_format);
        config.logging.console_format = log_json.value("log_format", config.logging.console_format);
        config.logging.log_file = log_json.value("file_path", config.logging.log_file);
    } catch (const std::exception& e) {
        spdlog::error("Failed to load config from {}: {}", filename, e.what());
    }
    return config;
}

}
