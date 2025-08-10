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
 * using bash_hero::Config;
 *
 * int main() {
 *     // Load overrides (once at startup)
 *     Config::load_from_file("config.json");
 *
 *     // Access values
 *     auto& cfg = Config::instance();
 *     if (cfg.verbose)
 *         spdlog::info("Verbose mode enabled on port {}", cfg.server.port);
 * }
 * \endcode
 */

#pragma once

#include <string>
#include <string_view>

#include "spdlog/common.h"
#include "spdlog/spdlog.h"

namespace bash_hero::cfg {

constexpr const auto DEFAULT_LEVEL = spdlog::level::info;

/**
 * \struct Server
 * \brief WebSocket / API server parameters.
 *
 * Controls listening interface, connection policy, and timeouts.
 */
struct Server {
    /** \brief Network interface / hostname to bind (e.g., "0.0.0.0"). */
    std::string host = "localhost";
    /** \brief Listening TCP port. */
    std::uint16_t port = 8080u;
    /** \brief Maximum concurrently established client connections. */
    int max_connections = 100;
    /** \brief Seconds allowed to finish authentication after connect. */
    int auth_timeout_sec = 10;
    /** \brief Idle connection timeout (seconds of inactivity). */
    unsigned short timeout_sec = 30;
};

/**
 * \struct Containers
 * \brief LXC container orchestration & resource constraints.
 *
 * These values guide provisioning logic and lifecycle control.
 */
struct Containers {
    /** \brief Base template name used when creating new containers. */
    std::string base_template = "bash-hero-template";
    /** \brief Maximum number of simultaneously active containers. */
    int max_containers = 50;
    /** \brief CPU quota per container (logical core units). */
    double cpu_limit = 1.0;
    /** \brief Memory limit per container (human-readable; e.g., 512M). */
    std::string memory_limit = "512M";
    /** \brief Storage / rootfs quota per container (e.g., 2G). */
    std::string storage_limit = "2G";
    /** \brief Max container lifetime (seconds) before forced teardown. */
    int timeout_sec = 3600;
    /** \brief Linux distribution (e.g., alpine, debian). */
    std::string distribution = "alpine";
    /** \brief Distribution release channel / version. */
    std::string release = "edge";
    /** \brief Target CPU architecture identifier. */
    std::string arch = "amd64";
};

/**
 * \struct Authentication
 * \brief Secrets and authentication policies.
 */
struct Authentication {
    /** \brief Secret used for signing / validating tokens (e.g., JWT). */
    std::string secret = "default_secret";
    /** \brief Hashed API key value stored for constant-time comparison. */
    std::string api_key_hash = "default_api_key_hash";
    /** \brief Session inactivity timeout (seconds). */
    int timeout_sec = 1800;
};

/**
 * \struct Logging
 * \brief Logging verbosity, formatting and sinks.
 */
struct Logging {
    /** \brief Minimum severity level emitted. */
    spdlog::level::level_enum level = DEFAULT_LEVEL;
    /** \brief Path to log file (used only if enable_file is true). */
    std::string_view log_file = "bash-hero.log";
    /** \brief Pattern for file sink formatting (see spdlog pattern syntax). */
    std::string log_format = "[%Y-%m-%d %H:%M:%S] [%l] %v";
    /** \brief Pattern for console sink formatting. */
    std::string console_format = "[%Y-%m-%d %H:%M %S] [%l] %v";
    /** \brief Whether console logging (stdout/stderr) is enabled. */
    bool enable_console = true;
    /** \brief Whether file logging is enabled. */
    bool enable_file = false;
};

/**
 * \class Config
 * \brief Global (singleton) configuration for the Bash Hero Service.
 *
 * Provides structured configuration sections. Each nested struct is a
 * cohesive group of related parameters. Defaults are intentionally sane
 * for local development but should be overridden for production.
 *
 * Copy/move operations are deleted to preserve singleton semantics.
 */
class Config final {
public:
    // ---------------------------------------------------------------------
    // Singleton Access
    // ---------------------------------------------------------------------

    /**
     * \brief Obtain the singleton instance.
     *
     * First call constructs the instance with default values.
     *
     * \return Reference to the singleton Config.
     */
    static Config& instance() {
        static Config inst;
        return inst;
    }

    // ---------------------------------------------------------------------
    // Getter for read-only access
    // ---------------------------------------------------------------------

    /**
     * \brief Get the server configuration parameters.
     * \retval A constant reference to the `Server` struct instance.
     */
    [[nodiscard]] const Server& get_server() const noexcept;

    /**
     * \brief Get the container configuration parameters.
     * \retval A constant reference to the `Containers` struct instance.
     */
    [[nodiscard]] const Containers& get_container() const noexcept;

    /**
     * \brief Get the authentication configuration parameters.
     * \retval A constant reference to the `Authentication` struct instance.
     */
    [[nodiscard]] const Authentication& get_authentication() const noexcept;

    /**
     * \brief Get the logging configuration parameters.
     * \retval A constant reference to the `Logging` struct instance.
     */
    [[nodiscard]] const Logging& get_logging() const noexcept;

    /**
     * \brief Checks if verbose logging is enabled.
     *
     * \retval True if verbose logging is enabled.
     * \retval False if verbose logging is disabled.
     */
    [[nodiscard]] constexpr bool is_verbose() const noexcept {
        return verbose;
    };

    // ---------------------------------------------------------------------
    // Setter
    // ---------------------------------------------------------------------

    /**
     * \briefSets the verbosity level of the configuration.
     *
     * @param is_verbose If true, sets the logging level to debug; otherwise, keeps the current level.
     *                   Also updates the verbose flag in the configuration.
     */
    void set_verbosity(bool is_verbose) noexcept;

    /**
     * \brief Updates the server configuration with the provided values.
     *
     * \note Only updates fields that differ from the default server configuration.
     *
     * @param new_server A `Server` object containing the new server configuration.
     */
    void set_server(Server &&new_server);

    // ---------------------------------------------------------------------
    // Loading & Utilities
    // ---------------------------------------------------------------------

    /**
     * \brief Load (or override) configuration from a JSON file.
     *
     * Only keys present in the JSON override existing values; absent keys
     * preserve current state (allowing layered configuration if called more
     * than once).
     *
     * Expected JSON structure (illustrative):
     * \code
     * {
     *   "verbose": true,
     *   "server": {
     *     "host": "0.0.0.0",
     *     "port": 9090,
     *     "max_connections": 500
     *   },
     *   "containers": {
     *     "max_containers": 100,
     *     "cpu_limit": 2.0
     *   },
     *   "authentication": {
     *     "secret": "change_me",
     *     "timeout_sec": 1200
     *   },
     *   "logging": {
     *     "level": "debug",
     *     "enable_file": true,
     *     "log_file": "/var/log/bash-hero.log"
     *   }
     * }
     * \endcode
     *
     * \param filename Path to JSON configuration file.
     * \retval Config& Reference to the (modified) singleton.
     *
     * \throws std::runtime_error If the file cannot be opened or parsed.
     * \warning Not thread-safe versus concurrent writers; serialize calls externally.
     * \note Call early during application startup before worker threads spawn.
     */
    static Config& load_from_file(std::string_view filename);

    /**
     * \brief Translate a textual log level into a spdlog enumeration.
     *
     * Accepted case-insensitive strings:
     *   - trace
     *   - debug
     *   - info
     *   - warn / warning
     *   - err / error
     *   - critical
     *   - off
     *
     * Unrecognized inputs fall back to info.
     *
     * \param level Textual representation.
     * \retval spdlog::level::level_enum Matching log level constant.
     * \note Avoid using this in hot paths repeatedly; parse once and cache if needed.
     */
    static spdlog::level::level_enum get_level(std::string_view level);

    // ---------------------------------------------------------------------
    // Deleted special members (enforce singleton)
    // ---------------------------------------------------------------------

    /**
     * \brief Deleted copy constructor (singleton is non-copyable).
     */
    Config(const Config&) = delete;
    /**
     * \brief Deleted move constructor (singleton is non-movable).
     */
    Config(Config&&) = delete;
    /**
     * \brief Deleted copy assignment operator.
     */
    Config& operator=(const Config&) = delete;
    /**
     * \brief Deleted move assignment operator.
     */
    Config& operator=(Config&&) = delete;

private:

    // ----------------------------------------------------------------------
    // Private constructor (singleton)
    //  ---------------------------------------------------------------------

    /**
     * \brief Private default constructor (use instance()).
     */
    Config();

    /**
     * \brief Destructor (non-virtual because class is final).
     */
    ~Config() = default;

    // ---------------------------------------------------------------------
    // Section: Global flags
    // ---------------------------------------------------------------------

    /**
     * \brief Enable verbose (debug-oriented) behavior in subsystems that consult this flag.
     *
     * Does not directly change logger level (see logging.level) but can be used by
     * application logic to emit extra diagnostic information.
     */
    bool verbose = false;

    spdlog::level::level_enum _old_level;
    /**
     * \brief WebSocket / API server parameters.
     * \see struct Server
     */
    Server server;
    /**
     * \brief LXC container orchestration & resource constraints.
     * \see struct Containers
     */
    Containers  containers;
    /**
     * \brief Secrets and authentication policies.
     * \see struct Authentication
     */
    Authentication authentication;
    /**
     * \struct Logging
     * \brief Logging verbosity, formatting and sinks.
     */
    Logging  logging;
};

} // namespace bash_hero