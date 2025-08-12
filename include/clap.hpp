/**
 * \file clap.hpp
 * \brief Command-line argument parsing utilities for the Bash Hero Service.
 *
 * This header defines a flexible command-line argument parsing system using
 * templated argument structures and a registry-based processor pattern.
 * It provides type-safe parsing of various argument types including integers,
 * strings, booleans, and flags.
 */
#pragma once

#include "config.hpp"

#include <functional>
#include <string>
#include <vector>
#include <iostream>
#include <expected>
#include <fmt/core.h>

#include "spdlog/spdlog.h"

namespace bash_hero {

/// Forward declarations
template<typename T> struct Arg;
template<typename T> static bool is_arg_equal(std::string_view arg, bash_hero::Arg<T> other);

/**
 * \brief Displays application usage information.
 *
 * Prints help text showing command line options and usage examples
 * to the standard output.
 *
 * \param program_name The name of the program executable.
 */
inline void print_usage(const char* program_name) {
    std::cout << "Bash Hero Service - Isolated shell access via WebSocket and LXC\n\n";
    std::cout << "Usage: " << program_name << " [OPTIONS]\n\n";
    std::cout << "Options:\n";
    std::cout << "  -c, --config FILE    Path to configuration file (default: config.json)\n";
    std::cout << "  -V, --verbose        Enable verbose logging output\n";
    std::cout << "  -h, --help           Show this help message\n";
    std::cout << "  -v, --version        Show version information\n\n";
    std::cout << "Examples:\n";
    std::cout << "  " << program_name << " --config /etc/bash-hero/config.json\n";
    std::cout << "  " << program_name << " --verbose\n\n";
    std::cout << "For more information, visit: https://git.michm.de/bbw-rki/bash-hero-service\n";
}

/**
 * \brief Displays application version information.
 */
inline void print_version() {
    std::cout << "Bash Hero Service version 1.0.0\n";
    std::cout << "Built with C++23, uWebSockets, and LXC\n";
    std::cout << "Copyright (c) 2025 Bash Hero Project\n";
}

/**
 * \brief Represents a generic command-line argument with a name and a value.
 *
 * This templated struct is designed to hold a command-line argument's name (e.g., "port", "verbose")
 * and its corresponding value, which can be of any specified type `T`. It provides utility
 * methods for formatting the argument as an option string and overloaded operators for comparison.
 *
 * \tparam T The type of the value associated with the argument.
 */
template<typename T>
struct Arg {
    std::string name;  ///< The name of the command-line argument (e.g., "help", "version").
    std::string alias; ///< The shortened alias of the name (e.g., "h", "v").
    T value;           ///< The value associated with the argument.

    /**
     * \brief Returns the argument name formatted as a command-line option.
     *
     * Prepends "--" to the argument's name to form a standard command-line option string.
     * For example, if `name` is "verbose", this method returns "--verbose".
     *
     * \return A string representing the command-line option.
     */
    [[nodiscard]] std::string get_name() const noexcept {
        return fmt::format("--{}", name);
    }

    /**
     * \brief Returns the argument alias formatted as a short command-line option.
     *
     * This method checks if the alias is empty. If not, it formats the alias
     * as a short command-line option by prepending a "-" character.
     *
     * \retval A string representing the short command-line option.
     * \retval Or an empty string if the alias is empty.
     */
    [[nodiscard]] std::string get_alias() const noexcept {
        if(alias.empty()) return {};
        return fmt::format("-{}", alias);;
    }

    /**
     * \brief Three-way comparison (spaceship operator) for Arg objects.
     *
     * Provides a concise way to compare two `Arg` objects. It compares the `value` members
     * first, then the `name` members if the values are equal. This enables all six
     * relational operators (`<`, `<=`, `>`, `>=`, `==`, `!=`).
     *
     * \param other The other `Arg` object to compare with.
     * \return A comparison result indicating the ordering relationship.
     */
    constexpr auto operator<=>(const Arg& other) const {
        if (auto cmp = value <=> other.value; cmp != 0) {
            return cmp;
        }
        return name <=> other.name;
    }

    /**
     * \brief Equality comparison operator for Arg objects.
     *
     * \param other The other `Arg` object to compare with.
     * \return True if both name and value are equal, false otherwise.
     */
    constexpr bool operator==(const Arg& other) const {
        return (value == other.value && name == other.name) || (alias == other.alias && value == other.value);
    }
};

/**
 * \brief Checks if a type is a void pointer.
 *
 * This helper template checks if the provided type `T` is a `void*`.
 * It is used to handle command-line arguments that do not require a value,
 * such as flags or help options.
 *
 * \tparam T The type to check.
 * \return True if `T` is a `void*`, false otherwise.
 */
template<typename T>
constexpr bool is_void_ptr_v = std::is_same_v<T, void*>;

/**
 * \brief Validates a port number.
 *
 * Ensures the port number is within a safe range, avoiding privileged ports
 * (1-1023) for security reasons.
 *
 * \param port The port number to validate.
 * \return True if the port is valid, false otherwise.
 */
constexpr bool validate_port(std::uint32_t port) noexcept {
    return port >= 1024 && port <= 65535;
}

/**
 * \brief Validates a hostname or IP address.
 *
 * Performs basic validation to ensure the host string is not empty
 * and within reasonable length limits.
 *
 * \param host The host string to validate.
 * \return True if the host is valid, false otherwise.
 */
inline bool validate_host(const std::string& host) noexcept {
    return !host.empty() && host.length() < 256;
}

/**
 * \brief Parses a command-line argument value from a string.
 *
 * This function attempts to convert a string representation of a value into the specified type `T`.
 * It supports parsing integers, strings, and boolean flags. For `void*`, it returns a null pointer.
 * If the type is unsupported, it triggers a static assertion.
 *
 * \tparam T The type to parse the value into.
 * \param str The string representation of the value to parse.
 * \return The parsed value of type `T`.
 * \throws std::invalid_argument If the string cannot be converted to the target type.
 */
template<typename T>
T parse_value(const char* str) {
    if constexpr (std::is_same_v<T, int> || std::is_same_v<T, std::uint16_t> || std::is_same_v<T, std::uint32_t>) {
        auto value = std::stoi(str);
        if constexpr (std::is_same_v<T, std::uint32_t>) {
            if (value < 0 || value > 65535) {
                throw std::invalid_argument(fmt::format("Port value {} out of range", value));
            }
            if (!validate_port(static_cast<std::uint32_t>(value))) {
                throw std::invalid_argument(fmt::format("Port {} is in privileged range (use 1024-65535)", value));
            }
        }
        return static_cast<T>(value);
    } else if constexpr (std::is_same_v<T, std::string>) {
        std::string result{str};
        if constexpr (std::is_same_v<T, std::string>) {
            // Assume this is a host if it's a string in this context
            if (!validate_host(result)) {
                throw std::invalid_argument(fmt::format("Invalid host: {}", result));
            }
        }
        return result;
    } else if constexpr (std::is_same_v<T, bool>) {
        return true;
    } else if constexpr (is_void_ptr_v<T>) {
        return nullptr;
    } else {
        static_assert(std::is_same_v<T, void>, "Unsupported argument type");
    }
    return T {}; // Fallback return for unsupported types
}

/**
 * \brief Checks if a type requires a value.
 *
 * This helper template determines whether a type `T` requires a value to be set.
 * It returns false for `bool` and `void*` types, which are typically used as flags
 * or options without associated values. For all other types, it returns true.
 *
 * \tparam T The type to check.
 * \return True if `T` requires a value, false otherwise.
 */
template<typename T>
constexpr bool requires_value() {
    return !std::is_same_v<T, bool> && !is_void_ptr_v<T>;
}

/**
 * \brief Processes a command-line argument and updates the corresponding `Arg` object.
 *
 * This function checks if the current command-line argument matches the option defined in the `Arg` object.
 * If it does, it attempts to parse the value from the next argument (if required) and updates the `Arg` object.
 * If the argument is a flag (like `--verbose`), it sets its value accordingly. If the argument is `--help`,
 * it prints the help text and exits.
 *
 * \tparam T The type of the value associated with the argument.
 * \param arg The `Arg` object to update.
 * \param current_arg The current command-line argument being processed.
 * \param argv The array of command-line arguments.
 * \param i The index of the current argument in `argv`.
 * \param argc The total number of command-line arguments.
 * \retval True if the argument was processed successfully.
 * \retval False otherwise.
 */
template<typename T>
bool process_arg(Arg<T>& arg, std::string_view current_arg, char* argv[], int& i, const int argc) {
    if (is_arg_equal(current_arg, arg)) {
        if constexpr (requires_value<T>()) {
            if (i + 1 < argc) {
                try {
                    arg.value = parse_value<T>(argv[++i]);
                    return true;
                } catch (const std::invalid_argument& e) {
                    spdlog::error("Invalid value for argument {}: {}", current_arg, e.what());
                    std::exit(1);
                }
            } else {
                spdlog::error("Missing value for argument: {}", current_arg);
                std::exit(1);
            }
        } else if constexpr (std::is_same_v<T, bool>) {
            arg.value = true;
            return true;
        } else if constexpr (is_void_ptr_v<T>) {
            return true;
        }
    }
    return false;
}

/**
 * \class ArgRegistry
 * \brief Manages and processes command-line arguments.
 *
 * The `ArgRegistry` class provides a mechanism to register different types of
 * command-line arguments and then process them from the `argv` array. It uses
 * a collection of polymorphic function objects (processors) to handle the
 * parsing and assignment of values to registered `Arg` objects.
 *
 * \details This class uses type erasure to handle different argument types
 * uniformly while maintaining type safety through templated registration.
 */
class ArgRegistry {
    /**
     * \brief A vector of lambda functions, each capable of processing a specific argument type.
     *
     * Each function in this vector takes the current argument string, the `argv` array,
     * a reference to the current argument index `i`, and the total argument count `argc`.
     * It returns `true` if the argument was successfully processed, `false` otherwise.
     */
    std::vector<std::function<bool(std::string_view, char*[], int&, int)>> processors;

public:
    /**
     * \brief Registers an `Arg` object with the registry for processing.
     *
     * This templated method creates a lambda function (a "processor") specifically
     * tailored to handle the given `Arg` object. This lambda captures the `Arg`
     * by reference, allowing it to modify the `Arg`'s `value` member when the
     * corresponding command-line argument is encountered.
     *
     * \tparam T The type of the value held by the `Arg` object.
     * \param arg A reference to the `Arg` object to be registered.
     */
    template<typename T>
    void register_arg(Arg<T> &arg) {
        processors.emplace_back([&arg](std::string_view current_arg, char* argv[], int& i, int argc) {
            return process_arg(arg, current_arg, argv, i, argc);
        });
    }

    /**
     * \brief Processes a single command-line argument using the registered processors.
     *
     * Iterates through all registered processors, attempting to find one that can
     * successfully handle the `current_arg`. This method is typically called within
     * a loop that traverses the `argv` array.
     *
     * \param arg The current command-line argument string to be processed.
     * \param argv The array of command-line argument strings.
     * \param i A reference to the current index in the `argv` array. This index
     * might be incremented by a processor if it consumes additional arguments
     * (e.g., an argument name followed by its value).
     * \param argc The total number of command-line arguments.
     * \return `true` if the argument was successfully processed by any registered
     * processor, `false` otherwise.
     */
    bool process(std::string_view arg, char* argv[], int& i, int argc);
};

/**
 * \struct ParsedOptions
 * \brief Represents the parsed command-line options for the Bash Hero Service.
 *
 * This struct contains the results of command-line argument parsing,
 * providing a clean interface without global state dependencies.
 */
struct ParsedOptions {
    static constexpr std::uint32_t DEFAULT_PORT = 8080u; ///< Default Port for the WebSocket server.
    
    std::uint32_t port{DEFAULT_PORT}; ///< Port for the WebSocket server (default: 8080).
    std::string host{"localhost"}; ///< Host for the WebSocket server (default: "localhost").
    bool verbose{false}; ///< Enable verbose logging (default: false).
    std::string config_file{"config/server_config.json"}; ///< Path to the configuration file.
    
    /**
     * \brief Checks if the current port value is the default port.
     * \return true if the port value is the default port, false otherwise.
     */
    [[nodiscard]] constexpr bool is_default_port() const noexcept {
        return port == DEFAULT_PORT;
    }
};

/**
 * \brief Parses command-line arguments and returns a ParsedOptions object.
 *
 * This function processes the command-line arguments passed to the program,
 * populating a `ParsedOptions` object with the specified values. It supports
 * options for port, host, verbose logging, configuration file path, and help.
 *
 * \param argc The number of command-line arguments.
 * \param argv The array of command-line argument strings.
 * \return A ParsedOptions object containing the parsed values.
 * \throws std::invalid_argument If invalid arguments are provided.
 */
ParsedOptions parse_args(int argc, char* argv[]);

/**
 * \brief Compares a given argument with another argument's name or alias.
 *
 * This function checks if the provided argument string matches either the name
 * or the alias of the specified `Arg` object.
 *
 * \tparam T The type of the argument value.
 * \param arg The argument string to compare.
 * \param other The `bash_hero::Arg` object to compare against.
 * \retval true If the argument matches the name or alias of the `other` argument.
 * \retval false Otherwise.
 */
template<typename T>
static bool is_arg_equal(std::string_view arg, bash_hero::Arg<T> other) {
    return arg == other.get_name() || arg == other.get_alias();
}

} // namespace bash_hero