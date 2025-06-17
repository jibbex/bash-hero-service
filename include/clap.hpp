#pragma once

#include "config.hpp"

#include <functional>
#include <string>
#include <vector>
#include <iostream>

#include "spdlog/spdlog.h"

namespace bash_hero {

/**
 * \brief Help text for the command-line interface of the Bash Hero Service.
 *
 * This constant string provides a brief overview of how to use the command-line
 * interface, including available options and their default values. It is displayed
 * when the user requests help or when invalid arguments are provided.
 */
constexpr std::string_view HELP_TEXT = R"(
Usage: bash-hero-service [OPTIONS]
Options:
  --port <port>                Port for the WebSocket server (default: 8080).
  --host <host>                Host for the WebSocket server (default: "localhost").
  --verbose                    Enable verbose logging (default: false).
  --config <file>              Path to the configuration file (default: "config/server_config.json").
  --help                       Show this help message and exit.
)";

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
 * \brief Parses a command-line argument value from a string.
 *
 * This function attempts to convert a string representation of a value into the specified type `T`.
 * It supports parsing integers, strings, and boolean flags. For `void*`, it returns a null pointer.
 * If the type is unsupported, it triggers a static assertion.
 *
 * \tparam T The type to parse the value into.
 * \param str The string representation of the value to parse.
 * \return The parsed value of type `T`.
 */
template<typename T>
T parse_value(const char* str) {
    if constexpr (std::is_same_v<T, int>) {
        return std::stoi(str);
    } else if constexpr (std::is_same_v<T, std::string>) {
        return std::string(str);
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
 * \return True if the argument was processed successfully, false otherwise.
 */
template<typename T>
bool process_arg(Arg<T>& arg, std::string_view current_arg, char* argv[], int& i, const int argc) {
    if (current_arg == arg.get_opt()) {
        if constexpr (requires_value<T>()) {
            if (i + 1 < argc) {
                arg.value = parse_value<T>(argv[++i]);
                return true;
            } else {
                spdlog::error("Missing value for argument: {}", current_arg);
                exit(1);
            }
        } else if constexpr (std::is_same_v<T, bool>) {
            arg.value = true;
            return true;
        } else if constexpr (is_void_ptr_v<T>) {
            if (arg.name == "help") {
                std::cout << HELP_TEXT << std::endl;
                exit(0);
            }
            return true;
        }
    }
    return false;
}

/**
 * \brief Attempts to process a command-line argument by recursively checking each `Arg` object.
 *
 * This function uses template recursion to iterate through a tuple of `Arg` objects and
 * attempts to process the current command-line argument. If the argument is successfully
 * processed by one of the `Arg` objects, it returns true; otherwise, it continues to the next.
 *
 * \tparam I The current index in the tuple (default is 0).
 * \tparam Args The types of the `Arg` objects in the tuple.
 * \param args_tuple The tuple containing all `Arg` objects.
 * \param current_arg The current command-line argument being processed.
 * \param argv The array of command-line arguments.
 * \param i The index of the current argument in `argv`.
 * \param argc The total number of command-line arguments.
 * \return True if any argument was processed successfully, false otherwise.
 */
template<std::size_t I = 0, typename... Args>
bool try_process_arg(std::tuple<Args&...> args_tuple, std::string_view current_arg,
                     char* argv[], int& i, int argc) {
    if constexpr (I < sizeof...(Args)) {
        if (auto& arg = std::get<I>(args_tuple); process_arg(arg, current_arg, argv, i, argc)) {
            return true;
        }
        return try_process_arg<I + 1>(args_tuple, current_arg, argv, i, argc);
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
 */
class ArgRegistry {
private:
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
 * \brief Parses command-line arguments and returns an `Config` object.
 *
 * This function processes the command-line arguments passed to the program,
 * populating a `Config` object with the specified values. It supports
 * options for port, host, verbose logging, configuration file path, and help.
 *
 * \param argc The number of command-line arguments.
 * \param argv The array of command-line argument strings.
 * \return An `Config` object populated with the parsed options.
 */
Config parse_args(int argc, char* argv[]);

} // namespace bash_hero
