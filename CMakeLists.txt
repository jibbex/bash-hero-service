cmake_minimum_required(VERSION 3.20)
project(bash_hero_service VERSION 1.0.0 LANGUAGES C CXX)

# Create directories for build
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/logs)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/config)

# Copy configuration files
configure_file(config/server_config.json.in config/server_config.json @ONLY)
configure_file(config/lxc_template.conf.in config/lxc_template.conf @ONLY)
configure_file(scripts/install.sh.in scripts/install.sh @ONLY)

# C++ Standard
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# C Standard
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Compiler-specific optimizations
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG -march=native -flto")
    set(CMAKE_CXX_FLAGS_DEBUG "-O0 -g")
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID STREQUAL "Clang")
    set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG -march=native -flto")
    set(CMAKE_C_FLAGS_DEBUG "-O0 -g")
endif()

# Find system packages
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)

# Find LXC library
pkg_check_modules(LXC REQUIRED lxc)
if(NOT LXC_FOUND)
    message(FATAL_ERROR "LXC library not found. Please install liblxc-dev")
endif()

pkg_check_modules(LIBURING REQUIRED liburing)
if(NOT LIBURING_FOUND)
    message(FATAL_ERROR "io_uring library not found. Please install liburing-dev")
endif()

# Find Argon2 library for password hashing
pkg_check_modules(ARGON2 libargon2)
if(NOT ARGON2_FOUND)
    find_library(ARGON2_LIBRARY NAMES argon2
        HINTS /usr/lib /usr/local/lib
    )
    find_path(ARGON2_INCLUDE_DIR argon2.h
        HINTS /usr/include /usr/local/include
    )
endif()

# Set parallel jobs
include(ProcessorCount)
ProcessorCount(N)
if(NOT N EQUAL 0)
    set(CMAKE_BUILD_PARALLEL_LEVEL ${N})
endif()

# Include FetchContent for downloading dependencies
include(FetchContent)

# Fetch nlohmann/json
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW ON
)

# Fetch jwt-cpp (we'll always fetch it to avoid complexity)
FetchContent_Declare(
    jwt_cpp
    GIT_REPOSITORY https://github.com/Thalhammer/jwt-cpp.git
    GIT_TAG v0.7.0
    GIT_SHALLOW ON
)

# Fetch spdlog for logging
FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.12.0
    GIT_SHALLOW ON
)

# Fetch fmt library (dependency of spdlog)
FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG 10.1.1
    GIT_SHALLOW ON
)

# Fetch uSockets
FetchContent_Declare(
    usockets
    GIT_REPOSITORY https://github.com/uNetworking/uSockets.git
    GIT_TAG v0.8.8
    GIT_SHALLOW ON
)

# Fetch uWebSockets
FetchContent_Declare(
    uwebsockets
    GIT_REPOSITORY https://github.com/uNetworking/uWebSockets.git
    GIT_TAG v20.74.0
    GIT_SHALLOW ON
)

# Fetch libpty for PTY handling
FetchContent_Declare(
    libpty
    GIT_REPOSITORY https://github.com/michaelforney/libpty.git
    GIT_TAG master
    GIT_SHALLOW ON
)

FetchContent_Declare(
    uuid_v4
    GIT_REPOSITORY https://github.com/crashoz/uuid_v4.git
    GIT_TAG v1.0.0
    GIT_SHALLOW ON
)

# Fetch Argon2 if not found system-wide
if(NOT ARGON2_FOUND AND NOT ARGON2_LIBRARY)
    FetchContent_Declare(
        argon2
        GIT_REPOSITORY https://github.com/P-H-C/phc-winner-argon2.git
        GIT_TAG 20190702
        GIT_SHALLOW ON
    )
endif()

# Make all dependencies available BEFORE using them
FetchContent_MakeAvailable(nlohmann_json)
FetchContent_MakeAvailable(spdlog)
FetchContent_MakeAvailable(fmt)
FetchContent_MakeAvailable(usockets)
FetchContent_MakeAvailable(uwebsockets)
#FetchContent_MakeAvailable(libpty)
FetchContent_MakeAvailable(jwt_cpp)
FetchContent_MakeAvailable(uuid_v4)

# Handle Argon2
if(NOT ARGON2_FOUND AND NOT ARGON2_LIBRARY)
    FetchContent_MakeAvailable(argon2)
    set(ARGON2_LIBRARIES argon2)
    set(ARGON2_INCLUDE_DIRS ${argon2_SOURCE_DIR}/include)
endif()

# Set JWT include directory after fetching
set(JWT_INCLUDE_DIR ${jwt_cpp_SOURCE_DIR}/include)

# Build uSockets as a static library
file(GLOB USOCKETS_SOURCES
    ${usockets_SOURCE_DIR}/src/*.c
    ${usockets_SOURCE_DIR}/src/eventing/*.c
    ${usockets_SOURCE_DIR}/src/crypto/*.c
)

add_library(usockets_static STATIC ${USOCKETS_SOURCES})

# Explicitly set the language for uSockets
set_target_properties(usockets_static PROPERTIES
    LINKER_LANGUAGE C
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
)

target_include_directories(usockets_static PUBLIC
    ${usockets_SOURCE_DIR}/src
)

target_compile_definitions(usockets_static PRIVATE
    LIBUS_USE_OPENSSL
    LIBUS_USE_ZLIB
)

target_link_libraries(usockets_static PRIVATE
    OpenSSL::SSL
    OpenSSL::Crypto
    ZLIB::ZLIB
)

# Build libpty as a static library
#file(GLOB LIBPTY_SOURCES ${libpty_SOURCE_DIR}/*.c)
#add_library(libpty_static STATIC ${LIBPTY_SOURCES})

#set_target_properties(libpty_static PROPERTIES
#    LINKER_LANGUAGE C
#    C_STANDARD 11
#    C_STANDARD_REQUIRED ON
#)

#target_include_directories(libpty_static PUBLIC
#    ${libpty_SOURCE_DIR}
#)

# Main executable
add_executable(${PROJECT_NAME}
    ${CMAKE_SOURCE_DIR}/src/main.cpp
    ${CMAKE_SOURCE_DIR}/src/config.cpp
    ${CMAKE_SOURCE_DIR}/src/clap.cpp
    ${CMAKE_SOURCE_DIR}/src/server.cpp
    ${CMAKE_SOURCE_DIR}/src/lxc_manager.cpp
    ${CMAKE_SOURCE_DIR}/src/server_manager.cpp
    #    src/websocket_server.cpp
    #    src/session_manager.cpp
    #    src/container_manager.cpp
    #    src/authentication_service.cpp
    #    src/process_manager.cpp
)

# Target properties
set_target_properties(${PROJECT_NAME} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    ${uwebsockets_SOURCE_DIR}/src
    ${usockets_SOURCE_DIR}/src
    ${JWT_INCLUDE_DIR}
    ${LXC_INCLUDE_DIRS}
    ${ARGON2_INCLUDE_DIRS}
    ${libpty_SOURCE_DIR}
    ${uuid_v4_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
)

# Compile definitions
target_compile_definitions(${PROJECT_NAME} PRIVATE
    _GNU_SOURCE=1
    _DEFAULT_SOURCE=1
    _POSIX_C_SOURCE=200809L
    _XOPEN_SOURCE=700
    $<$<CONFIG:Release>:NDEBUG>
    $<$<CONFIG:Debug>:DEBUG>
    _FORTIFY_SOURCE=2
    SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_INFO
)

# Compiler flags
target_compile_options(${PROJECT_NAME} PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Wno-unused-parameter
    -Wno-deprecated-declarations
    ${LXC_CFLAGS_OTHER}
    $<$<CONFIG:Release>:-fstack-protector-strong>
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
    $<$<CONFIG:Debug>:-fno-omit-frame-pointer>
)

# Link options
target_link_options(${PROJECT_NAME} PRIVATE
    $<$<CONFIG:Release>:-Wl,-z,relro>
    $<$<CONFIG:Release>:-Wl,-z,now>
    $<$<CONFIG:Release>:-s>
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
)

# Link libraries
target_link_libraries(${PROJECT_NAME} PRIVATE
    usockets_static
#    libpty_static
    nlohmann_json::nlohmann_json
    spdlog::spdlog
    fmt::fmt
    OpenSSL::SSL
    OpenSSL::Crypto
    ZLIB::ZLIB
    Threads::Threads
    ${LXC_LIBRARIES}
    ${LIBURING_LIBRARIES}
    ${ARGON2_LIBRARIES}
    ${uuid_v4_LIBRARIES}
    dl
    util  # for pty functions
    rt    # for real-time extensions
)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${LIBURING_INCLUDE_DIRS}
    /usr/include/lib
)

# Installation
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin
)

install(FILES ${CMAKE_BINARY_DIR}/config/server_config.json
    ${CMAKE_BINARY_DIR}/config/lxc_template.conf
    DESTINATION etc/${PROJECT_NAME}
)

# Install installation script
install(FILES ${CMAKE_BINARY_DIR}/scripts/install.sh
    DESTINATION share/${PROJECT_NAME}/scripts
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
)

# Create systemd service file
configure_file(systemd/${PROJECT_NAME}.service.in
    systemd/${PROJECT_NAME}.service @ONLY)

install(FILES ${CMAKE_BINARY_DIR}/systemd/${PROJECT_NAME}.service
    DESTINATION lib/systemd/system
)

# Print build information
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C++ compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "C compiler: ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}")
message(STATUS "LXC found: ${LXC_FOUND}")
message(STATUS "LXC version: ${LXC_VERSION}")
message(STATUS "JWT include dir: ${JWT_INCLUDE_DIR}")
message(STATUS "Argon2 found: ${ARGON2_FOUND}")
if(ARGON2_FOUND)
    message(STATUS "Argon2 version: ${ARGON2_VERSION}")
elseif(ARGON2_LIBRARY)
    message(STATUS "Argon2 library: ${ARGON2_LIBRARY}")
else()
    message(STATUS "Argon2: Building from source")
endif()

# Optional: Create a package
set(CPACK_PACKAGE_NAME "bash-hero-service")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "WebSocket Bash Execution System")
set(CPACK_DEBIAN_PACKAGE_DEPENDS "liblxc1, libssl3, zlib1g, libargon2-1")
include(CPack)