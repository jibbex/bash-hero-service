#include "config.hpp"

#include <fstream>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include "spdlog/spdlog.h"

namespace bash_hero {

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
        config.server.host = json.value("server_host", config.server.host);
        config.server.port = json.value("server_port", config.server.port);
        config.server.max_connections = json.value("server_max_connections", config.server.max_connections);
        config.server.timeout_sec = json.value("server_timeout_sec", config.server.timeout_sec);
        config.server.auth_timeout_sec = json.value("server_auth_timeout_sec", config.server.auth_timeout_sec);

        // Load containers configuration
        config.containers.base_template = json.value("containers_base_template", config.containers.base_template);
        config.containers.max_containers = json.value("containers_max_containers", config.containers.max_containers);
        config.containers.cpu_limit = json.value("containers_cpu_limit", config.containers.cpu_limit);
        config.containers.memory_limit = json.value("containers_memory_limit", config.containers.memory_limit);
        config.containers.storage_limit = json.value("containers_storage_limit", config.containers.storage_limit);
        config.containers.timeout_sec = json.value("containers_timeout_sec", config.containers.timeout_sec);

        // Load authentication configuration
        config.authentication.secret = json.value("authentication_secret", config.authentication.secret);
        config.authentication.api_key_hash = json.value("authentication_api_key_hash", config.authentication.api_key_hash);
        config.authentication.timeout_sec = json.value("authentication_timeout_sec", config.authentication.timeout_sec);

    } catch (const std::exception& e) {
        spdlog::error("Failed to load config from {}: {}", filename, e.what());
    }
    return config;
}

}
