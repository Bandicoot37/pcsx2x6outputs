// SPDX-License-Identifier: GPL-3.0+
//
// MAME-compatible TCP output backend for lightgun recoil events.

#pragma once

#include "Outputs.h"

#include <winsock2.h>

#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

class CNetOutputs final : public COutputs
{
public:
    CNetOutputs() = default;
    ~CNetOutputs() override;

    bool Initialize() override;
    void Attached() override;

protected:
    void SendOutput(EOutputs output, UINT8 prevValue, UINT8 value) override;

private:
    void Run();

    SOCKET m_listener = INVALID_SOCKET;
    bool m_wsa_started = false;
    std::atomic<bool> m_running{false};
    std::thread m_thread;

    // Emulator/recoil threads produce output events; the socket thread consumes them.
    std::mutex m_mutex;
    std::deque<std::string> m_messages;
    std::array<UINT8, NUM_OUTPUTS> m_values{};
    std::array<bool, NUM_OUTPUTS> m_known{};
    std::string m_game_name;
    bool m_attached = false;
};
