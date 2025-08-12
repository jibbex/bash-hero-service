/**
 * \file server.cpp
 * \brief Implementation of the WebSocket server for the Bash Hero Service.
 *
 * This file implements the Server class methods that handle WebSocket connections,
 * message processing, and integration with the LXC container management system.
 * The server uses a multi-threaded architecture with uWebSockets for high-performance
 * WebSocket communication.
 */
#include "server.hpp"
#include "lxc_manager.hpp"
#include "config.hpp"

#include <string>
#include <sstream>

#include "spdlog/spdlog.h"

namespace {

/**
 * \brief Converts the current thread ID to a string for logging purposes.
 * \return String representation of the current thread ID.
 */
    auto get_str_thread_id() {
        std::stringstream stream;
        stream << std::this_thread::get_id();
        return stream.str();
    }

/**
 * \brief WebSocket status code for internal server errors.
 */
    constexpr auto WS_STATUS_ERR = 1011;

} // anonymous namespace

namespace bash_hero {

LxcManager* Server::lxc_manager = LxcManager::instance();

Server::Server(const cfg::Config& config) noexcept : config{config} {
    spdlog::info("Server initialized with configuration: port={}, timeout={}",
                 config.get_server().port, config.get_server().timeout_sec);
    spdlog::debug("LXC Manager initialized");
    spdlog::debug("Using {} threads for WebSocket server", std::thread::hardware_concurrency());
    spdlog::debug("Max payload length: {} bytes", MAX_PAYLOAD_LEN);
    spdlog::debug("Max backpressure: {} bytes", MAX_BACKPRESSURE);
    spdlog::debug("Server timeout: {} seconds", config.get_server().timeout_sec);
    spdlog::debug("Server host: {}", config.get_server().host);
    spdlog::debug("Server port: {}", config.get_server().port);
    spdlog::debug("Server verbose mode: {}", config.is_verbose() ? "enabled" : "disabled");
    spdlog::debug("Server logging level: {}", to_string_view(spdlog::get_level()).data());
}

Server::~Server() {
    spdlog::info("Server destructor called, shutting down LXC Manager...");
    lxc_manager->shutdown();
}

void Server::run() const noexcept {
    const auto num_threads = std::thread::hardware_concurrency();
    std::vector<std::jthread> threads;
    threads.reserve(num_threads);

    // Initialize the epoll thread with a temporary loop from the first worker thread
    std::promise<us_loop_t*> loop_promise;
    std::future<us_loop_t*> loop_future = loop_promise.get_future();

    for (size_t i = 0; i < num_threads; ++i) {
        threads.emplace_back([this, i, &loop_promise](std::stop_token stop_token) {
            uWS::App app;

            app.ws<PerSocketData>("/*", {
                    .compression = uWS::SHARED_COMPRESSOR,
                    .maxPayloadLength = MAX_PAYLOAD_LEN,
                    .idleTimeout = static_cast<std::uint16_t>(config.get_server().timeout_sec),
                    .maxBackpressure = MAX_BACKPRESSURE,
                    .sendPingsAutomatically = false,
                    .upgrade = nullptr,
                    .open = on_open,
                    .message = on_message,
                    .drain = on_drain,
                    .ping = on_ping,
                    .pong = on_pong,
                    .close = on_close
            }).listen(config.get_server().port, [this, i, &loop_promise](const auto* listen_socket) {
                if (listen_socket) {
                    spdlog::info("Thread {} Server listening on port {}",
                                 get_str_thread_id(), config.get_server().port);

                    // The first thread provides its loop to initialize the LXC manager
                    if (i == 0) {
                        us_loop_t* loop = us_socket_context_loop(0, (us_socket_context_t*)listen_socket);
                        loop_promise.set_value(loop);
                    }
                } else {
                    spdlog::error("Thread {} failed to listen on port {}",
                                  get_str_thread_id(), config.get_server().port);
                    if (i == 0) {
                        loop_promise.set_value(nullptr);
                    }
                }
            });

            // Create a timer for periodic LXC output processing
            us_timer_t* timer = us_create_timer(
                    us_socket_context_loop(0, static_cast<us_socket_context_t*>(app.getNativeHandle())),
                    0, 0);

            if (timer) {
                // Set up timer to fire every 10ms
                us_timer_set(timer, [](us_timer_t* timer) {
                    // Process output for all sessions
                    if (lxc_manager) {
                        std::shared_lock<std::shared_mutex> lock(lxc_manager->sessions_mutex);
                        for (const auto& [session_id, session] : lxc_manager->sessions) {
                            if (session && session->active && session->websocket && session->uws_loop_ptr) {
                                process_lxc_output(session->websocket, session->websocket->getUserData());
                            }
                        }
                    }
                }, 10, 10); // 10ms interval, 10ms delay
            }

            app.run();
        });
    }

    // Wait for the first thread to provide its loop, then initialize LXC manager
    if (us_loop_t* main_loop = loop_future.get(); main_loop) {
        if (auto result = lxc_manager->init_epoll_thread(main_loop); !result) {
            spdlog::error("Failed to initialize LXC Manager: {}", result.error());
            return;
        }
        spdlog::info("LXC Manager epoll thread initialized successfully");
    } else {
        spdlog::error("Failed to get main event loop for LXC Manager initialization");
        return;
    }

    // Wait for all threads to complete
    for (auto& thread : threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
}

void Server::process_lxc_output(WebSocket* ws, PerSocketData* data) {
    if (!ws || !data || !lxc_manager) {
        return;
    }

    // Find the session associated with this WebSocket
    SessionId session_id = 0;
    {
        std::shared_lock<std::shared_mutex> lock(lxc_manager->sessions_mutex);
        for (const auto& [id, session] : lxc_manager->sessions) {
            if (session && session->websocket == ws) {
                session_id = id;
                break;
            }
        }
    }

    if (session_id == 0) {
        return; // No session found for this WebSocket
    }

    // Retrieve and send any pending output
    std::string output_data;
    while (lxc_manager->get_session_output(session_id, output_data)) {
        data->message_queue.emplace(std::move(output_data), uWS::OpCode::TEXT);
        try_send(ws, data);
        output_data.clear();
    }

    // Check if the session is still active
    std::shared_lock<std::shared_mutex> lock(lxc_manager->sessions_mutex);
    if (auto it = lxc_manager->sessions.find(session_id);
            it != lxc_manager->sessions.end() && it->second && !it->second->active) {
        // Session has been marked inactive, close the WebSocket
        data->message_queue.emplace("Session terminated.", uWS::OpCode::TEXT);
        try_send(ws, data);
        ws->close();
    }
}

void Server::on_open(WebSocket* ws) {
    if (!ws) {
        spdlog::error("Received null WebSocket in on_open");
        return;
    }

    PerSocketData* data = ws->getUserData();
    if (!data) {
        spdlog::error("WebSocket getUserData() returned null in on_open");
        return;
    }

    data->message_received_count = 0;
    data->message_queue = {};
    data->id = Uuid();

    spdlog::debug("Client connected: {} (ID: {:#016x})",
                  ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id));
}

void Server::on_close(WebSocket* ws, int code, std::string_view message) {
    if (!ws) {
        spdlog::warn("Received null WebSocket in on_close");
        return;
    }

    PerSocketData* data = ws->getUserData();
    if (data) {
        spdlog::debug("Client disconnected: {} (ID: {:#016x}) with code {} and message: {}",
                      ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id), code, message);
    } else {
        spdlog::debug("Client disconnected: {} with code {} and message: {} (no per-socket data)",
                      ws->getRemoteAddressAsText(), code, message);
    }

    // Clean up any associated LXC session
    if (lxc_manager) {
        lxc_manager->destroy_session(ws);
    }
}

void Server::on_ping(WebSocket* ws, std::string_view message) {
    if (!ws) {
        return;
    }

    PerSocketData* data = ws->getUserData();
    if (!data) {
        return;
    }

    data->message_received_count++;
    spdlog::debug("Received ping from client {} (ID: {:#016x}): {}",
                  ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id), message);

    data->message_queue.emplace(std::string(message), uWS::OpCode::PONG);
    try_send(ws, data);
}

void Server::on_pong(WebSocket* ws, std::string_view message) {
    if (!ws) {
        return;
    }

    PerSocketData* data = ws->getUserData();
    if (!data) {
        return;
    }

    data->message_received_count++;
    spdlog::debug("Received pong from client {} (ID: {:#016x}): {}",
                  ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id), message);
}

void Server::on_message(WebSocket* ws, const std::string_view message, const uWS::OpCode op_code) {
    if (!ws) {
        spdlog::error("Received null WebSocket in on_message");
        return;
    }

    PerSocketData* data = ws->getUserData();
    if (!data) {
        spdlog::error("WebSocket getUserData() returned null in on_message");
        ws->close();
        return;
    }

    data->message_received_count++;
    spdlog::debug("Received message from client {} (ID: {:#016x}): {}",
                  ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id), message);

    if (!lxc_manager) {
        spdlog::error("LXC Manager is not initialized");
        ws->end(WS_STATUS_ERR, "Internal server error");
        return;
    }

    switch (get_cmd(message)) {
        case Cmd::INIT: {
            // Get the current uWS loop for this thread
            us_loop_t* current_loop = us_socket_context_loop(0,
                                                             static_cast<us_socket_context_t*>(ws->getNativeHandle()));

            if (auto result = lxc_manager->create_session(ws, data->id,
                                                          cfg::Config::instance().get_container(),
                                                          current_loop); result.has_value()) {
                SessionId new_session_id = result.value();
                data->message_queue.emplace(
                        fmt::format("Session {:#016x} created successfully", new_session_id),
                        uWS::OpCode::TEXT
                );
                try_send(ws, data);
                spdlog::info("Session {:#016x} created for client {} (ID: {:#016x})",
                             new_session_id, ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id));
            } else {
                spdlog::error("Failed to create session for client {} (ID: {:#016x}): {}",
                              ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id), result.error());
                ws->end(WS_STATUS_ERR, fmt::format("Failed to create session: {}", result.error()));
            }
            break;
        }

        case Cmd::CLOSE: {
            lxc_manager->destroy_session(ws);
            spdlog::info("Session closed for client {} (ID: {:#016x})",
                         ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id));
            ws->close();
            break;
        }

        case Cmd::MSG: {
            auto payload = get_msg_content(message);
            if (auto result = lxc_manager->write_to_session(ws, std::string(payload)); !result) {
                spdlog::error("Failed to write to session for client {} (ID: {:#016x}): {}",
                              ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id), result.error());
                data->message_queue.emplace(
                        fmt::format("Error: {}", result.error()),
                        uWS::OpCode::TEXT
                );
                try_send(ws, data);
            }
            break;
        }

        case Cmd::ERROR:
        default: {
            auto payload = get_msg_content(message);
            spdlog::warn("Unknown command received from client {} (ID: {:#016x}): {}",
                         ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id), message);
            data->message_queue.emplace(
                    fmt::format("Error: Unknown command in message: {}", payload),
                    uWS::OpCode::TEXT
            );
            try_send(ws, data);
            break;
        }
    }
}

void Server::on_drain(WebSocket* ws) {
    if (!ws) {
        return;
    }

    PerSocketData* data = ws->getUserData();
    if (!data) {
        return;
    }

    spdlog::debug("Drain event for client {} (ID: {:#016x})",
                  ws->getRemoteAddressAsText(), static_cast<SessionId>(data->id));
    try_send(ws, data);
}

void Server::try_send(WebSocket* ws, PerSocketData* data) {
    if (!ws || !data) {
        return;
    }

    if (ws->getBufferedAmount() < MAX_BACKPRESSURE) {
        while (!data->message_queue.empty() && ws->getBufferedAmount() < MAX_BACKPRESSURE) {
            const auto& [message, opCode] = data->message_queue.front();
            if (auto send_result = ws->send(message, opCode); send_result == uWS::WebSocket<false, true, PerSocketData>::SendStatus::SUCCESS) {
                data->message_queue.pop();
            } else if (send_result == uWS::WebSocket<false, true, PerSocketData>::SendStatus::BACKPRESSURE) {
                spdlog::debug("Thread {} backpressure encountered, stopping send attempts",
                              get_str_thread_id());
                break;
            } else {
                spdlog::warn("Thread {} failed to send message: {} (SendStatus: {})",
                             get_str_thread_id(), message, static_cast<int>(send_result));
                data->message_queue.pop(); // Remove failed message
                break;
            }
        }
    } else {
        spdlog::debug("Thread {} backpressure limit reached, not sending messages",
                      get_str_thread_id());
    }
}

Server::Cmd Server::get_cmd(const std::string_view& message) noexcept {
    if (message.size() < CMD_PREFIX_LEN) {
        return Cmd::ERROR;
    }

    uint16_t cmd_value = 0;
    auto result = std::from_chars(
            message.data(), message.data() + CMD_PREFIX_LEN, cmd_value);

    if (result.ec != std::errc{}) {
        return Cmd::ERROR;
    }

    switch (auto cmd = static_cast<Cmd>(cmd_value)) {
        case Cmd::MSG:
        case Cmd::INIT:
        case Cmd::CLOSE:
            return cmd;
        default:
            return Cmd::ERROR;
    }
}

std::string_view Server::get_msg_content(const std::string_view& message) noexcept {
    if (message.size() <= CMD_PREFIX_LEN) {
        return {};
    }
    return message.substr(CMD_PREFIX_LEN);
}

} // namespace bash_hero