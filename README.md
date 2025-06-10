# Bash Hero Service

A high-performance WebSocket-based service that provides isolated Bash shell access through containerized environments. Each WebSocket connection spawns a dedicated LXC container with a Bash instance, ensuring complete isolation between sessions.

More than just a terminal service, Bash Hero is designed for security, scalability, and ease of use, making it ideal for educational platforms, development environments, and secure shell access.

_More details can be found in the specification document: [WebSocket Bash Execution System Specification](specification.md)._

## Table of Contents
- [🚀 Features](#-features)
- [📋 Requirements](#-requirements)
  - [Hardware Requirements](#hardware-requirements)
  - [Software Requirements](#software-requirements)
- [Installation](#-installation)
  1. [Install Dependencies](#1-install-dependencies)
  2. [Build the Service](#2-build-the-service)
  3. [Configure LXC](#3-configure-lxc)
  4. [Configure the Service](#4-configure-the-service)
- [🚀 Usage](#-usage)
  - [Starting the Service](#starting-the-service)
  - [Client Connection](#client-connection)
    - [Authentication](#authentication)
    - [Terminal Control](#terminal-control)
    - [Data Communication](#data-communication)
- [🔧 Configuration](#-configuration)
  - [Server Configuration](#server-configuration)
  - [Container Configuration](#container-configuration)
  - [Authentication Configuration](#authentication-configuration)
- [🔒 Security Features](#-security-features)
- [📊 Monitoring](#-monitoring)
  - [Metrics](#metrics)
  - [Logging](#logging)
- [🧪 Testing](#-testing)
  - [Unit Tests](#unit-tests)
  - [Integration Tests](#integration-tests)
  - [Performance Tests](#performance-tests)
- [🔧 Development](#-development)
  - [Project Structure](#project-structure)
  - [Building with Debug Info](#building-with-debug-info)
  - [Code Style](#code-style)
- [🚀 Deployment](#-deployment)
  - [Proxmox VE Deployment](#proxmox-ve-deployment)
  - [Docker Deployment (Alternative)](#docker-deployment-alternative)
- [🤝 Contributing](#-contributing)
- [📝 License](#-license)
- [🐛 Troubleshooting](#-troubleshooting)
  - [Common Issues](#common-issues)
- [📞 Support](#-support)
- [🏆 Acknowledgments](#-acknowledgments)

## 🚀 Features

- **Isolated Shell Sessions**: Each connection gets its own LXC container
- **WebSocket-Based Communication**: Real-time bidirectional communication
- **Multiple Authentication Methods**: JWT, API Key, and Session-based auth
- **Resource Management**: CPU, memory, and I/O limits per container
- **Security-First Design**: Unprivileged containers with AppArmor profiles
- **Scalable Architecture**: Support for concurrent sessions with resource controls

## 📋 Requirements

### Hardware Requirements
- **CPU**: Multi-core processor (minimum 4 cores recommended)
- **RAM**: Minimum 8GB (2GB base + 512MB per concurrent container)
- **Storage**: SSD recommended, minimum 50GB available space
- **Network**: Gigabit Ethernet

### Software Requirements
- **Proxmox VE**: Version 8.0+
- **LXC**: Version 5.0+
- **Compiler**: GCC 13+ or Clang 16+ with C++23 support
- **Base Container Image**: Ubuntu 22.04 LTS or Alpine Linux

## 🛠️ Installation

### 1. Install Dependencies

```bash
# Ubuntu/Debian
sudo apt update
sudo apt install -y lxc-dev libssl-dev nlohmann-json3-dev cmake build-essential

# Install uWebSocket (manually)
git clone https://github.com/uNetworking/uWebSockets.git
cd uWebSockets
make && sudo make install
```

### 2. Build the Service

```bash
git clone https://github.com/your-org/bash-hero-service.git
cd bash-hero-service
mkdir build && cd build
cmake -DCMAKE_CXX_STANDARD=23 ..
make -j$(nproc)
```

### 3. Configure LXC

```bash
# Set up LXC networking
sudo systemctl enable --now lxc-net

# Create container template
sudo lxc-create -n bash-hero-template -t ubuntu -- -r jammy
sudo lxc-start -n bash-hero-template
# Configure template as needed
sudo lxc-stop -n bash-hero-template
```

### 4. Configure the Service

Copy the example configuration:

```bash
cp config/bash-hero.json.example config/bash-hero.json
```

Edit the configuration file:

```json
{
  "server": {
    "port": 8080,
    "maxConnections": 100,
    "idleTimeout": 300,
    "authTimeout": 30
  },
  "containers": {
    "baseTemplate": "bash-hero-template",
    "maxContainers": 50,
    "cpuLimit": 1.0,
    "memoryLimit": "512M",
    "storageLimit": "2G",
    "timeoutSeconds": 3600
  },
  "authentication": {
    "jwtSecret": "your-jwt-secret-here",
    "apiKeyHash": "your-bcrypt-hashed-api-key",
    "sessionTimeout": 1800
  }
}
```

## 🚀 Usage

### Starting the Service

```bash
# Run directly
./bash-hero-service --config config/bash-hero.json

# Or install as systemd service
sudo cp scripts/bash-hero.service /etc/systemd/system/
sudo systemctl enable --now bash-hero
```

### Client Connection

Connect via WebSocket to `ws://localhost:8080` or `wss://localhost:8080` for secure connections.

#### Authentication

Send an authentication message after connecting:

```json
{
  "type": "auth",
  "method": "jwt",
  "credentials": {
    "token": "your_jwt_token_here"
  }
}
```

#### Terminal Control

Resize terminal:
```json
{
  "type": "control",
  "command": "resize",
  "data": {
    "cols": 80,
    "rows": 24
  }
}
```

Send signals:
```json
{
  "type": "control",
  "command": "signal",
  "data": {
    "signal": "SIGINT"
  }
}
```

#### Data Communication

Send commands:
```json
{
  "type": "data",
  "payload": "ls -la\n",
  "encoding": "utf8"
}
```

## 🔧 Configuration

### Server Configuration

| Option | Description | Default |
|--------|-------------|---------|
| `server.port` | WebSocket server port | 8080 |
| `server.maxConnections` | Maximum concurrent connections | 100 |
| `server.idleTimeout` | Session idle timeout (seconds) | 300 |
| `server.authTimeout` | Authentication timeout (seconds) | 30 |

### Container Configuration

| Option | Description | Default |
|--------|-------------|---------|
| `containers.baseTemplate` | LXC template name | ubuntu-22.04-minimal |
| `containers.maxContainers` | Maximum concurrent containers | 50 |
| `containers.cpuLimit` | CPU limit per container | 1.0 |
| `containers.memoryLimit` | Memory limit per container | 512M |
| `containers.storageLimit` | Storage limit per container | 2G |
| `containers.timeoutSeconds` | Container lifetime limit | 3600 |

### Authentication Configuration

| Option | Description |
|--------|-------------|
| `authentication.jwtSecret` | JWT signing secret |
| `authentication.apiKeyHash` | Bcrypt hash of API keys |
| `authentication.sessionTimeout` | Session timeout (seconds) |

## 🔒 Security Features

- **Container Isolation**: Each session runs in an isolated LXC container
- **Unprivileged Containers**: All containers run without root privileges
- **Resource Limits**: Strict CPU, memory, and I/O quotas
- **Network Isolation**: Containers cannot communicate with each other
- **AppArmor Profiles**: Additional security layer for containers
- **Input Validation**: All WebSocket messages are validated
- **Authentication**: Multiple authentication methods supported
- **TLS Support**: Secure WebSocket connections (WSS)

## 📊 Monitoring

### Metrics

The service exposes metrics for monitoring:

- Connection statistics (active connections, authentication rates)
- Container metrics (CPU, memory, I/O usage)
- System resource utilization
- Error rates and types

### Logging

Logs are categorized into:

- **Access Logs**: Connection attempts and authentication events
- **Container Logs**: Container lifecycle events
- **Error Logs**: System errors and exceptions
- **Audit Logs**: Security-relevant events

## 🧪 Testing

### Unit Tests

```bash
cd build
make test
```

### Integration Tests

```bash
./scripts/integration-test.sh
```

### Performance Tests

```bash
./scripts/performance-test.sh --connections 100 --duration 60
```

## 🔧 Development

### Project Structure

```
bash-hero-service/
├── src/                    # Source code
│   ├── main.cpp           # Application entry point
│   ├── websocket_server.cpp
│   ├── session_manager.cpp
│   ├── container_manager.cpp
│   └── auth_service.cpp
├── include/               # Header files
├── config/               # Configuration files
├── scripts/              # Deployment and utility scripts
├── tests/                # Test files
└── docs/                 # Documentation
```

### Building with Debug Info

```bash
cmake -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_STANDARD=23 ..
make -j$(nproc)
```

### Code Style

This project follows the Google C++ Style Guide. Use clang-format for formatting:

```bash
find src include -name "*.cpp" -o -name "*.h" | xargs clang-format -i
```

## 🚀 Deployment

### Proxmox VE Deployment

1. Create a dedicated VM or LXC container
2. Install dependencies and build the service
3. Configure LXC networking and storage
4. Set up container templates
5. Configure firewall rules

### Docker Deployment (Alternative)

```bash
docker build -t bash-hero-service .
docker run -d --privileged --name bash-hero \
  -p 8080:8080 \
  -v /var/lib/lxc:/var/lib/lxc \
  bash-hero-service
```

## 🤝 Contributing

1. Fork the repository
2. Create a feature branch (`git checkout -b feature/amazing-feature`)
3. Commit your changes (`git commit -m 'Add amazing feature'`)
4. Push to the branch (`git push origin feature/amazing-feature`)
5. Open a Pull Request

## 📝 License

This project is licensed under the MIT License - see the [LICENSE](LICENSE) file for details.

## 🐛 Troubleshooting

### Common Issues

**Container creation fails**
```bash
# Check LXC configuration
sudo lxc-checkconfig

# Verify templates exist
sudo lxc-ls -f
```

**Permission denied errors**
```bash
# Check user namespace mappings
cat /etc/subuid
cat /etc/subgid

# Verify LXC permissions
sudo usermod -aG lxd $USER
```

**WebSocket connection refused**
```bash
# Check if service is running
sudo systemctl status bash-hero

# Verify port is listening
sudo netstat -tlnp | grep 8080
```

## 📞 Support

- Create an issue on GitHub for bug reports
- Check the [Wiki](https://github.com/your-org/bash-hero-service/wiki) for detailed documentation
- Join our [Discord](https://discord.gg/your-invite) for community support

## 🏆 Acknowledgments

- [uWebSockets](https://github.com/uNetworking/uWebSockets) for the WebSocket implementation
- [LXC](https://linuxcontainers.org/) for containerization
- [nlohmann/json](https://github.com/nlohmann/json) for JSON handling