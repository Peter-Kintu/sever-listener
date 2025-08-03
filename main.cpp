#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <atomic>
#include <chrono>
#include <stdexcept> // For better error handling
#include <netinet/in.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <cstring>
#include <csignal> // For signal handling

// Use RAII for socket management to ensure sockets are closed even on exceptions.
class Socket {
public:
    explicit Socket(int fd) : fd_(fd) {
        if (fd_ < 0) {
            throw std::runtime_error("Invalid socket file descriptor.");
        }
    }
    
    // Move constructor and assignment for thread-safety.
    Socket(Socket&& other) noexcept : fd_(other.fd_) {
        other.fd_ = -1;
    }
    Socket& operator=(Socket&& other) noexcept {
        if (this != &other) {
            close();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }

    ~Socket() {
        close();
    }

    int get() const {
        return fd_;
    }

    void close() {
        if (fd_ != -1) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_;

    // Disable copy constructor and assignment
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
};

// Global atomic flag to control the main loop
std::atomic<bool> g_running(true);

// Signal handler to gracefully shut down the server
void signalHandler(int signum) {
    std::cout << "\n[Server] Interrupt signal (" << signum << ") received. Shutting down...\n";
    g_running = false;
}

// Handles a single client connection in its own thread
void handleClient(Socket clientSocket) {
    try {
        std::cout << "[Server] Client connected on socket " << clientSocket.get() << ".\n";
        char buffer[1024] = {0};
        
        ssize_t bytesRead = read(clientSocket.get(), buffer, sizeof(buffer) - 1);
        if (bytesRead > 0) {
            std::string data(buffer, bytesRead);
            std::cout << "[Server] Received " << bytesRead << " bytes: " << data << std::endl;
        } else if (bytesRead == 0) {
            std::cout << "[Server] Client disconnected.\n";
        } else {
            // Check if the error is due to an interrupt (e.g., during shutdown)
            if (errno != EINTR) {
                throw std::runtime_error(std::string("Read error: ") + strerror(errno));
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "[Server] Error handling client: " << e.what() << std::endl;
    }
    // Socket is automatically closed by the RAII wrapper.
}

// Main server logic
void runServer() {
    signal(SIGINT, signalHandler); // Register signal handler for Ctrl+C
    
    try {
        Socket serverSocket(socket(AF_INET, SOCK_STREAM, 0));
        
        // Allow the port to be reused immediately after the program exits.
        int optval = 1;
        if (setsockopt(serverSocket.get(), SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval)) < 0) {
            throw std::runtime_error("setsockopt failed.");
        }

        sockaddr_in serverAddr{};
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(4444);
        serverAddr.sin_addr.s_addr = INADDR_ANY;

        if (bind(serverSocket.get(), (sockaddr*)&serverAddr, sizeof(serverAddr)) < 0) {
            throw std::runtime_error("Bind failed: " + std::string(strerror(errno)));
        }

        if (listen(serverSocket.get(), 5) < 0) {
            throw std::runtime_error("Listen failed: " + std::string(strerror(errno)));
        }

        std::cout << "[Server] Listening on port 4444...\n";
        
        std::vector<std::thread> clientThreads;
        
        while (g_running) {
            // Use a short timeout on accept to check the running flag periodically
            fd_set read_fds;
            FD_ZERO(&read_fds);
            FD_SET(serverSocket.get(), &read_fds);

            struct timeval timeout = {1, 0}; // 1-second timeout

            int select_res = select(serverSocket.get() + 1, &read_fds, NULL, NULL, &timeout);

            if (select_res > 0) {
                sockaddr_in clientAddr{};
                socklen_t clientAddrSize = sizeof(clientAddr);
                Socket clientSocket(accept(serverSocket.get(), (sockaddr*)&clientAddr, &clientAddrSize));

                // Detaching threads is fine for a simple example, but joining them is safer in a real app.
                // A better pattern would be to manage a pool of threads.
                clientThreads.emplace_back(handleClient, std::move(clientSocket));
                clientThreads.back().detach();
            } else if (select_res == -1 && errno != EINTR) {
                // If select fails for a reason other than an interrupt
                std::cerr << "[Server] Select error: " << strerror(errno) << std::endl;
                break;
            }
        }
        
        // Clean up client threads (if they were not detached)
        for (auto& t : clientThreads) {
            if (t.joinable()) {
                t.join();
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "[Server] Fatal error: " << e.what() << std::endl;
        g_running = false;
    }
    
    std::cout << "[Server] Shutdown complete.\n";
}

// Main client logic
void runClient() {
    try {
        std::this_thread::sleep_for(std::chrono::seconds(2)); // Wait for server to start
        
        Socket clientSocket(socket(AF_INET, SOCK_STREAM, 0));
        
        sockaddr_in serverAddr{};
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(4444);
        inet_pton(AF_INET, "127.0.0.1", &serverAddr.sin_addr);

        if (connect(clientSocket.get(), (sockaddr*)&serverAddr, sizeof(serverAddr)) < 0) {
            throw std::runtime_error("Connection failed: " + std::string(strerror(errno)));
        }

        std::string message = "PIN=1234;Balance=10000000";
        if (send(clientSocket.get(), message.c_str(), message.size(), 0) < 0) {
            throw std::runtime_error("Send failed: " + std::string(strerror(errno)));
        }
        std::cout << "[Client] Sent: " << message << std::endl;
        
    } catch (const std::exception& e) {
        std::cerr << "[Client] Error: " << e.what() << std::endl;
    }
    
    // Signal the server to shut down after the client is done.
    g_running = false;
}

int main() {
    std::cout << "Starting server and client...\n";

    std::thread serverThread(runServer);
    std::thread clientThread(runClient);
    
    clientThread.join();
    serverThread.join();

    std::cout << "Program finished.\n";
    return 0;
}