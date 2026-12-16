#include "vpn3_cabinet_outputs.h"
#include "ps2x/iop/vpn3_cabinet_state.h"

#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <string>
#include <system_error>

#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif

namespace vpn3
{
namespace
{
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr int port = 8000;
constexpr size_t clientLimit = 8;
constexpr char gameName[] = "timecrs4";
constexpr std::array names{"P1_LmpStart", "P2_LmpStart", "P1_GunRecoil", "P2_GunRecoil",
    "P1_Ammo","P1_Life","P1_Damaged","P1_Reload","P1_Death","P1_Weapon",
    "P2_Ammo","P2_Life","P2_Damaged","P2_Reload","P2_Death","P2_Weapon"};
using Outputs = std::array<int, names.size()>;
constexpr size_t firstRecoil = 2;
constexpr UINT firstOutputId = 12345;

void closeConnection(SOCKET &connection)
{
    if (connection != INVALID_SOCKET)
    {
        closesocket(connection);
        connection = INVALID_SOCKET;
    }
}

bool setNonblocking(SOCKET connection)
{
    u_long enabled = 1;
    return ioctlsocket(connection, FIONBIO, &enabled) == 0;
}

bool sendBytes(SOCKET connection, std::string_view message)
{
    while (!message.empty())
    {
        const int sent = send(connection, message.data(), static_cast<int>(message.size()), 0);
        if (sent <= 0)
            return false;
        message.remove_prefix(static_cast<size_t>(sent));
    }
    return true;
}

bool sendOutput(SOCKET connection, size_t index, int value)
{
    char line[48];
    const int size = std::snprintf(line, sizeof(line), "%s = %d\r", names[index], int(value));
    return sendBytes(connection, std::string_view(line, static_cast<size_t>(size)));
}

class NetworkOutputs
{
public:
    NetworkOutputs()
    {
        outputStatus.store(-1);
        clients.fill(INVALID_SOCKET);
        WSADATA data{};
        const int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error != 0)
        {
            std::fprintf(stderr, "[TC4 OUTPUT] Winsock initialization failed (%d).\n", error);
            return;
        }
        winsockReady = true;
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const BOOL exclusive = TRUE;
        if (listener == INVALID_SOCKET ||
            setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char *>(&exclusive), sizeof(exclusive)) != 0 ||
            bind(listener, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 ||
            listen(listener, static_cast<int>(clientLimit)) != 0 || !setNonblocking(listener))
        {
            std::fprintf(stderr, "[TC4 OUTPUT] Could not listen on 127.0.0.1:%d (%d).\n",
                         port, WSAGetLastError());
            closeConnection(listener);
            return;
        }
        outputStatus.store(1);
        std::fprintf(stderr, "[TC4 OUTPUT] Listening on 127.0.0.1:%d.\n", port);
    }

    ~NetworkOutputs()
    {
        for (auto &client : clients)
        {
            if (client == INVALID_SOCKET)
                continue;
            if (sendBytes(client, "mame_stop = 1\r"))
                shutdown(client, SD_SEND);
            closeConnection(client);
        }
        closeConnection(listener);
        if (winsockReady)
            WSACleanup();
    }

    void poll(const Outputs &state)
    {
        if (listener == INVALID_SOCKET)
            return;
        for (auto &client : clients)
        {
            if (client == INVALID_SOCKET)
                continue;
            char discard[128];
            const int received = recv(client, discard, sizeof(discard), 0);
            if (received == 0 || (received == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK))
                closeConnection(client);
        }
        // Accept at most one connection per poll so connection churn cannot delay pulses.
        outputStatus.store(std::any_of(clients.begin(),clients.end(),[](auto c){return c!=INVALID_SOCKET;}) ? 2 : 1);
        SOCKET client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET)
            return;
        const auto free = std::find(clients.begin(), clients.end(), INVALID_SOCKET);
        const BOOL noDelay = TRUE;
        if (free == clients.end() || !setNonblocking(client) ||
            setsockopt(client, IPPROTO_TCP, TCP_NODELAY,
                       reinterpret_cast<const char *>(&noDelay), sizeof(noDelay)) != 0)
        {
            closeConnection(client);
            return;
        }
        // Give line-oriented clients the game name and all initial values in one write.
        std::string hello="mame_start = timecrs4\r";
        for(size_t i=0;i<state.size();++i)
            hello+=std::string(names[i])+" = "+std::to_string(state[i])+"\r";
        if(!sendBytes(client,hello)){closeConnection(client);return;}
        *free = client;
        std::fprintf(stderr,"[TC4 OUTPUT] TCP client connected.\n");
    }

    void update(size_t index, int value)
    {
        for (auto &client : clients)
        {
            if (client != INVALID_SOCKET && !sendOutput(client, index, value))
                closeConnection(client);
        }
    }

private:
    SOCKET listener = INVALID_SOCKET;
    std::array<SOCKET, clientLimit> clients{};
    bool winsockReady = false;
};

// Classic MAMEHooker discovers MAME through Win32 messages. The invisible
// output window and TCP clients receive the same game state.
class WindowOutputs
{
public:
    explicit WindowOutputs(const Outputs &current) : state(current)
    {
        if (FindWindowW(className, className))
            return;

        WNDCLASSW type{};
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = className;
        type.lpfnWndProc = windowProc;
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return;
        window = CreateWindowExW(0, className, className, WS_OVERLAPPED,
                                 0, 0, 0, 0, nullptr, nullptr, type.hInstance, this);
        if (window)
            PostMessageW(HWND_BROADCAST, startMessage, reinterpret_cast<WPARAM>(window), 0);
    }

    ~WindowOutputs()
    {
        if (window)
        {
            PostMessageW(HWND_BROADCAST, stopMessage, reinterpret_cast<WPARAM>(window), 0);
            DestroyWindow(window);
        }
    }

    void update(size_t index, int value)
    {
        for (auto &client : clients)
        {
            if (client.window && !PostMessageW(client.window, updateMessage, firstOutputId + index, value))
                client = {};
        }
    }

private:
    static constexpr wchar_t className[] = L"MAMEOutput";
    const UINT startMessage = RegisterWindowMessageW(L"MAMEOutputStart");
    const UINT stopMessage = RegisterWindowMessageW(L"MAMEOutputStop");
    const UINT updateMessage = RegisterWindowMessageW(L"MAMEOutputUpdateState");
    const UINT registerMessage = RegisterWindowMessageW(L"MAMEOutputRegister");
    const UINT unregisterMessage = RegisterWindowMessageW(L"MAMEOutputUnregister");
    const UINT getNameMessage = RegisterWindowMessageW(L"MAMEOutputGetIDString");

    struct Client
    {
        HWND window = nullptr;
        LPARAM id = 0;
    };

    HWND window = nullptr;
    std::array<Client, clientLimit> clients{};
    const Outputs &state;

    LRESULT handle(HWND sender, UINT message, WPARAM wparam, LPARAM id)
    {
        const auto clientWindow = reinterpret_cast<HWND>(wparam);
        if (message == registerMessage && IsWindow(clientWindow))
        {
            Client *free = nullptr;
            for (auto &client : clients)
            {
                if (client.window && client.id == id)
                {
                    free = &client;
                    break;
                }
                if (!free && !IsWindow(client.window))
                    free = &client;
            }
            if (!free)
                return 1;
            const bool registered = IsWindow(free->window);
            *free = {clientWindow, id};
            for (size_t output = 0; output < state.size(); ++output)
                PostMessageW(clientWindow, updateMessage, firstOutputId + output, state[output]);
            return registered ? 1 : 0;
        }
        if (message == unregisterMessage && clientWindow)
        {
            for (auto &client : clients)
            {
                if (client.window == clientWindow && client.id == id)
                {
                    client = {};
                    return 0;
                }
            }
            return 1;
        }
        if (message == getNameMessage && IsWindow(clientWindow))
        {
            const char *name = "";
            if (id == 0)
                name = gameName;
            else if (id >= firstOutputId && id < firstOutputId + static_cast<LPARAM>(names.size()))
                name = names[static_cast<size_t>(id - firstOutputId)];
            struct
            {
                uint32_t id;
                char name[32];
            } reply{static_cast<uint32_t>(id), {}};
            const size_t size = std::strlen(name) + 1;
            std::memcpy(reply.name, name, size);
            COPYDATASTRUCT copy{1, static_cast<DWORD>(sizeof(reply.id) + size), &reply};
            SendMessageTimeoutW(clientWindow, WM_COPYDATA, reinterpret_cast<WPARAM>(sender),
                                reinterpret_cast<LPARAM>(&copy), SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,
                                30, nullptr);
            return 0;
        }
        return DefWindowProcW(sender, message, wparam, id);
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
    {
        if (message == WM_NCCREATE)
        {
            const auto create = reinterpret_cast<CREATESTRUCTW *>(lparam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        const auto self = reinterpret_cast<WindowOutputs *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        return self ? self->handle(window, message, wparam, lparam)
                    : DefWindowProcW(window, message, wparam, lparam);
    }
};

struct RecoilPulse
{
    unsigned lastShot = 0;
    Clock::time_point deadline{};

    bool update(unsigned shots, Clock::time_point now, bool active)
    {
        if (active)
        {
            // Finish the current pulse before considering newer shots.
            return now < deadline;
        }
        if (shots == lastShot)
            return false;
        lastShot = shots;
        deadline = now + 35ms;
        return true;
    }
};

void pumpOutputs(std::stop_token stop)
{
    Outputs state{};
    unsigned previous[2]{};
    Clock::time_point until[2][3]{};
    NetworkOutputs network;
    WindowOutputs window(state);
    std::array<RecoilPulse, 2> recoil{};
    for (size_t seat = 0; seat < recoil.size(); ++seat)
        recoil[seat].lastShot = cabinetShots[seat].load(std::memory_order_relaxed);

    std::array<unsigned,2> counts{};
    const auto publish = [&](size_t index, int value)
    {
        if (state[index] == value)
            return;
        state[index] = value;
        network.update(index, value);
        if (value && index >= firstRecoil && index < firstRecoil+2) {
            const unsigned total = ++counts[index-firstRecoil];
            if (total == 1 || total % 50 == 0)
                std::fprintf(stderr,"[TC4 OUTPUT] P%u events=%u\n",unsigned(index-firstRecoil+1),total);
        }
        window.update(index, value);
    };
    while (!stop.stop_requested())
    {
        const auto gpio = cabinetJvsOutputs.load(std::memory_order_relaxed);
        publish(0, (gpio & 0x40u) != 0);
        publish(1, (gpio & 0x20u) != 0);
        const auto now = Clock::now();
        for (size_t seat = 0; seat < recoil.size(); ++seat)
            publish(firstRecoil + seat, recoil[seat].update(
                cabinetShots[seat].load(std::memory_order_relaxed), now, state[firstRecoil + seat]));
        for(size_t i=0;i<2;++i){
            const auto v=telemetry[i].load(), old=previous[i];
            const unsigned ammo=v&1023, life=(v>>10)&15, slot=(v>>14)&3;
            const size_t base=4+6*i;
            if(old && v){
                const unsigned before=(old>>10)&15;
                if(life<before)until[i][0]=now+100ms;
                // The normal pistol reloads in cover. Other increases include pickups.
                if(slot==0 && ((old>>14)&3)==0 && ammo==9 && (old&1023)<9)
                    until[i][1]=now+100ms;
                if(before && !life)until[i][2]=now+100ms;
            }
            previous[i]=v;
            publish(base,ammo);
            publish(base+1,life);
            for(unsigned e=0;e<3;++e)publish(base+2+e,now<until[i][e]);
            publish(base+5,v?slot+1:0);
        }
        network.poll(state);

        MSG message;
        for (int count = 0; count < 32 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++count)
            DispatchMessageW(&message);
        MsgWaitForMultipleObjectsEx(0, nullptr, 4, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    for (size_t output = 0; output < state.size(); ++output)
        publish(output, false);
    outputStatus.store(0);
}
}

CabinetOutputs::CabinetOutputs(bool enabled)
{
    if (!enabled)
        return;
    try
    {
        worker = std::jthread(pumpOutputs);
    }
    catch (const std::system_error &error)
    {
        std::fprintf(stderr, "[TC4 OUTPUT] Could not start output worker (%s).\n", error.what());
    }
}
}
