#pragma once

#include <liburing.h>

namespace bash_hero {

constexpr static size_t BUFFER_SIZE { 1024 * 4 }; ///< Default buffer size for reading output from containers.
constexpr static size_t CLEANUP_INTERVAL_MS { 60000 }; ///< Interval for cleaning up inactive sessions in milliseconds.

/**
 * \struct PerSocketData
 * \brief Represents data associated with a WebSocket connection.
 *
 * This struct is used to store session-specific data for each WebSocket connection,
 * allowing for efficient management of multiple connections.
 */
 struct PerSocketData {
     int session_id = -1; ///< Unique identifier for the session associated with this WebSocket connection.
}

/**
 * \class LxcManager
 * \brief Manages LXC containers and their interactions using io_uring.
 *
 * The LxcManager class is responsible for managing LXC container sessions,
 * handling WebSocket connections, and processing asynchronous I/O operations
 * using the io_uring interface. It also provides cleanup mechanisms for inactive
 * sessions and ensures proper resource management.
 */
 class LxcManager {
 private:
     /**
      * \brief The io_uring instance used for asynchronous I/O operations.
      */
     struct io_uring ring;

     /**
      * \brief Thread responsible for processing io_uring events.
      */
     std::thread uring_thread;

     /**
      * \brief Atomic flag to signal the uring thread to stop.
      */
     std::atomic<bool> should_stop{false};

     /**
      * \brief Map of session IDs to their corresponding container sessions.
      */
     std::unordered_map<int, std::unique_ptr<ContainerSession>> sessions;

     /**
      * \brief Map of WebSocket connections to their associated session IDs.
      */
     std::unordered_map<uWS::WebSocket<false, true, PerSocketData>*, int> ws_to_session;

     /**
      * \brief Counter for generating unique session IDs.
      */
     int next_session_id = 1;

     /**
      * \brief Pool of user data objects for io_uring operations.
      */
     std::vector<std::unique_ptr<UringUserData>> user_data_pool;

     /**
      * \brief Mutex for synchronizing access to the user data pool.
      */
     std::mutex user_data_mutex;

     /**
      * \brief Prefix used for naming containers.
      */
     std::string container_prefix;

     /**
      * \brief Size of the io_uring instance.
      */
     static constexpr int RING_SIZE = { BUFFER_SIZE };

     /**
      * \brief Size of the buffer for reading output from containers.
      */
     static constexpr int BUFFER_SIZE { BUFFER_SIZE };

     /**
      * \brief Interval for cleaning up inactive sessions in milliseconds.
      */
     static constexpr int CLEANUP_INTERVAL_MS { 0xEA60 };

 public:
     /**
      * \brief Constructs an LxcManager instance.
      * \param container_prefix The prefix used for naming containers.
      *
      * Initializes the io_uring instance and starts the uring thread for
      * processing asynchronous I/O operations.
      * \throws std::runtime_error if io_uring initialization fails.
      */
     LxcManager(std::string_view container_prefix)
         : container_prefix(container_prefix) {
         // Initialize io_uring and start the uring thread
         if (io_uring_queue_init(RING_SIZE, &ring, 0) < 0) {
             throw std::runtime_error("Failed to initialize io_uring");
         }
         uring_thread = std::thread(&LxcManager::process_io_uring, this);
         spdlog::info("io_uring LXC Manager initialized");
     }

     /**
      * \brief Destroys the LxcManager instance.
      *
      * Signals the uring thread to stop, waits for it to join, and cleans up
      * the io_uring instance. Logs the shutdown process.
      */
     ~LxcManager() {
         should_stop.store(true);
         if (uring_thread.joinable()) {
             uring_thread.join();
         }
         io_uring_queue_exit(&ring);
         spdlog::info("io_uring LXC Manager shutdown");
     }
 };

}