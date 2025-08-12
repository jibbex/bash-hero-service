/**
* \file main.cpp
 * \brief Entry point for the Bash Hero Service application.
 *
 * This file contains the main function and application initialization logic
 * for the Bash Hero Service. It handles configuration loading, logging setup,
 * signal handling, and server startup.
 *
 * The application provides isolated shell access through LXC containers via
 * WebSocket connections, enabling secure remote terminal access in web browsers.
 */
#include "server.hpp"
#include "config.hpp"
#include "clap.hpp"
#include "lxc_manager.hpp"

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <server_manager.hpp>

#include "spdlog/sinks/basic_file_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"
#include "spdlog/spdlog.h"

namespace {

/// Global server manager for signal handling
bash_hero::ServerManager g_server_manager;

/**
 * \brief Signal handler for graceful application shutdown.
 *
 * This function handles SIGINT, SIGTERM, and other termination signals
 * by initiating a graceful shutdown of the server and LXC manager.
 *
 * \param signal The signal number received.
 */
void signal_handler(int signal) {
    // Use async-signal-safe functions only
    static constexpr char msg[] = "Received termination signal, initiating graceful shutdown...\n";
    write(STDERR_FILENO, msg, sizeof(msg) - 1);

    g_server_manager.request_shutdown();
}

/**
 * \brief Sets up signal handlers for graceful shutdown.
 *
 * Registers signal handlers for common termination signals to ensure
 * proper cleanup of resources when the application is terminated.
 */
void setup_signal_handlers() {
    std::signal(SIGINT, signal_handler);   ///< Ctrl+C
    std::signal(SIGTERM, signal_handler);  ///< Termination request
    std::signal(SIGQUIT, signal_handler);  ///< Quit signal

    // Ignore SIGPIPE to prevent crashes on broken connections
    std::signal(SIGPIPE, SIG_IGN);
}

/**
 * \brief Configures the logging system based on configuration settings.
 *
 * Sets up spdlog with the appropriate sinks (console and/or file),
 * log levels, and formatting patterns as specified in the configuration.
 *
 * \param logging_config The logging configuration settings.
 */
void setup_logging(const bash_hero::cfg::Logging& logging_config) {
    std::vector<spdlog::sink_ptr> sinks;

    // Add console sink if enabled
    if (logging_config.console_output) {
        const auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
        console_sink->set_pattern(logging_config.pattern);
        sinks.push_back(console_sink);
    }

    // Add file sink if path is specified
    if (!logging_config.file_path.empty()) {
        try {
            auto file_sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
                logging_config.file_path, true);
            file_sink->set_pattern(logging_config.pattern);
            sinks.push_back(file_sink);
        } catch (const spdlog::spdlog_ex& ex) {
            std::cerr << "Failed to create file sink for logging: " << ex.what() << std::endl;
        }
    }

    // Create logger with configured sinks
    if (!sinks.empty()) {
        const auto logger = std::make_shared<spdlog::logger>("bash_hero", sinks.begin(), sinks.end());
        set_default_logger(logger);
    }

    // Set log level directly from config
    spdlog::set_level(logging_config.level);
}


}

int main(const int argc, char* argv[]) {
    // Parse command-line arguments
    bash_hero::ParsedOptions options;
    try {
        options = bash_hero::parse_args(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "Error parsing arguments: " << e.what() << std::endl;
        bash_hero::print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    // Load configuration
    auto config_result = bash_hero::cfg::Config::load_from_file(options.config_file);
    if (!config_result) {
        std::cerr << "Failed to load configuration from: " << options.config_file << std::endl;
        return EXIT_FAILURE;
    }

    auto* config = *config_result;

    // Apply command-line overrides
    if (options.verbose) {
        config->set_verbose(true);
    }

    // Apply server overrides if different from defaults
    if (!options.is_default_port() || options.host != "localhost") {
        bash_hero::cfg::Server server_override;
        server_override.port = options.port;
        server_override.host = options.host;
        config->set_server(server_override);
    }

    // Setup logging with the final configuration
    setup_logging(config->get_logging());

    spdlog::info("Bash Hero Service starting up...");
    spdlog::debug("Configuration loaded from: {}", options.config_file);
    spdlog::debug("Server will bind to {}:{}", config->get_server().host, config->get_server().port);

    // Setup signal handlers for graceful shutdown
    setup_signal_handlers();

    try {
        // Initialize server
        auto server = std::make_unique<bash_hero::Server>(*config);
        g_server_manager.set_server(std::move(server));

        spdlog::info("Server initialized successfully");
        spdlog::info("Starting WebSocket server on {}:{}",
                    config->get_server().host, config->get_server().port);

        // Run server with shutdown monitoring
        std::thread server_thread([&]() {
            g_server_manager.run();
        });

        // Monitor for shutdown requests
        while (!g_server_manager.should_shutdown()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        // Initiate graceful shutdown
        g_server_manager.shutdown();

        // Wait for server thread to finish
        if (server_thread.joinable()) {
            server_thread.join();
        }

    } catch (const std::exception& e) {
        spdlog::critical("Fatal error during server execution: {}", e.what());
        return EXIT_FAILURE;
    } catch (...) {
        spdlog::critical("An unknown error occurred during server execution");
        return EXIT_FAILURE;
    }

    spdlog::info("Bash Hero Service terminated successfully");
    return EXIT_SUCCESS;
}
