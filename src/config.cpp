#include "config.hpp"
#include "spdlog/common.h"

#include <fstream>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace bash_hero::cfg {

Config::Config(): _old_level{DEFAULT_LEVEL} {}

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

Config& Config::load_from_file(std::string_view filename) {
    try {
        std::ifstream file(filename.data());
        if (!file.is_open()) {
            throw std::runtime_error("Could not open config file: " + std::string(filename));
        }
        nlohmann::json json;
        file >> json;

        // Load server configuration
        const auto server_json = json.value("server", nlohmann::json::object());
        instance().server.host = server_json.value("bind_address", instance().server.host);
        instance().server.port = server_json.value("port", instance().server.port);
        instance().server.max_connections = server_json.value("max_connections", instance().server.max_connections);
        instance().server.timeout_sec = server_json.value("idle_timeout", instance().server.timeout_sec);
        instance().server.auth_timeout_sec = server_json.value("auth_timeout", instance().server.auth_timeout_sec);

        // Load containers configuration
        const auto containers_json = json.value("containers", nlohmann::json::object());
        instance().containers.base_template = containers_json.value("base_template", instance().containers.base_template);
        instance().containers.max_containers = containers_json.value("max_containers", instance().containers.max_containers);
        instance().containers.cpu_limit = containers_json.value("cpu_limit", instance().containers.cpu_limit);
        instance().containers.memory_limit = containers_json.value("memory_limit", instance().containers.memory_limit);
        instance().containers.storage_limit = containers_json.value("storage_limit", instance().containers.storage_limit);
        instance().containers.timeout_sec = containers_json.value("timeout_seconds", instance().containers.timeout_sec);
        instance().containers.distribution = containers_json.value("distribution", instance().containers.distribution);
        instance().containers.release = containers_json.value("release", instance().containers.release);
        instance().containers.arch = containers_json.value("arch", instance().containers.arch);

        // Load authentication configuration
        const auto auth_json = json.value("authentication", nlohmann::json::object());
        instance().authentication.secret = auth_json.value("jwt_secret", instance().authentication.secret);
        instance().authentication.api_key_hash = auth_json.value("authentication_api_key_hash", instance().authentication.api_key_hash);
        instance().authentication.timeout_sec = auth_json.value("session_timeout", instance().authentication.timeout_sec);

        // Load logging configuration
        const auto log_json = json.value("logging", nlohmann::json::object());
        instance().logging.level = get_level(log_json.value("logging.level", "info"));
        instance().logging.log_format = log_json.value("log_format", instance().logging.log_format);
        instance().logging.console_format = log_json.value("log_format", instance().logging.console_format);
        instance().logging.log_file = log_json.value("file_path", instance().logging.log_file);
    } catch (const std::exception& e) {
        spdlog::error("Failed to load config from {}: {}", filename, e.what());
    }
    return instance();
}

const Server &Config::get_server() const noexcept {
    return server;
}

const Containers &Config::get_container() const noexcept {
    return containers;
}

const Authentication &Config::get_authentication() const noexcept {
    return authentication;
}

const Logging &Config::get_logging() const noexcept {
    return logging;
}

void Config::set_verbosity(bool is_verbose) noexcept {
    if (is_verbose) {
        _old_level = logging.level;
        logging.level = spdlog::level::debug;
    } else {
        logging.level = _old_level;
        _old_level = DEFAULT_LEVEL;
    }
    verbose = is_verbose;
}

void Config::set_server(Server &&new_server) {
    static const Server def {};
    if (def.port != new_server.port) {
        server.port = new_server.port;
    }
    if (def.host != new_server.host) {
        server.host = new_server.host;
    }
    if (def.timeout_sec != new_server.timeout_sec) {
        server.timeout_sec = new_server.timeout_sec;
    }
    if (def.auth_timeout_sec != new_server.auth_timeout_sec) {
        server.auth_timeout_sec = new_server.auth_timeout_sec;
    }
    if (def.max_connections != new_server.max_connections) {
        server.max_connections = new_server.max_connections;
    }
}

}
