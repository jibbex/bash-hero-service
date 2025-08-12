/**
 * \file config.cpp
 * \brief Implementation of the configuration management system.
 *
 * This file contains the implementation of the Config singleton class,
 * including JSON loading, validation, and configuration management
 * functionality for the Bash Hero Service.
 */
#include "config.hpp"

#include <fstream>
#include <stdexcept>
#include <array>

#include "spdlog/common.h"
#include "fmt/core.h"
#include "nlohmann/json.hpp"

namespace {

/// Default logging level for the application
    constexpr spdlog::level::level_enum DEFAULT_LEVEL = spdlog::level::info;

/// Minimum allowed port number (avoiding privileged ports)
    constexpr std::uint16_t MIN_PORT = 1024;

/// Maximum allowed port number
    constexpr std::uint16_t MAX_PORT = 65535;

/// Maximum allowed container count
    constexpr std::uint32_t MAX_CONTAINERS = 1000;

/// Minimum session timeout (5 minutes)
    constexpr std::uint32_t MIN_TIMEOUT_SEC = 300;

/// Maximum session timeout (24 hours)
    constexpr std::uint32_t MAX_TIMEOUT_SEC = 86400;

}

namespace bash_hero::cfg {

    Config::Config():
            verbose_(false),
            old_level_{DEFAULT_LEVEL} {}

    spdlog::level::level_enum Config::get_level(const std::string_view level) {
        using namespace std::string_view_literals;
        constexpr auto level_map = std::array{
                std::pair{"trace"sv, spdlog::level::trace},
                std::pair{"debug"sv, spdlog::level::debug},
                std::pair{"info"sv, spdlog::level::info},
                std::pair{"warn"sv, spdlog::level::warn},
                std::pair{"error"sv, spdlog::level::err},
                std::pair{"critical"sv, spdlog::level::critical},
                std::pair{"off"sv, spdlog::level::off}
        };
        for (const auto& [name, enum_val] : level_map) {
            if (level == name) return enum_val;
        }
        return DEFAULT_LEVEL;
    }

    Config& Config::instance() {
        static Config instance;
        return instance;
    }

    std::expected<Config*, std::nullopt_t> Config::load_from_file(const std::string& filename) {
        try {
            std::ifstream file(filename);
            if (!file.is_open()) {
                spdlog::error("Could not open config file: {}", filename);
                return std::unexpected(std::nullopt);
            }

            nlohmann::json json;
            file >> json;

            auto& config_instance = instance();
            if (!config_instance.load_from_json(json)) {
                return std::unexpected(std::nullopt);
            }

            // Validate configuration
            if (auto validation_result = config_instance.validate(); !validation_result) {
                spdlog::error("Configuration validation failed: {}", validation_result.error());
                return std::unexpected(std::nullopt);
            }

            spdlog::debug("Configuration loaded successfully from: {}", filename);
            return &config_instance;

        } catch (const nlohmann::json::parse_error& e) {
            spdlog::error("JSON parse error in {}: {}", filename, e.what());
            return std::unexpected(std::nullopt);
        } catch (const std::exception &e) {
            spdlog::error("Failed to load config from {}: {}", filename, e.what());
            return std::unexpected(std::nullopt);
        }
    }

    std::expected<Config*, std::nullopt_t> Config::load_from_string(const std::string& json_content) {
        try {
            nlohmann::json json = nlohmann::json::parse(json_content);

            auto& config_instance = instance();
            if (!config_instance.load_from_json(json)) {
                return std::unexpected(std::nullopt);
            }

            // Validate configuration
            if (auto validation_result = config_instance.validate(); !validation_result) {
                spdlog::error("Configuration validation failed: {}", validation_result.error());
                return std::unexpected(std::nullopt);
            }

            spdlog::debug("Configuration loaded successfully from string");
            return &config_instance;

        } catch (const nlohmann::json::parse_error& e) {
            spdlog::error("JSON parse error: {}", e.what());
            return std::unexpected(std::nullopt);
        } catch (const std::exception &e) {
            spdlog::error("Failed to load config from string: {}", e.what());
            return std::unexpected(std::nullopt);
        }
    }

    bool Config::load_from_json(const nlohmann::json& json) {
        try {
            // Load server configuration
            if (json.contains("server")) {
                const auto server_json = json["server"];
                server_config_.host = server_json.value("bind_address", server_config_.host);
                server_config_.port = server_json.value("port", server_config_.port);
                server_config_.timeout_sec = server_json.value("idle_timeout", server_config_.timeout_sec);
                server_config_.enable_compression = server_json.value("enable_compression", server_config_.enable_compression);
            }

            // Load containers configuration
            if (json.contains("containers")) {
                const auto containers_json = json["containers"];
                container_config_.max_containers = containers_json.value("max_containers", container_config_.max_containers);
                container_config_.cpu_limit = containers_json.value("cpu_limit", container_config_.cpu_limit);
                container_config_.memory_limit = containers_json.value("memory_limit", container_config_.memory_limit);
                container_config_.timeout_sec = containers_json.value("timeout_seconds", container_config_.timeout_sec);
                container_config_.distribution = containers_json.value("distribution", container_config_.distribution);
                container_config_.release = containers_json.value("release", container_config_.release);
                container_config_.arch = containers_json.value("arch", container_config_.arch);
                container_config_.ephemeral = containers_json.value("ephemeral", container_config_.ephemeral);
            }

            // Load authentication configuration
            if (json.contains("authentication")) {
                const auto auth_json = json["authentication"];
                auth_config_.secret = auth_json.value("jwt_secret", auth_config_.secret);
                auth_config_.api_key_hash = auth_json.value("api_key_hash", auth_config_.api_key_hash);
                auth_config_.timeout_sec = auth_json.value("session_timeout", auth_config_.timeout_sec);
                auth_config_.require_auth = auth_json.value("require_auth", auth_config_.require_auth);
                auth_config_.auth_method = auth_json.value("auth_method", auth_config_.auth_method);
            }

            // Load logging configuration
            if (json.contains("logging")) {
                const auto log_json = json["logging"];
                logging_config_.level = get_level(log_json.value("level", "info"));
                logging_config_.pattern = log_json.value("format", logging_config_.pattern);
                logging_config_.file_path = log_json.value("file_path", logging_config_.file_path);

                if (log_json.contains("console_output")) {
                    if (log_json["console_output"].is_boolean()) {
                        logging_config_.console_output = log_json["console_output"];
                    } else if (log_json["console_output"].is_string()) {
                        logging_config_.console_output = normalize_cmd_cond(log_json["console_output"].get<std::string>());
                    }
                }
            }

            apply_defaults();
            return true;

        } catch (const std::exception& e) {
            spdlog::error("Error parsing JSON configuration: {}", e.what());
            return false;
        }
    }

    std::expected<void, std::string> Config::validate() const {
        // Validate server configuration
        if (server_config_.port < MIN_PORT || server_config_.port > MAX_PORT) {
            return std::unexpected(fmt::format("Invalid port number: {} (must be {}-{})",
                                               server_config_.port, MIN_PORT, MAX_PORT));
        }

        if (server_config_.host.empty() || server_config_.host.length() > 255) {
            return std::unexpected("Invalid host: must be non-empty and less than 256 characters");
        }

        if (server_config_.timeout_sec < MIN_TIMEOUT_SEC || server_config_.timeout_sec > MAX_TIMEOUT_SEC) {
            return std::unexpected(fmt::format("Invalid server timeout: {} (must be {}-{})",
                                               server_config_.timeout_sec, MIN_TIMEOUT_SEC, MAX_TIMEOUT_SEC));
        }

        // Validate container configuration
        if (container_config_.max_containers == 0 || container_config_.max_containers > MAX_CONTAINERS) {
            return std::unexpected(fmt::format("Invalid max_containers: {} (must be 1-{})",
                                               container_config_.max_containers, MAX_CONTAINERS));
        }

        if (container_config_.cpu_limit <= 0.0 || container_config_.cpu_limit > 64.0) {
            return std::unexpected(fmt::format("Invalid CPU limit: {} (must be 0.1-64.0)",
                                               container_config_.cpu_limit));
        }

        if (container_config_.timeout_sec < MIN_TIMEOUT_SEC || container_config_.timeout_sec > MAX_TIMEOUT_SEC) {
            return std::unexpected(fmt::format("Invalid container timeout: {} (must be {}-{})",
                                               container_config_.timeout_sec, MIN_TIMEOUT_SEC, MAX_TIMEOUT_SEC));
        }

        // Validate memory limit format (should be like "512M", "1G", etc.)
        const auto& mem_limit = container_config_.memory_limit;
        if (mem_limit.empty() ||
            (mem_limit.back() != 'M' && mem_limit.back() != 'G' && mem_limit.back() != 'K')) {
            return std::unexpected(fmt::format("Invalid memory limit format: {} (should end with K, M, or G)", mem_limit));
        }

        // Validate authentication configuration
        if (auth_config_.timeout_sec < MIN_TIMEOUT_SEC || auth_config_.timeout_sec > MAX_TIMEOUT_SEC) {
            return std::unexpected(fmt::format("Invalid auth timeout: {} (must be {}-{})",
                                               auth_config_.timeout_sec, MIN_TIMEOUT_SEC, MAX_TIMEOUT_SEC));
        }

        if (auth_config_.require_auth && auth_config_.secret.empty() && auth_config_.api_key_hash.empty()) {
            return std::unexpected("Authentication required but no secret or API key hash provided");
        }

        // Validate logging configuration
        if (!logging_config_.file_path.empty()) {
            // Basic path validation - should be absolute or relative but not empty
            if (logging_config_.file_path.length() > 4096) {
                return std::unexpected("Log file path too long (max 4096 characters)");
            }
        }

        return {};
    }

    void Config::apply_defaults() {
        // Apply any additional default logic here
        // Currently defaults are set in the struct definitions

        // Ensure at least one logging output is enabled
        if (!logging_config_.console_output && logging_config_.file_path.empty()) {
            logging_config_.console_output = true;
            spdlog::warn("No logging output configured, enabling console output");
        }
    }

    void Config::set_verbose(bool is_verbose) noexcept {
        if (is_verbose && !verbose_) {
            // Switching to verbose mode
            old_level_ = logging_config_.level;
            logging_config_.level = spdlog::level::debug;
            spdlog::set_level(spdlog::level::debug);
            verbose_ = true;
            spdlog::debug("Verbose logging enabled");
        } else if (!is_verbose && verbose_) {
            // Switching from verbose mode
            logging_config_.level = old_level_;
            spdlog::set_level(old_level_);
            verbose_ = false;
            spdlog::info("Verbose logging disabled");
        }
    }

} // namespace bash_hero::cfg