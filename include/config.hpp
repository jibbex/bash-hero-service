/**
 * \file config.hpp
 * \brief Central configuration singleton for the Bash Hero Service.
 *
 * This header defines the Config class (Meyers Singleton) that stores all
 * tunable runtime parameters for:
 *  - Server (network / connection limits)
 *  - Containers (resource limits & lifecycle)
 *  - Authentication (secrets & timeouts)
 *  - Logging (verbosity, formats, sinks)
 *
 * The singleton pattern (Meyers variant) ensures a single instance is lazily
 * and thread-safely created (as per C++11 static local initialization).
 *
 * Thread-safety:
 *  - Construction of the singleton is thread-safe.
 *  - Concurrent reads of immutable data after initialization are safe.
 *  - Mutations (e.g., after load_from_file) are NOT synchronized; external
 *    locking is required if accessed concurrently while mutating.
 *
 * Usage example:
 * \code
 * #include "config.hpp"
 * using bash_hero::cfg::Config;
 *
 * int main() {
 *     // Load overrides (once at startup)
 *     if (auto cfg = Config::load_from_file("config.json")) {
 *         spdlog::info("Config loaded successfully");
 *     } else {
 *         spdlog::error("Failed to load config");
 *     }
 * }
 * \endcode
 */
#pragma once

#include <string>
#include <string_view>
#include <cstdint>
#include <expected>
#include <ranges>
#include <algorithm>
#include <cctype>

#include "spdlog/spdlog.h"
#include "nlohmann/json.hpp"

namespace bash_hero::cfg {

/**
 * \brief Normalizes a command condition string to a boolean value.
 *
 * This function checks if the provided expected string contains a value,
 * transforms it to lowercase, and returns true if it matches "true", "yes", or "1".
 * Otherwise, returns false.
 *
 * \param cmd An expected string containing the command condition.
 * \return true If the condition is "true", "yes", or "1", false otherwise.
 */
inline bool normalize_cmd_cond(const std::expected<std::string, std::nullptr_t>& cmd) {
    if (cmd.has_value()) {
        auto val = cmd.value();
        std::ranges::transform(val, val.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return val == "true" || val == "yes" || val == "1";
    }
    return false;
}

/**
 * \brief Overload for direct string input.
 *
 * \param cmd A string containing the command condition.
 * \return true If the condition is "true", "yes", or "1", false otherwise.
 */
inline bool normalize_cmd_cond(const std::string& cmd) {
    auto val = cmd;
    std::ranges::transform(val, val.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return val == "true" || val == "yes" || val == "1";
}

/**
 * \struct Server
 * \brief Configuration settings for the WebSocket server.
 *
 * This structure contains all the network and performance-related
 * configuration options for the WebSocket server component.
 */
struct Server {
    std::string host{"0.0.0.0"};      ///< Server bind address.
    std::uint16_t port{8899};         ///< Server listening port.
    std::uint32_t timeout_sec{300};   ///< WebSocket idle timeout in seconds.
    bool enable_compression{true};    ///< Enable WebSocket compression.
};

/**
 * \struct Authentication
 * \brief Configuration settings for client authentication and session management.
 *
 * This structure defines the authentication mechanisms and session
 * timeout policies for client connections.
 */
struct Authentication {
    std::uint32_t timeout_sec{1800};   ///< Session timeout in seconds (30 minutes).
    bool require_auth{false};          ///< Whether authentication is required.
    std::string auth_method{"none"};   ///< Authentication method (none, token, etc.).
    std::string api_key_hash;          ///< Precomputed hash of the API key for secure storage.
    std::string secret;                ///< Secret for signing JWT tokens (if used).
};

/**
 * \struct Containers
 * \brief Configuration settings for LXC container management.
 *
 * This structure contains all the parameters related to container
 * creation, resource limits, and lifecycle management.
 */
struct Containers {
    std::string distribution{"ubuntu"};   ///< Container base distribution.
    std::string release{"22.04"};         ///< Distribution release version.
    std::string arch{"amd64"};            ///< Container architecture.
    std::string memory_limit{"512M"};     ///< Memory limit per container.
    double cpu_limit{1.0};                ///< CPU limit per container (cores).
    std::uint32_t max_containers{50};     ///< Maximum number of concurrent containers.
    std::uint32_t timeout_sec{1800};      ///< Container session timeout in seconds.
    bool ephemeral{true};                 ///< Whether containers are ephemeral.
};

/**
 * \struct Logging
 * \brief Configuration settings for application logging.
 *
 * This structure defines the logging behavior including levels,
 * output destinations, and formatting options.
 */
struct Logging {
    spdlog::level::level_enum level{spdlog::level::info};              ///< Log level (trace, debug, info, warn, error, critical).
    std::string file_path{""};                                         ///< Log file path (empty for console only).
    bool console_output{true};                                         ///< Enable console logging.
    std::string pattern{"[%Y-%m-%d %H:%M:%S.%e] [%l] [thread %t] %v"}; ///< Log message pattern.
};

/**
 * \class Config
 * \brief Main configuration class providing centralized access to all settings.
 *
 * This class implements a singleton pattern to provide global access to
 * configuration settings throughout the application. It supports loading
 * configuration from JSON files and provides accessor methods for all
 * configuration sections.
 *
 * \details The configuration is loaded once at application startup and
 * remains immutable during runtime. This design ensures thread safety
 * and consistent behavior across all components.
 *
 * \par Usage Example:
 * \code{.cpp}
 * // Load configuration from file
 * auto config_result = Config::load_from_file("config.json");
 * if (config_result) {
 *     spdlog::info("Config loaded successfully");
 *     const auto& config = **config_result;
 *     uint16_t port = config.get_server().port;
 * } else {
 *     spdlog::error("Failed to load config");
 * }
 * \endcode
 */
class Config final {
    Server server_config_;        ///< Server configuration settings.
    Authentication auth_config_;  ///< Authentication configuration settings.
    Containers container_config_; ///< Container configuration settings.
    Logging logging_config_;      ///< Logging configuration settings.
    bool verbose_;                ///< Enable verbose logging mode.

    /**
     * \brief Private constructor for singleton pattern.
     */
    Config();

public:
    /// Delete copy and move constructors/assignment operators to enforce singleton pattern.
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;
    Config(Config&&) = delete;
    Config& operator=(Config&&) = delete;

    /**
     * \brief Provides access to the singleton configuration instance.
     *
     * \return Reference to the single Config instance.
     * \note This method assumes that load_from_file() has been called successfully.
     */
    static Config& instance();

    /**
     * \brief Loads configuration from a JSON file and initializes the singleton.
     *
     * This method reads and parses a JSON configuration file, validates the
     * settings, and initializes the singleton instance. It must be called
     * before accessing the configuration through instance().
     *
     * \param filename Path to the JSON configuration file.
     * \return std::expected containing a pointer to the Config instance on success, or std::nullopt on failure.
     */
    static std::expected<Config*, std::nullopt_t> load_from_file(const std::string& filename);

    /**
     * \brief Loads configuration from a JSON string and initializes the singleton.
     *
     * This method parses a JSON string containing configuration data and
     * initializes the singleton instance. Useful for testing or when
     * configuration is provided programmatically.
     *
     * \param json_content JSON string containing configuration data.
     * \return std::expected containing a pointer to the Config instance on success, or std::nullopt on failure.
     */
    static std::expected<Config*, std::nullopt_t> load_from_string(const std::string& json_content);

    /**
     * \brief Gets the server configuration settings.
     * \return Const reference to the Server configuration structure.
     */
    [[nodiscard]] const Server& get_server() const noexcept { return server_config_; }

    /**
     * \brief Gets the authentication configuration settings.
     * \return Const reference to the Authentication configuration structure.
     */
    [[nodiscard]] const Authentication& get_authentication() const noexcept { return auth_config_; }

    /**
     * \brief Gets the container configuration settings.
     * \return Const reference to the Containers configuration structure.
     */
    [[nodiscard]] const Containers& get_container() const noexcept { return container_config_; }

    /**
     * \brief Gets the logging configuration settings.
     * \return Const reference to the Logging configuration structure.
     */
    [[nodiscard]] const Logging& get_logging() const noexcept { return logging_config_; }

    /**
     * \brief Checks if verbose logging mode is enabled.
     * \return True if verbose mode is enabled, false otherwise.
     */
    [[nodiscard]] bool is_verbose() const noexcept { return verbose_; }

    /**
     * \brief Sets the verbose logging mode.
     * \param is_verbose True to enable verbose mode, false to disable.
     */
    void set_verbose(bool is_verbose) noexcept;

    /**
     * \brief Updates the server configuration settings.
     *
     * This method selectively updates the server configuration fields
     * (port, host, timeout, compression) if the new values differ from
     * their default values. Only fields that differ from defaults are set.
     *
     * \param new_server The new Server configuration to apply.
     */
    void set_server(const Server& new_server) noexcept {
        static const Server defaults{};
        if (defaults.port != new_server.port) {
            server_config_.port = new_server.port;
        }
        if (defaults.host != new_server.host) {
            server_config_.host = new_server.host;
        }
        if (defaults.timeout_sec != new_server.timeout_sec) {
            server_config_.timeout_sec = new_server.timeout_sec;
        }
        if (defaults.enable_compression != new_server.enable_compression) {
            server_config_.enable_compression = new_server.enable_compression;
        }
    }

private:
    spdlog::level::level_enum old_level_; ///< Previous log level before verbosity change.

    /**
     * \brief Validates the loaded configuration for consistency and correctness.
     *
     * This method performs validation checks on the configuration values
     * to ensure they are within acceptable ranges and logically consistent.
     *
     * \return std::expected<void, std::string> indicating success or validation error.
     */
    std::expected<void, std::string> validate() const;

    /**
     * \brief Converts a string representation of a log level to the corresponding spdlog level.
     *
     * This method maps string values like "trace", "debug", "info", etc. to their
     * corresponding spdlog::level::level_enum values.
     *
     * \param level The string representation of the log level.
     * \return spdlog::level::level_enum corresponding to the input string.
     */
    static spdlog::level::level_enum get_level(std::string_view level);

    /**
     * \brief Applies default values for any missing configuration options.
     *
     * This method ensures that all configuration fields have sensible
     * default values even if they are not specified in the input file.
     */
    void apply_defaults();

    /**
     * \brief Internal implementation for loading configuration from JSON.
     *
     * \param json The parsed JSON object containing configuration data.
     * \return True on success, false on failure.
     */
    bool load_from_json(const nlohmann::json& json);
};

} // namespace bash_hero::cfg