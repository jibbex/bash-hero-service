#pragma once

#include <string>
#include <string_view>

namespace bash_hero {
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
    std::string name; ///< The name of the command-line argument (e.g., "help", "version").
    T value; ///< The value associated with the argument.

    /**
     * \brief Returns the argument name formatted as a command-line option.
     *
     * Prepends "--" to the argument's name to form a standard command-line option string.
     * For example, if `name` is "verbose", this method returns "--verbose".
     *
     * \return A string representing the command-line option.
     */
    [[nodiscard]] std::string get_opt() const {
        return "--" + name;
    }

    /**
     * \brief Three-way comparison (spaceship operator) for Arg objects.
     *
     * Provides a concise way to compare two `Arg` objects. It compares the `value` members
     * first, then the `name` members if the values are equal. This enables all six
     * relational operators (`<`, `<=`, `>`, `>=`, `==`, `!=`).
     *
     * \param other The other `Arg` object to compare with.
     * \return An boolean value indicating the result of the comparison.
     */
    constexpr bool operator<=>(const Arg& other) const {
        return value <=> other.value && name <=> other.name;
    }
};

/**
 * \struct Options
 * \brief Represents the command-line options for the Bash Hero Service.
 *
 * This struct aggregates various command-line arguments, each encapsulated within an `Arg` object.
 * It provides default values for all supported options, such as server port, host,
 * verbosity, configuration file path, and a help flag.
 */
struct Options {
    Arg<int> port = {"port", 8080}; ///< Port for the WebSocket server (default: 8080).
    Arg<std::string> host = {"host", "localhost"}; ///< Host for the WebSocket server (default: "localhost").
    Arg<bool> verbose = {"verbose", false}; ///< Enable verbose logging (default: false).
    Arg<std::string> config_file = {"config", "config/server_config.json"}; ///< Path to the configuration file (default: "config/server_config.json").
    Arg<void*> help = {"help", nullptr}; ///< Help option, no value needed (default: nullptr).
};

/**
 * \brief Parses command-line arguments and returns an `Options` object.
 *
 * This function processes the command-line arguments passed to the program,
 * populating an `Options` object with the specified values. It supports
 * options for port, host, verbose logging, configuration file path, and help.
 *
 * \param argc The number of command-line arguments.
 * \param argv The array of command-line argument strings.
 * \return An `Options` object containing the parsed command-line options.
 */
Options parse_args(int argc, char* argv[]);

}