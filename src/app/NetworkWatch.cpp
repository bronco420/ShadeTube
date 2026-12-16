#include "app/NetworkWatch.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#ifdef ST_XP
#include <string>
#include <thread>
#include <vector>
#endif

#include "core/Dispatcher.h"
#include "core/Log.h"

namespace st::app {

struct NetworkWatch::State : std::enable_shared_from_this<State> {
    std::function<void()> changed;
    std::atomic<bool> alive{true};
    std::atomic<bool> pending{false};   // a call is queued on the UI thread: later changes ride along

    void fire() {
        if (!alive || pending.exchange(true)) return;
        Dispatcher::post([self = shared_from_this()] {
            self->pending = false;
            if (self->alive && self->changed) self->changed();
        });
    }

#ifdef ST_XP
    std::atomic<bool> stop{false};
    std::thread poller;
#endif
};

namespace {

#ifdef ST_XP
// Windows XP has neither NotifyNetworkConnectivityHintChange nor NotifyIpInterfaceChange (Vista+): a thread polls
// GetAdaptersAddresses (XP SP1+) every two seconds and fires when the set of up adapters and their unicast addresses
// changes. An interface coming up / an address appearing or going is what the Vista+ notifications report as well.
std::string ifaceSignature() {
    ULONG size = 16 * 1024;
    std::vector<uint8_t> buf(size);
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &size);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &size);
    }
    if (rc != NO_ERROR) return {};
    std::string sig;
    for (const IP_ADAPTER_ADDRESSES* a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        sig.append(a->AdapterName ? a->AdapterName : "");
        sig.push_back('|');
        for (const IP_ADAPTER_UNICAST_ADDRESS* u = a->FirstUnicastAddress; u; u = u->Next) {
            const sockaddr* sa = u->Address.lpSockaddr;
            if (!sa) continue;
            sig.push_back(static_cast<char>('0' + sa->sa_family));
            if (sa->sa_family == AF_INET) {
                const auto* in = reinterpret_cast<const sockaddr_in*>(sa);
                sig.append(reinterpret_cast<const char*>(&in->sin_addr), sizeof in->sin_addr);
            } else if (sa->sa_family == AF_INET6) {
                const auto* in6 = reinterpret_cast<const sockaddr_in6*>(sa);
                sig.append(reinterpret_cast<const char*>(&in6->sin6_addr), sizeof in6->sin6_addr);
            }
            sig.push_back(',');
        }
        sig.push_back(';');
    }
    return sig;
}
#endif

#ifndef ST_XP
// NL_NETWORK_CONNECTIVITY_HINT (nldef.h, Windows 10 2004+), declared here: the SDK hides it behind NTDDI_VERSION.
struct ConnectivityHint {
    int level;   // NL_NETWORK_CONNECTIVITY_LEVEL_HINT: 0 unknown, 1 none, 2 local access, 3 internet, 4 constrained, 5 hidden
    int cost;
    BOOLEAN approachingDataLimit, overDataLimit, roaming;
};
using HintCallback = void(WINAPI*)(void* context, ConnectivityHint hint);
using NotifyHintChange = DWORD(WINAPI*)(HintCallback callback, void* context, BOOLEAN initialNotification, HANDLE* handle);

void WINAPI onHint(void* context, ConnectivityHint hint) {
    if (hint.level == 3 || hint.level == 4) static_cast<NetworkWatch::State*>(context)->fire();   // internet access (again)
}

void WINAPI onInterface(void* context, MIB_IPINTERFACE_ROW*, MIB_NOTIFICATION_TYPE type) {
    if (type != MibInitialNotification) static_cast<NetworkWatch::State*>(context)->fire();
}
#endif

} // namespace

NetworkWatch::NetworkWatch(std::function<void()> changed) : state_(std::make_shared<State>()) {
    state_->changed = std::move(changed);
#ifdef ST_XP
    // handle_ is only "is this watching?" here: a polling thread is the watcher.
    std::string last = ifaceSignature();
    state_->poller = std::thread([state = state_, last = std::move(last)]() mutable {
        while (!state->stop.load()) {
            for (int i = 0; i < 20 && !state->stop.load(); ++i) Sleep(100);
            if (state->stop.load()) break;
            std::string now = ifaceSignature();
            if (now != last) {
                last = std::move(now);
                state->fire();
            }
        }
    });
    handle_ = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
    ST_LOG_INFO("app", "network watch: adapter polling (XP)");
    return;
#else
    HANDLE h = nullptr;
    HMODULE iphlp = GetModuleHandleW(L"iphlpapi.dll");
    if (!iphlp) iphlp = LoadLibraryW(L"iphlpapi.dll");
    const auto notifyHint = iphlp ? reinterpret_cast<NotifyHintChange>(GetProcAddress(iphlp, "NotifyNetworkConnectivityHintChange")) : nullptr;
    if (notifyHint && notifyHint(&onHint, state_.get(), FALSE, &h) == NO_ERROR && h) {
        handle_ = h;
        ST_LOG_INFO("app", "network watch: connectivity hints");
        return;
    }
    h = nullptr;
    if (NotifyIpInterfaceChange(AF_UNSPEC, &onInterface, state_.get(), FALSE, &h) == NO_ERROR && h) {
        handle_ = h;
        ST_LOG_INFO("app", "network watch: interface changes");
        return;
    }
    ST_LOG_WARN("app", "network watch unavailable: retries wait for their backoff");
#endif
}

NetworkWatch::~NetworkWatch() {
    state_->alive = false;
#ifdef ST_XP
    state_->stop = true;
    if (state_->poller.joinable()) state_->poller.join();
    handle_ = nullptr;
#else
    // Returns once no callback runs any more: the State may go after it (posted calls hold their own reference).
    if (handle_) CancelMibChangeNotify2(static_cast<HANDLE>(handle_));
#endif
}

} // namespace st::app
