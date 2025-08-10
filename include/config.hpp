#pragma once

#include <string>
#include <string_view>

#include "spdlog/spdlog.h"

namespace bash_hero {

/**
 * \struct Config
 * \brief Represents the configuration structure for the Bash Hero Service.
 *
 * This struct encapsulates all configuration parameters required for the service,
 * including server settings, container settings, and authentication settings.
 * It provides default values for all parameters and a static method to load
 * configuration from a file.
 */
struct Config {
    bool verbose = false; ///< Enable verbose logging (default: false).

    /**
     * \struct Server
     * \brief Configuration for the WebSocket server.
     *
     * Contains settings related to the WebSocket server, such as port, connection limits,
     * and timeout values.
     */
    struct Server {
        std::string host = "localhost"; ///< Host for the WebSocket server (default: "localhost").
        std::uint16_t port = 8080u; ///< Default port for the WebSocket server (default: 8080).
        int max_connections = 100; ///< Maximum number of concurrent connections (default: 100).
        int auth_timeout_sec = 10; ///< Timeout for authentication in seconds (default: 10).
        unsigned short timeout_sec = 30; ///< Timeout for idle connections in seconds (default: 30).
    } server;

    /**
     * \struct Containers
     * \brief Configuration for LXC containers.
     *
     * Contains settings related to the creation and management of LXC containers,
     * including resource limits and timeouts.
     */
    struct Containers {
        std::string base_template = "bash-hero-template"; ///< Base template for containers (default: "bash-hero-template").
        int max_containers = 50; ///< Maximum number of concurrent containers (default: 50).
        double cpu_limit = 1.0; ///< CPU limit per container (default: 1.0, meaning 1 vCPU).
        std::string memory_limit = "512M"; ///< Memory limit per container (default: "512M").
        std::string storage_limit = "2G"; ///< Storage limit per container (default: "2G").
        int timeout_sec = 3600; ///< Lifetime of a container in seconds (default: 3600).
        std::string distribution = "alpine"; ///< Distribution for the container (default: "alpine").
        std::string release = "edge" ; ///< Release version of the distribution (default: "3.22").
        std::string arch = "amd64"; ///< Architecture for the container (default: "amd64").
    } containers;

    /**
     * \struct Authentication
     * \brief Configuration for authentication mechanisms.
     *
     * Contains settings related to authentication, including secrets for JWT tokens,
     * API key hashes, and session timeouts.
     */
    struct Authentication {
        std::string secret = "default_secret"; ///< Secret key for JWT token validation (default: "default_secret").
        std::string api_key_hash = "default_api_key_hash"; ///< Hashed API key for API key authentication (default: "default_api_key_hash").
        int timeout_sec = 1800; ///< Session timeout in seconds (default: 1800).
    } authentication;

    /**
     * \struct Logging
     * \brief Configuration for logging settings.
     *
     * Contains settings related to logging, including log levels, formats,
     * and whether to enable console or file logging.
     */
    struct Logging {
        spdlog::level::level_enum level = spdlog::level::info; ///< Default log level (default: info).
        std::string_view log_file = "bash-hero.log"; ///< Default log file name.
        std::string log_format = "[%Y-%m-%d %H:%M:%S] [%l] %v"; ///< Default log format.
        std::string console_format = "[%Y-%m-%d %H:%M %S] [%l] %v"; ///< Console log format.
        bool enable_console = true; ///< Enable console logging (default: true).
        bool enable_file = false; ///< Enable file logging (default: false).
    } logging;

    /**
     * \brief Loads configuration from a JSON file.
     *
     * Reads configuration parameters from a JSON file and populates the Config struct.
     * If a parameter is missing in the file, the default value is retained.
     *
     * \param filename The path to the configuration file.
     * \retval Config A Config object populated with values from the file or defaults.
     * \throws std::runtime_error If the file cannot be opened or parsed.
     */
    static Config load_from_file(std::string_view filename);

    /**
     * \brief Converts a string representation of a log level to the corresponding spdlog level.
     *
     * This function maps string representations of log levels (e.g., "info", "debug", "error")
     * to the corresponding `spdlog::level::level_enum` values.
     *
     * \param level The string representation of the log level.
     * \retval spdlog::level::level_enum The corresponding log level enum value.
     */
    static spdlog::level::level_enum get_level(std::string_view level);
};

} // namespace bash_hero