# WebSocket Bash Execution System Specification

## 1. Overview

This specification describes a WebSocket-based system that provides isolated Bash shell access through containerized environments. Each WebSocket connection spawns a dedicated LXC container with a Bash instance, ensuring complete isolation between sessions.

## 2. System Architecture

### 2.1 Core Components

- **WebSocket Server**: C++23 application using uWebSocket library
- **Container Manager**: LXC container lifecycle management
- **Authentication Service**: User credential validation
- **Session Manager**: Connection and container mapping
- **Process Manager**: Bash process handling within containers

### 2.2 Technology Stack

- **Language**: C++23
- **WebSocket Library**: uWebSocket
- **Containerization**: LXC (Linux Containers)
- **Host Platform**: Proxmox VE
- **Build System**: CMake with C++23 support
- **Dependencies**:
    - liblxc-dev
    - libssl-dev (for authentication)
    - nlohmann/json (JSON handling)

## 3. System Requirements

### 3.1 Hardware Requirements

- **CPU**: Multi-core processor (minimum 4 cores recommended)
- **RAM**: Minimum 8GB (2GB base + 512MB per concurrent container)
- **Storage**: SSD recommended, minimum 50GB available space
- **Network**: Gigabit Ethernet

### 3.2 Software Requirements

- **Proxmox VE**: Version 8.0+
- **LXC**: Version 5.0+
- **Compiler**: GCC 13+ or Clang 16+ with C++23 support
- **Base Container Image**: Ubuntu 22.04 LTS or Alpine Linux

## 4. Authentication System

### 4.1 Authentication Methods

- **JWT Token Authentication**: Primary method using Bearer tokens
- **API Key Authentication**: Secondary method for service accounts
- **Session-based Authentication**: Optional cookie-based authentication

### 4.2 Authentication Flow

1. Client establishes WebSocket connection
2. Server requests authentication credentials
3. Client sends authentication message with credentials
4. Server validates credentials against authentication backend
5. Upon success, container is provisioned and Bash session starts
6. Upon failure, connection is terminated with error code

### 4.3 Authentication Message Format

```json
{
  "type": "auth",
  "method": "jwt|apikey|session",
  "credentials": {
    "token": "jwt_token_here",
    "apikey": "api_key_here",
    "sessionId": "session_id_here"
  }
}
```

## 5. Container Management

### 5.1 LXC Container Specification

- **Base Template**: Ubuntu 22.04 minimal or Alpine Linux
- **CPU Limit**: 1 vCPU per container (configurable)
- **Memory Limit**: 512MB RAM per container (configurable)
- **Storage**: 2GB ephemeral storage per container
- **Network**: Bridge networking with isolated namespace
- **Security**: Unprivileged containers with AppArmor profiles

### 5.2 Container Lifecycle

1. **Creation**: Generate unique container name, clone from template
2. **Configuration**: Apply resource limits and security policies
3. **Startup**: Start container and wait for ready state
4. **Bash Spawn**: Execute Bash shell within container
5. **Monitoring**: Monitor container health and resource usage
6. **Cleanup**: Stop and destroy container on session end

### 5.3 Security Isolation

- **User Namespace**: Each container runs in isolated user namespace
- **Network Namespace**: Isolated network stack per container
- **Filesystem Isolation**: Read-only base image with writable overlay
- **Resource Limits**: CPU, memory, and I/O throttling
- **Capability Dropping**: Remove unnecessary Linux capabilities

## 6. WebSocket Protocol

### 6.1 Connection Flow

1. Client initiates WebSocket handshake
2. Server accepts connection and assigns session ID
3. Authentication phase (see section 4.2)
4. Container provisioning and Bash initialization
5. Bidirectional communication established
6. Session cleanup on disconnect

### 6.2 Message Types

#### 6.2.1 Control Messages

```json
{
  "type": "control",
  "command": "resize|signal|status",
  "data": {
    "cols": 80,
    "rows": 24,
    "signal": "SIGINT"
  }
}
```

#### 6.2.2 Data Messages

```json
{
  "type": "data",
  "payload": "command_input_or_output",
  "encoding": "utf8|base64"
}
```

#### 6.2.3 Status Messages

```json
{
  "type": "status",
  "state": "initializing|ready|error|terminated",
  "message": "Human readable status message",
  "containerId": "unique_container_identifier"
}
```

### 6.3 Error Handling

- **Authentication Errors**: 4001 - Invalid credentials
- **Resource Errors**: 4002 - Insufficient resources
- **Container Errors**: 4003 - Container creation failed
- **Internal Errors**: 4004 - Server internal error

## 7. Implementation Architecture

### 7.1 Class Structure

```cpp
class WebSocketServer {
public:
    void start(int port);
    void stop();
private:
    void handleConnection(uWS::WebSocket<uWS::SERVER>* ws);
    void handleMessage(uWS::WebSocket<uWS::SERVER>* ws, std::string_view message);
    void handleDisconnection(uWS::WebSocket<uWS::SERVER>* ws);
};

class SessionManager {
public:
    std::string createSession(const std::string& userId);
    void destroySession(const std::string& sessionId);
    Session* getSession(const std::string& sessionId);
private:
    std::unordered_map<std::string, std::unique_ptr<Session>> sessions_;
    std::mutex sessionsMutex_;
};

class ContainerManager {
public:
    std::string createContainer(const std::string& sessionId);
    void destroyContainer(const std::string& containerId);
    bool startBashProcess(const std::string& containerId);
private:
    std::string generateContainerName();
    bool applySecurityProfile(const std::string& containerId);
};

class AuthenticationService {
public:
    bool validateJWT(const std::string& token);
    bool validateAPIKey(const std::string& apiKey);
    std::string getUserId(const std::string& token);
};
```

### 7.2 Threading Model

- **Main Thread**: WebSocket event loop and connection handling
- **Container Thread Pool**: Parallel container operations
- **I/O Thread Pool**: Bash process I/O handling
- **Cleanup Thread**: Periodic resource cleanup and monitoring

## 8. Configuration

### 8.1 Server Configuration

```json
{
  "server": {
    "port": 8080,
    "maxConnections": 100,
    "idleTimeout": 300,
    "authTimeout": 30
  },
  "containers": {
    "baseTemplate": "ubuntu-22.04-minimal",
    "maxContainers": 50,
    "cpuLimit": 1.0,
    "memoryLimit": "512M",
    "storageLimit": "2G",
    "timeoutSeconds": 3600
  },
  "authentication": {
    "jwtSecret": "your-jwt-secret",
    "apiKeyHash": "bcrypt-hashed-api-keys",
    "sessionTimeout": 1800
  }
}
```

### 8.2 LXC Template Configuration

```
# Container template configuration
lxc.include = /usr/share/lxc/config/common.conf
lxc.arch = x86_64
lxc.rootfs.path = dir:/var/lib/lxc/%n/rootfs
lxc.uts.name = %n

# Security settings
lxc.idmap = u 0 100000 65536
lxc.idmap = g 0 100000 65536
lxc.apparmor.profile = generated
lxc.apparmor.allow_nesting = 0

# Resource limits
lxc.cgroup2.cpu.max = 100000 100000
lxc.cgroup2.memory.max = 536870912
lxc.cgroup2.memory.swap.max = 0

# Network configuration
lxc.net.0.type = veth
lxc.net.0.link = lxcbr0
lxc.net.0.flags = up
```

## 9. Security Considerations

### 9.1 Container Security

- **Unprivileged Containers**: All containers run without root privileges
- **Resource Quotas**: Strict CPU, memory, and I/O limits
- **Network Isolation**: No inter-container communication
- **Filesystem Protection**: Read-only base with limited writable areas
- **Capability Restrictions**: Minimal Linux capabilities

### 9.2 Authentication Security

- **Token Expiration**: JWT tokens with short expiration times
- **Rate Limiting**: Connection and authentication attempt limits
- **TLS Encryption**: WSS protocol for encrypted communication
- **Audit Logging**: Comprehensive access and action logging

### 9.3 System Security

- **Container Escape Prevention**: Multiple isolation layers
- **Resource DoS Protection**: Per-user and global resource limits
- **Input Validation**: Strict message format validation
- **Output Sanitization**: Terminal output filtering

## 10. Monitoring and Logging

### 10.1 Metrics Collection

- **Connection Statistics**: Active connections, authentication rates
- **Container Metrics**: CPU, memory, I/O usage per container
- **System Resources**: Host system resource utilization
- **Error Rates**: Authentication failures, container creation errors

### 10.2 Logging

- **Access Logs**: Connection attempts, authentication events
- **Container Logs**: Container lifecycle events
- **Error Logs**: System errors and exceptions
- **Audit Logs**: Security-relevant events

## 11. Performance Considerations

### 11.1 Scalability

- **Horizontal Scaling**: Multiple server instances with load balancing
- **Container Pooling**: Pre-created container pool for faster startup
- **Connection Limits**: Configurable per-user and global limits
- **Resource Management**: Dynamic resource allocation and cleanup

### 11.2 Optimization

- **Memory Efficiency**: Shared base images and copy-on-write
- **CPU Scheduling**: Fair scheduling across containers
- **I/O Performance**: Efficient PTY handling and buffering
- **Network Performance**: Connection pooling and keep-alive

## 12. Deployment

### 12.1 Proxmox VE Setup

1. Create dedicated VM or LXC container for the service
2. Install required dependencies and LXC tools
3. Configure LXC networking and storage
4. Set up container templates and base images
5. Configure firewall rules and network policies

### 12.2 Service Deployment

1. Build application with C++23 compiler
2. Deploy binary and configuration files
3. Set up systemd service for automatic startup
4. Configure log rotation and monitoring
5. Test container creation and WebSocket connectivity

## 13. Testing Strategy

### 13.1 Unit Tests

- Authentication service validation
- Container management operations
- WebSocket message parsing and handling
- Resource limit enforcement

### 13.2 Integration Tests

- End-to-end WebSocket communication
- Container isolation verification
- Authentication flow testing
- Error handling and recovery

### 13.3 Performance Tests

- Concurrent connection handling
- Container creation/destruction performance
- Memory and CPU usage under load
- Network throughput and latency

## 14. Maintenance

### 14.1 Regular Tasks

- Container template updates
- Security patch application
- Log file rotation and cleanup
- Performance monitoring and tuning

### 14.2 Backup and Recovery

- Configuration backup procedures
- Container template versioning
- Service state recovery
- Disaster recovery planning