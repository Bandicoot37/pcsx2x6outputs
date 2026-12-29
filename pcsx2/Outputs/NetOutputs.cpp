// SPDX-License-Identifier: GPL-3.0+
//
// Implements the MAME TCP output protocol (localhost:8000, CR-delimited text):
//   mame_start = gameid\r
//   P1_Recoil = 1\r
//   P1_Recoil = 0\r
//   mame_stop = 1\r
//
// All socket I/O is handled by a dedicated thread, keeping JVS/recoil callbacks
// non-blocking and preserving short recoil pulses in the output queue.

#include "NetOutputs.h"

#include "common/Console.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

// Also link Winsock when building with the Visual Studio project (not CMake).
#pragma comment(lib, "Ws2_32.lib")

namespace
{
constexpr unsigned short OUTPUT_TCP_PORT = 8000;
constexpr size_t MAX_PENDING_BYTES = 64 * 1024;
constexpr size_t MAX_QUEUED_MESSAGES = 4096;

struct NetClient
{
    SOCKET socket = INVALID_SOCKET;
    std::string pending;
};

void CloseClient(NetClient& client)
{
    if (client.socket != INVALID_SOCKET)
    {
        closesocket(client.socket);
        client.socket = INVALID_SOCKET;
    }
}

std::string OutputLine(EOutputs output, UINT8 value)
{
    const char* const name = COutputs::GetOutputName(output);
    return name ? (std::string(name) + " = " + std::to_string(value) + "\r") : std::string();
}
} // namespace

CNetOutputs::~CNetOutputs()
{
    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable())
        m_thread.join();

    if (m_listener != INVALID_SOCKET)
    {
        closesocket(m_listener);
        m_listener = INVALID_SOCKET;
    }

    if (m_wsa_started)
        WSACleanup();
}

bool CNetOutputs::Initialize()
{
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        Console.WriteLn("OUTPUTS: Network: WSAStartup failed.");
        return false;
    }
    m_wsa_started = true;

    m_listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_listener == INVALID_SOCKET)
    {
        Console.WriteLn("OUTPUTS: Network: unable to create TCP socket (%d).", WSAGetLastError());
        return false;
    }

    u_long nonblocking = 1;
    if (ioctlsocket(m_listener, FIONBIO, &nonblocking) != 0)
    {
        Console.WriteLn("OUTPUTS: Network: unable to configure listening socket (%d).", WSAGetLastError());
        return false;
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(OUTPUT_TCP_PORT);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(m_listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
        listen(m_listener, SOMAXCONN) == SOCKET_ERROR)
    {
        Console.WriteLn("OUTPUTS: Network: cannot listen on 127.0.0.1:8000 (%d). Is another emulator using this port?",
            WSAGetLastError());
        return false;
    }

    m_running.store(true, std::memory_order_release);
    try
    {
        m_thread = std::thread(&CNetOutputs::Run, this);
    }
    catch (...)
    {
        m_running.store(false, std::memory_order_release);
        Console.WriteLn("OUTPUTS: Network: unable to start TCP worker thread.");
        return false;
    }

    Console.WriteLn("OUTPUTS: Network TCP server listening on 127.0.0.1:8000.");
    return true;
}

void CNetOutputs::Attached()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_game_name = GetGame();
    m_attached = true;
    m_messages.emplace_back("mame_start = " + m_game_name + "\r");
}

void CNetOutputs::SendOutput(EOutputs output, UINT8 /*prevValue*/, UINT8 value)
{
    const int index = static_cast<int>(output);
    if (index < 0 || index >= NUM_OUTPUTS)
        return;

    std::string line = OutputLine(output, value);
    if (line.empty())
        return;

    std::lock_guard<std::mutex> lock(m_mutex);
    m_values[index] = value;
    m_known[index] = true;
    // Do not block the emulation thread if no client can keep up.
    if (m_messages.size() >= MAX_QUEUED_MESSAGES)
        m_messages.pop_front();
    m_messages.emplace_back(std::move(line));
}

void CNetOutputs::Run()
{
    std::vector<NetClient> clients;

    while (m_running.load(std::memory_order_acquire))
    {
        // Snapshot output events without holding the mutex while sending over TCP.
        std::deque<std::string> messages;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            messages.swap(m_messages);
        }

        for (const std::string& message : messages)
        {
            for (NetClient& client : clients)
            {
                if (client.pending.size() + message.size() > MAX_PENDING_BYTES)
                {
                    Console.WriteLn("OUTPUTS: Network: slow client dropped.");
                    CloseClient(client);
                }
                else if (client.socket != INVALID_SOCKET)
                {
                    client.pending += message;
                }
            }
        }

        clients.erase(std::remove_if(clients.begin(), clients.end(),
            [](const NetClient& c) { return c.socket == INVALID_SOCKET; }), clients.end());

        fd_set read_set, write_set;
        FD_ZERO(&read_set);
        FD_ZERO(&write_set);
        FD_SET(m_listener, &read_set);
        for (const NetClient& client : clients)
        {
            FD_SET(client.socket, &read_set);
            if (!client.pending.empty())
                FD_SET(client.socket, &write_set);
        }

        timeval timeout{};
        timeout.tv_usec = 5000; // 5 ms: responsive enough for brief recoil edges.
        const int ready = select(0, &read_set, &write_set, nullptr, &timeout);
        if (ready == SOCKET_ERROR)
        {
            Console.WriteLn("OUTPUTS: Network: select() failed (%d).", WSAGetLastError());
            break;
        }

        if (ready > 0 && FD_ISSET(m_listener, &read_set))
        {
            for (;;)
            {
                SOCKET socket_client = accept(m_listener, nullptr, nullptr);
                if (socket_client == INVALID_SOCKET)
                {
                    if (WSAGetLastError() != WSAEWOULDBLOCK)
                        Console.WriteLn("OUTPUTS: Network: accept() failed (%d).", WSAGetLastError());
                    break;
                }

                // Winsock fd_set can hold at most FD_SETSIZE sockets.
                if (clients.size() >= FD_SETSIZE - 1)
                {
                    closesocket(socket_client);
                    continue;
                }

                u_long nonblocking = 1;
                if (ioctlsocket(socket_client, FIONBIO, &nonblocking) != 0)
                {
                    closesocket(socket_client);
                    continue;
                }

                NetClient client;
                client.socket = socket_client;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    if (m_attached)
                    {
                        client.pending = "mame_start = " + m_game_name + "\r";
                        for (int i = 0; i < NUM_OUTPUTS; ++i)
                        {
                            if (m_known[i])
                                client.pending += OutputLine(static_cast<EOutputs>(i), m_values[i]);
                        }
                    }
                }
                clients.emplace_back(std::move(client));
            }
        }

        for (NetClient& client : clients)
        {
            if (client.socket == INVALID_SOCKET)
                continue;

            if (ready > 0 && FD_ISSET(client.socket, &read_set))
            {
                char discarded[256];
                const int received = recv(client.socket, discarded, sizeof(discarded), 0);
                if (received == 0 || (received == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK))
                {
                    CloseClient(client);
                    continue;
                }
                // Incoming mame_message commands are intentionally ignored: this
                // backend only exports recoil events, it does not control PCSX2.
            }

            if (client.socket != INVALID_SOCKET && !client.pending.empty() &&
                ready > 0 && FD_ISSET(client.socket, &write_set))
            {
                const int length = static_cast<int>(std::min<size_t>(client.pending.size(), 16384));
                const int sent = send(client.socket, client.pending.data(), length, 0);
                if (sent > 0)
                    client.pending.erase(0, static_cast<size_t>(sent));
                else if (sent == 0 || (sent == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK))
                    CloseClient(client);
            }
        }

        clients.erase(std::remove_if(clients.begin(), clients.end(),
            [](const NetClient& c) { return c.socket == INVALID_SOCKET; }), clients.end());
    }

    for (NetClient& client : clients)
    {
        // Best effort: let the consumer clear output state when the game stops.
        if (client.socket != INVALID_SOCKET)
        {
            static constexpr char stop[] = "mame_stop = 1\r";
            (void)send(client.socket, stop, sizeof(stop) - 1, 0);
            CloseClient(client);
        }
    }
}
