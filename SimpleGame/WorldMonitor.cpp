#include "stdafx.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <Windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "WorldMonitor.h"
#include "Platform.h"
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace
{
using Snapshot = std::shared_ptr<const std::string>;
Snapshot latestSnapshot;

#if defined(_WIN32)
using SocketHandle = SOCKET;
constexpr SocketHandle InvalidSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle InvalidSocket = -1;
#endif

class SocketRuntime
{
  public:
    SocketRuntime()
    {
#if defined(_WIN32)
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        {
            throw std::runtime_error("cannot initialize Winsock");
        }
#endif
    }

    ~SocketRuntime()
    {
#if defined(_WIN32)
        WSACleanup();
#endif
    }
};

class Socket
{
  public:
    explicit Socket(SocketHandle handle) : handle(handle)
    {
    }

    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    ~Socket()
    {
        if (handle != InvalidSocket)
        {
#if defined(_WIN32)
            closesocket(handle);
#else
            close(handle);
#endif
        }
    }

    const SocketHandle handle;
};

bool CloseOnExec(SocketHandle socket)
{
#if defined(_WIN32)
    return SetHandleInformation(reinterpret_cast<HANDLE>(socket), HANDLE_FLAG_INHERIT, 0) != 0;
#else
    return fcntl(socket, F_SETFD, FD_CLOEXEC) == 0;
#endif
}

bool ConfigureListener(SocketHandle socket)
{
#if defined(_WIN32)
    const int exclusive = 1;
    if (setsockopt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0)
    {
        return false;
    }
    u_long nonblocking = 1;
    return ioctlsocket(socket, FIONBIO, &nonblocking) == 0;
#else
    const int reuse = 1;
    return setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0 &&
           fcntl(socket, F_SETFL, O_NONBLOCK) == 0;
#endif
}

bool ConfigureClient(SocketHandle socket)
{
#if defined(_WIN32)
    // Accepted Winsock sockets inherit the listener's nonblocking mode.
    u_long nonblocking = 0;
    if (ioctlsocket(socket, FIONBIO, &nonblocking) != 0)
    {
        return false;
    }
    const DWORD timeout = 250;
#else
    const timeval timeout{0, 250000};
    if (fcntl(socket, F_SETFL, 0) != 0)
    {
        return false;
    }
#if defined(__APPLE__)
    const int enabled = 1;
    if (setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0)
    {
        return false;
    }
#endif
#endif
    return CloseOnExec(socket) &&
           setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
                      reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == 0 &&
           setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
                      reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == 0;
}

bool ReadyToAccept(SocketHandle listener)
{
#if defined(_WIN32)
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(listener, &readable);
    timeval timeout{0, 200000};
    return select(0, &readable, nullptr, nullptr, &timeout) > 0;
#else
    pollfd readable{listener, POLLIN, 0};
    return poll(&readable, 1, 200) > 0 && (readable.revents & POLLIN) != 0;
#endif
}

using Clock = std::chrono::steady_clock;

bool Send(SocketHandle socket, std::string_view data, Clock::time_point deadline)
{
#if defined(__linux__)
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    while (!data.empty() && Clock::now() < deadline)
    {
        const auto chunk = data.size() > 16384 ? 16384 : static_cast<int>(data.size());
        const auto sent = send(socket, data.data(), chunk, flags);
        if (sent <= 0)
        {
            return false;
        }
        data.remove_prefix(static_cast<std::size_t>(sent));
    }
    return data.empty();
}

void Reply(SocketHandle socket, const char* status, const char* type, std::string_view body)
{
    const std::string header =
        std::string("HTTP/1.1 ") + status +
        "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff" +
        "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\n\r\n";
    const auto deadline = Clock::now() + std::chrono::milliseconds(500);
    if (Send(socket, header, deadline))
    {
        Send(socket, body, deadline);
    }
}

bool IsLocalHost(std::string_view headers, std::string_view host)
{
    bool found = false;
    for (auto lineEnd = headers.find("\r\n"); lineEnd != std::string_view::npos;
         lineEnd = headers.find("\r\n"))
    {
        auto line = headers.substr(0, lineEnd);
        headers.remove_prefix(lineEnd + 2);
        if (line.empty())
        {
            break;
        }
        const auto colon = line.find(':');
        if (colon != 4 || std::tolower(static_cast<unsigned char>(line[0])) != 'h' ||
            std::tolower(static_cast<unsigned char>(line[1])) != 'o' ||
            std::tolower(static_cast<unsigned char>(line[2])) != 's' ||
            std::tolower(static_cast<unsigned char>(line[3])) != 't')
        {
            continue;
        }
        line.remove_prefix(colon + 1);
        const auto first = line.find_first_not_of(" \t");
        const auto last = line.find_last_not_of(" \t");
        if (found || first == std::string_view::npos || line.substr(first, last - first + 1) != host)
        {
            return false;
        }
        found = true;
    }
    return found;
}

class BrowserServer
{
  public:
    explicit BrowserServer(const std::filesystem::path& page)
        : listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP))
    {
        std::ifstream in(page, std::ios::binary);
        html.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (html.empty())
        {
            throw std::runtime_error("cannot read Data/WorldMonitor/monitor.html");
        }
        if (listener.handle == InvalidSocket || !CloseOnExec(listener.handle) ||
            !ConfigureListener(listener.handle))
        {
            throw std::runtime_error("cannot create the monitor listening socket");
        }

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(8765);
        const auto* local = reinterpret_cast<const sockaddr*>(&address);
        if (bind(listener.handle, local, sizeof(address)) != 0)
        {
            // Ask the OS for a free port when another monitor is already listening.
            address.sin_port = 0;
            if (bind(listener.handle, local, sizeof(address)) != 0)
            {
                throw std::runtime_error("cannot bind a local monitor port");
            }
        }
#if defined(_WIN32)
        int size = sizeof(address);
#else
        socklen_t size = sizeof(address);
#endif
        if (getsockname(listener.handle, reinterpret_cast<sockaddr*>(&address), &size) != 0 ||
            listen(listener.handle, 8) != 0)
        {
            throw std::runtime_error("cannot listen for the world monitor");
        }
        port = ntohs(address.sin_port);
        host = "127.0.0.1:" + std::to_string(port);
        worker = std::thread(
            [this]
            {
                Run();
            });
    }

    ~BrowserServer()
    {
        stopping.store(true);
        worker.join();
    }

    std::uint16_t Port() const
    {
        return port;
    }

  private:
    SocketRuntime network;
    Socket listener;
    std::string html, host;
    std::uint16_t port = 0;
    std::atomic<bool> stopping{false};
    std::thread worker;

    void Run()
    {
        try
        {
            while (!stopping.load())
            {
                if (!ReadyToAccept(listener.handle) || stopping.load())
                {
                    continue;
                }
                const Socket client(accept(listener.handle, nullptr, nullptr));
                if (client.handle != InvalidSocket && ConfigureClient(client.handle))
                {
                    Handle(client.handle);
                }
            }
        }
        catch (const std::exception& error)
        {
            std::cerr << "[world_monitor_server_error] " << error.what() << '\n';
        }
    }

    void Handle(SocketHandle socket) const
    {
        constexpr std::size_t maxHeader = 8192;
        constexpr const char* plain = "text/plain; charset=utf-8";
        constexpr const char* json = "application/json; charset=utf-8";
        const auto deadline = Clock::now() + std::chrono::milliseconds(500);
        std::string request;
        char buffer[1024];
        for (auto end = request.find("\r\n\r\n"); end == std::string::npos;
             end = request.find("\r\n\r\n"))
        {
            if (request.size() >= maxHeader || stopping.load() || Clock::now() >= deadline)
            {
                return;
            }
            const auto size = recv(socket, buffer, static_cast<int>(sizeof(buffer)), 0);
            if (size <= 0)
            {
                return;
            }
            request.append(buffer, static_cast<std::size_t>(size));
        }
        const std::string_view headers(request.data(), request.find("\r\n\r\n") + 4);
        const auto requestLine = headers.substr(0, headers.find("\r\n"));
        if (headers.size() > maxHeader || !IsLocalHost(headers.substr(requestLine.size() + 2), host))
        {
            Reply(socket, "400 Bad Request", plain, "Invalid monitor request");
            return;
        }
        const auto pathEnd = requestLine.find(' ', 4);
        if (requestLine.substr(0, 4) != "GET " || pathEnd == std::string_view::npos)
        {
            Reply(socket, "405 Method Not Allowed", plain, "The monitor supports GET requests");
            return;
        }
        const auto path = requestLine.substr(4, pathEnd - 4);
        if (path == "/" || path == "/monitor.html")
        {
            Reply(socket, "200 OK", "text/html; charset=utf-8", html);
        }
        else if (path == "/api/state")
        {
            const auto snapshot = std::atomic_load(&latestSnapshot);
            if (snapshot)
            {
                Reply(socket, "200 OK", json, *snapshot);
            }
            else
            {
                Reply(socket, "503 Service Unavailable", json, R"({"error":"snapshot_unavailable"})");
            }
        }
        else
        {
            Reply(socket, "404 Not Found", plain, "Not found");
        }
    }
};

std::unique_ptr<BrowserServer> browserServer;

class Writer
{
  public:
    Writer()
        : worker(
              [this]
              {
                  Run();
              })
    {
    }

    ~Writer()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        worker.join();
    }

    void Submit(std::filesystem::path path, Snapshot snapshot)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            directory = std::move(path);
            pending = std::move(snapshot);
        }
        ready.notify_one();
    }

  private:
    std::mutex mutex;
    std::condition_variable ready;
    std::filesystem::path directory;
    Snapshot pending;
    bool stopping = false;
    std::thread worker;

    void Run()
    {
        bool reported = false;
        for (;;)
        {
            std::filesystem::path destination;
            Snapshot snapshot;
            {
                std::unique_lock<std::mutex> lock(mutex);
                ready.wait(lock,
                           [this]
                           {
                               return stopping || pending;
                           });
                if (!pending && stopping)
                {
                    return;
                }
                destination = directory;
                snapshot.swap(pending);
            }
            try
            {
                std::filesystem::create_directories(destination);
                const auto temporary = destination / "snapshot.pending";
                const auto final = destination / "snapshot.json";
                {
                    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
                    out.write(snapshot->data(), static_cast<std::streamsize>(snapshot->size()));
                    out.close();
                    if (!out)
                    {
                        throw std::runtime_error("snapshot write failed");
                    }
                }
                std::string error;
                if (!Platform::AtomicReplace(temporary, final, error))
                {
                    throw std::runtime_error("snapshot replacement failed: " + error);
                }
                reported = false;
            }
            catch (const std::exception& error)
            {
                // The worker never reads game state or calls the game-thread profiler.
                if (!reported)
                {
                    std::cerr << "[world_monitor_write_error] " << error.what() << '\n';
                    reported = true;
                }
            }
        }
    }
};
} // namespace

void WorldMonitor::StartBrowser(const std::filesystem::path& htmlPage)
{
    try
    {
        browserServer = std::make_unique<BrowserServer>(htmlPage);
        const auto port = browserServer->Port();
        std::cout << "[world_monitor] http://127.0.0.1:" << port << '/' << std::endl;
        if (!Platform::OpenLocalHttpPage(port))
        {
            std::cerr << "[world_monitor_browser_error] Open the monitor URL above manually.\n";
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "[world_monitor_server_error] " << error.what() << '\n';
    }
}

void WorldMonitor::StopBrowser()
{
    browserServer.reset();
}

void WorldMonitor::Publish(std::filesystem::path directory, std::string json)
{
    static Writer writer;
    auto snapshot = std::make_shared<const std::string>(std::move(json));
    std::atomic_store(&latestSnapshot, snapshot);
    writer.Submit(std::move(directory), std::move(snapshot));
}
