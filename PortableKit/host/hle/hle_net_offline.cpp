// Infrastructure networking, answered as a PSP with no access point: the
// libraries initialise, but nothing connects, resolves or downloads. Games
// check for a network in many ways; these answers let them see "no network"
// and carry on, rather than stubs that claim success with nothing behind it.
// Ad hoc play is hle_adhoc.cpp; real sockets are not needed yet.
//
// A game whose online part is served from files (GameProfile::http_local_file)
// is online instead: the access point joins, PSN sign-in succeeds, and its HTTP
// GETs are answered from those files. Nothing goes out to the network either way.
//
// No game has been seen calling these past initialising, so each says
// UNVERIFIED on its first call. The error values are negative codes in each
// library's range where its documentation gives none, and BSD errno values
// (ENETUNREACH, ENOTCONN, EWOULDBLOCK) for the socket calls.

#include "../profile.hpp"
#include "hle_common.hpp"
#include "utility_dialog.hpp"

#include "psprecomp/common.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
#include <iostream>
#include <map>
#include <utility>
#include <set>
#include <sstream>
#include <string>

namespace portablekit {
namespace {

// BSD errno values, as the PSP's network stack uses them.
constexpr std::uint32_t kEWouldBlock = 35u;
constexpr std::uint32_t kENetUnreach = 51u;
constexpr std::uint32_t kENotConn = 57u;

// Not traced: failures in each library's error range.
constexpr std::uint32_t kApctlNotConnected = 0x80410A04u;
constexpr std::uint32_t kResolverFailed = 0x80410408u;
constexpr std::uint32_t kHttpNotConnected = 0x80431100u;
// SceUtilityNpSigninParam: the sign-in status after the common dialog header.
constexpr std::uint32_t kNpSigninStatusOffset = 0x30u;

struct NetState {
    std::uint32_t errno_value{};
    std::uint32_t next_socket{1u};
    std::uint32_t next_handler{1u};
    std::uint32_t next_resolver{1u};
    std::uint32_t next_http_id{1u};
    // sceNetApctlAddHandler: id -> (handler, its argument).
    std::map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> apctl_handlers;
    // sceHttpCreateRequestWithURL: id -> the request and, once sent, its answer.
    struct Request {
        std::string url;
        bool sent{};
        std::uint32_t status{};
        std::vector<std::uint8_t> body;
        std::size_t read{};
    };
    std::map<std::uint32_t, Request> requests;
    DialogLifecycle html_viewer;
    DialogLifecycle np_signin;
    std::uint32_t np_signin_params{};
};

NetState &net() {
    static NetState state;
    return state;
}

void first_call(const char *name) {
    static std::set<std::string> said;
    if (said.insert(name).second)
        std::cerr << "[net] " << name << " (UNVERIFIED: no game traced yet; answered as a PSP "
                  << (net_online() ? "online through local files" : "with no network") << ")\n";
}

// A socket call that fails: -1, with errno set for sceNetInetGetErrno.
auto failing(const char *name, std::uint32_t errno_value) {
    return [name, errno_value](Runtime &, AllegrexContext &ctx) {
        first_call(name);
        net().errno_value = errno_value;
        kernel().finish(ctx, 0xFFFFFFFFu);
    };
}

auto answering(const char *name, std::uint32_t result) {
    return [name, result](Runtime &, AllegrexContext &ctx) {
        first_call(name);
        kernel().finish(ctx, result);
    };
}

// An id for a template, connection or request: they exist, they only never
// connect.
auto new_http_id(const char *name) {
    return [name](Runtime &, AllegrexContext &ctx) {
        first_call(name);
        kernel().finish(ctx, net().next_http_id++);
    };
}

} // namespace

bool net_online() {
    // <prefix>_NET_PRETEND_CONNECTED: online without a profile hook, to see
    // what a game asks for once it believes it is online.
    static const bool value =
        portablekit::game().http_local_file != nullptr || portablekit::env("NET_PRETEND_CONNECTED") != nullptr;
    return value;
}

void net_pretend_access_point_joined() {
    // What a PSP's handlers see while it joins an access point: joining,
    // getting an address, then connected (states 2, 3, 4; events CONNECT_REQUEST,
    // ESTABLISHED, GET_IP), as pspsdk's pspnet_apctl.h numbers them.
    constexpr std::uint32_t steps[][3] = {{0u, 2u, 0u}, {2u, 3u, 3u}, {3u, 4u, 4u}};
    for (const auto &step : steps)
        for (const auto &[id, handler] : net().apctl_handlers) {
            std::cerr << "[net] access point handler " << id << ": state " << step[0] << " -> " << step[1] << "\n";
            InterruptCall call{};
            call.function = handler.first;
            call.arguments = {step[0], step[1], step[2], 0u, handler.second};
            call.argument_count = 5u;
            kernel().queue_interrupt(std::move(call));
        }
}

void register_net_offline(HleRegistrar &hle) {
    // sceNetInet: sockets can be made; nothing reaches anywhere.
    for (const char *name : {"sceNetInetInit", "sceNetInetTerm"}) hle.add("sceNetInet", name, answering(name, 0u));
    hle.add("sceNetInet", "sceNetInetSocket", [](Runtime &, AllegrexContext &ctx) {
        first_call("sceNetInetSocket");
        kernel().finish(ctx, net().next_socket++);
    });
    for (const char *name : {"sceNetInetBind", "sceNetInetListen", "sceNetInetClose", "sceNetInetCloseWithRST",
                             "sceNetInetSetsockopt", "sceNetInetShutdown"})
        hle.add("sceNetInet", name, answering(name, 0u));
    hle.add("sceNetInet", "sceNetInetConnect", failing("sceNetInetConnect", kENetUnreach));
    hle.add("sceNetInet", "sceNetInetSend", failing("sceNetInetSend", kENotConn));
    hle.add("sceNetInet", "sceNetInetSendto", failing("sceNetInetSendto", kENetUnreach));
    hle.add("sceNetInet", "sceNetInetRecv", failing("sceNetInetRecv", kENotConn));
    hle.add("sceNetInet", "sceNetInetRecvfrom", failing("sceNetInetRecvfrom", kEWouldBlock));
    hle.add("sceNetInet", "sceNetInetAccept", failing("sceNetInetAccept", kEWouldBlock));
    hle.add("sceNetInet", "sceNetInetGetpeername", failing("sceNetInetGetpeername", kENotConn));
    // (socket, level, option, value *, length *): zero, four bytes long.
    hle.add("sceNetInet", "sceNetInetGetsockopt", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceNetInetGetsockopt");
        if (arg(ctx, 3) != 0u) rt.memory().store32(arg(ctx, 3), 0u);
        if (ctx.gpr[8] != 0u) rt.memory().store32(ctx.gpr[8], 4u);
        kernel().finish(ctx, 0u);
    });
    // (socket, sockaddr *, length *): an unbound IPv4 address.
    hle.add("sceNetInet", "sceNetInetGetsockname", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceNetInetGetsockname");
        auto &memory = rt.memory();
        if (arg(ctx, 1) != 0u) {
            for (std::uint32_t i = 0; i < 16u; ++i) memory.store8(arg(ctx, 1) + i, 0u);
            memory.store8(arg(ctx, 1), 16u);  // sin_len
            memory.store8(arg(ctx, 1) + 1u, 2u);  // AF_INET
        }
        if (arg(ctx, 2) != 0u) memory.store32(arg(ctx, 2), 16u);
        kernel().finish(ctx, 0u);
    });
    // Nothing is ever ready.
    hle.add("sceNetInet", "sceNetInetSelect", answering("sceNetInetSelect", 0u));
    hle.add("sceNetInet", "sceNetInetGetErrno", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, net().errno_value);
    });
    hle.add("sceNetInet", "sceNetInetGetPspError", [](Runtime &, AllegrexContext &ctx) {
        first_call("sceNetInetGetPspError");
        kernel().finish(ctx, net().errno_value == 0u ? 0u : 0x80410000u | net().errno_value);
    });
    hle.add("sceNetInet", "sceNetInetGetTcpcbstat", answering("sceNetInetGetTcpcbstat", 0u));
    // sceNetInetInetAddr(const char *): a dotted quad in network byte order,
    // 0xFFFFFFFF (INADDR_NONE) for anything else.
    hle.add("sceNetInet", "sceNetInetInetAddr", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceNetInetInetAddr");
        const std::string text = read_cstring(rt.memory(), arg(ctx, 0), 64u);
        unsigned a = 0, b = 0, c = 0, d = 0;
        char tail = 0;
        const int got = std::sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail);
        const bool valid = got == 4 && a < 256u && b < 256u && c < 256u && d < 256u;
        kernel().finish(ctx, valid ? (a | b << 8u | c << 16u | d << 24u) : 0xFFFFFFFFu);
    });
    // sceNetInetInetNtop(af, const void *src, char *dst, size): IPv4 only.
    hle.add("sceNetInet", "sceNetInetInetNtop", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceNetInetInetNtop");
        auto &memory = rt.memory();
        const std::uint32_t address = memory.load32(arg(ctx, 1));
        char text[16];
        std::snprintf(text, sizeof(text), "%u.%u.%u.%u", address & 0xFFu, address >> 8u & 0xFFu, address >> 16u & 0xFFu,
                      address >> 24u);
        const std::string value = text;
        if (arg(ctx, 0) != 2u || arg(ctx, 3) <= value.size()) {
            kernel().finish(ctx, 0u);
            return;
        }
        write_cstring(memory, arg(ctx, 2), value, arg(ctx, 3));
        kernel().finish(ctx, arg(ctx, 2));
    });

    // sceNetApctl: no access point is ever joined, unless the game is online
    // (net_online); then the connection dialog joins one.
    for (const char *name : {"sceNetApctlInit", "sceNetApctlTerm", "sceNetApctlDisconnect"})
        hle.add("sceNetApctl", name, answering(name, 0u));
    hle.add("sceNetApctl", "sceNetApctlDelHandler", [](Runtime &, AllegrexContext &ctx) {
        first_call("sceNetApctlDelHandler");
        net().apctl_handlers.erase(arg(ctx, 0));
        kernel().finish(ctx, 0u);
    });
    // (handler, argument): void handler(int old_state, int new_state, int event, int error, void *argument).
    hle.add("sceNetApctl", "sceNetApctlAddHandler", [](Runtime &, AllegrexContext &ctx) {
        first_call("sceNetApctlAddHandler");
        const std::uint32_t id = net().next_handler++;
        net().apctl_handlers[id] = {arg(ctx, 0), arg(ctx, 1)};
        kernel().finish(ctx, id);
    });
    hle.add("sceNetApctl", "sceNetApctlGetInfo", answering("sceNetApctlGetInfo", kApctlNotConnected));
    hle.try_add("sceNetApctl", "sceNetApctlConnect", answering("sceNetApctlConnect", kApctlNotConnected));
    // (int *state): PSP_NET_APCTL_STATE_DISCONNECTED, or GOT_IP online.
    hle.try_add("sceNetApctl", "sceNetApctlGetState", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceNetApctlGetState");
        if (arg(ctx, 0) != 0u) rt.memory().store32(arg(ctx, 0), net_online() ? 4u : 0u);
        kernel().finish(ctx, 0u);
    });

    // sceNetResolver: resolvers can be made; no name resolves.
    for (const char *name : {"sceNetResolverInit", "sceNetResolverTerm", "sceNetResolverDelete"})
        hle.add("sceNetResolver", name, answering(name, 0u));
    hle.add("sceNetResolver", "sceNetResolverCreate", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceNetResolverCreate");
        if (arg(ctx, 0) != 0u) rt.memory().store32(arg(ctx, 0), net().next_resolver++);
        kernel().finish(ctx, 0u);
    });
    hle.add("sceNetResolver", "sceNetResolverStartNtoA", answering("sceNetResolverStartNtoA", kResolverFailed));

    // sceHttp: templates, connections and requests can be made; sending
    // fails, or online is answered from the game's local files.
    for (const char *name :
         {"sceHttpInit", "sceHttpEnd", "sceHttpsInit", "sceHttpsEnd", "sceHttpsLoadDefaultCert", "sceHttpSetMallocFunction",
          "sceHttpSaveSystemCookie", "sceHttpLoadSystemCookie", "sceHttpSetRecvTimeOut", "sceHttpSetSendTimeOut",
          "sceHttpSetConnectTimeOut", "sceHttpDisableCookie", "sceHttpDisableCache", "sceHttpDisableAuth",
          "sceHttpAddExtraHeader", "sceHttpSetRedirectCallback", "sceHttpAbortRequest", "sceHttpDeleteTemplate",
          "sceHttpDeleteConnection"})
        hle.add("sceHttp", name, answering(name, 0u));
    hle.add("sceHttp", "sceHttpCreateTemplate", new_http_id("sceHttpCreateTemplate"));
    // (template, const char *url, int keepalive) and (connection, int method,
    // const char *url, u64 length): the address is logged, since it is what a
    // game wants from the network.
    hle.add("sceHttp", "sceHttpCreateConnectionWithURL", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceHttpCreateConnectionWithURL");
        const std::uint32_t id = net().next_http_id++;
        std::cerr << "[net] http connection " << id << ": " << read_cstring(rt.memory(), arg(ctx, 1), 512u) << "\n";
        kernel().finish(ctx, id);
    });
    hle.add("sceHttp", "sceHttpCreateRequestWithURL", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceHttpCreateRequestWithURL");
        const std::uint32_t id = net().next_http_id++;
        NetState::Request &request = net().requests[id];
        request.url = read_cstring(rt.memory(), arg(ctx, 2), 512u);
        std::cerr << "[net] http request " << id << ", method " << arg(ctx, 1) << ": " << request.url << "\n";
        kernel().finish(ctx, id);
    });
    hle.add("sceHttp", "sceHttpDeleteRequest", [](Runtime &, AllegrexContext &ctx) {
        first_call("sceHttpDeleteRequest");
        net().requests.erase(arg(ctx, 0));
        kernel().finish(ctx, 0u);
    });
    // (request, const void *data, size): offline, not connected. Online, a GET
    // is answered from the file the profile names: 200 with its bytes, or 404.
    hle.add("sceHttp", "sceHttpSendRequest", [](Runtime &, AllegrexContext &ctx) {
        first_call("sceHttpSendRequest");
        const auto found = net().requests.find(arg(ctx, 0));
        if (!net_online() || found == net().requests.end()) return kernel().finish(ctx, kHttpNotConnected);
        NetState::Request &request = found->second;
        request.sent = true;
        request.read = 0u;
        request.body.clear();
        request.status = 404u;
        const auto hook = portablekit::game().http_local_file;
        std::filesystem::path file = hook != nullptr ? hook(request.url) : std::filesystem::path{};
        if (!file.empty() && file.is_relative()) file = memory_stick_root() / file;
        if (!file.empty()) {
            std::ifstream in(file, std::ios::binary);
            if (in) {
                request.body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                request.status = 200u;
            }
        }
        std::cerr << "[net] http " << request.status << " for " << request.url;
        if (request.status == 200u) std::cerr << ": " << request.body.size() << " bytes from " << file.string();
        std::cerr << "\n";
        kernel().finish(ctx, 0u);
    });
    // (request, int *status)
    hle.add("sceHttp", "sceHttpGetStatusCode", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceHttpGetStatusCode");
        const auto found = net().requests.find(arg(ctx, 0));
        if (found == net().requests.end() || !found->second.sent) return kernel().finish(ctx, kHttpNotConnected);
        if (arg(ctx, 1) != 0u) rt.memory().store32(arg(ctx, 1), found->second.status);
        kernel().finish(ctx, 0u);
    });
    // (request, u64 *length)
    hle.add("sceHttp", "sceHttpGetContentLength", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceHttpGetContentLength");
        const auto found = net().requests.find(arg(ctx, 0));
        if (found == net().requests.end() || !found->second.sent) return kernel().finish(ctx, kHttpNotConnected);
        if (arg(ctx, 1) != 0u) {
            const std::uint64_t length = found->second.body.size();
            rt.memory().store32(arg(ctx, 1), static_cast<std::uint32_t>(length));
            rt.memory().store32(arg(ctx, 1) + 4u, static_cast<std::uint32_t>(length >> 32u));
        }
        kernel().finish(ctx, 0u);
    });
    // (request, void *data, size): the bytes copied, 0 at the end.
    hle.add("sceHttp", "sceHttpReadData", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceHttpReadData");
        const auto found = net().requests.find(arg(ctx, 0));
        if (found == net().requests.end() || !found->second.sent) return kernel().finish(ctx, kHttpNotConnected);
        NetState::Request &request = found->second;
        const std::size_t count = std::min<std::size_t>(arg(ctx, 2), request.body.size() - request.read);
        auto &memory = rt.memory();
        for (std::size_t i = 0; i < count; ++i)
            memory.store8(arg(ctx, 1) + static_cast<std::uint32_t>(i), request.body[request.read + i]);
        request.read += count;
        kernel().finish(ctx, static_cast<std::uint32_t>(count));
    });
    hle.add("sceHttp", "sceHttpGetAllHeader", answering("sceHttpGetAllHeader", kHttpNotConnected));
    // (request, int *error)
    hle.add("sceHttp", "sceHttpGetNetworkPspError", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceHttpGetNetworkPspError");
        if (arg(ctx, 1) != 0u) rt.memory().store32(arg(ctx, 1), kHttpNotConnected);
        kernel().finish(ctx, 0u);
    });
    // (request, int *error, unsigned *detail)
    hle.add("sceHttp", "sceHttpsGetSslError", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceHttpsGetSslError");
        if (arg(ctx, 1) != 0u) rt.memory().store32(arg(ctx, 1), 0u);
        if (arg(ctx, 2) != 0u) rt.memory().store32(arg(ctx, 2), 0u);
        kernel().finish(ctx, 0u);
    });
    for (const char *name : {"sceSslInit", "sceSslEnd"}) hle.add("sceSsl", name, answering(name, 0u));

    // sceUtility: the network modules load; the browser dialog opens and
    // closes at once, having shown nothing.
    for (const char *name : {"sceUtilityLoadNetModule", "sceUtilityUnloadNetModule"})
        hle.add("sceUtility", name, answering(name, 0u));
    // The PSN sign-in dialog: cancelled with no network, signed in online.
    hle.add("sceUtility", "sceUtilityNpSigninInitStart", [](Runtime &, AllegrexContext &ctx) {
        first_call("sceUtilityNpSigninInitStart");
        if (net().np_signin.active()) {
            kernel().finish(ctx, kErrorUtilityInvalidStatus);
            return;
        }
        net().np_signin_params = arg(ctx, 0);
        net().np_signin.start();
        kernel().finish(ctx, 0u);
    });
    const auto np_signin_poll = [](psprecomp::GuestMemory &memory) {
        const std::uint32_t reported = net().np_signin.poll();
        static std::uint32_t last = 0xFFFFFFFFu;
        if (reported != last) {
            last = reported;
            std::cerr << "[net] PSN sign-in dialog status " << reported << "\n";
        }
        const bool pretend = net_online();
        // The dialog's result, and after the common header the sign-in
        // status, which is what a game reads (traced in Rock Band Unplugged's
        // store: 1 goes on as signed in; 2 and 3 are its two failures).
        if (reported == dialog_status::kQuit && net().np_signin_params != 0u) {
            memory.store32(net().np_signin_params + dialog_common::kResultOffset, pretend ? 0u : 1u);
            std::uint32_t status = pretend ? 1u : 2u;
            // <prefix>_NP_SIGNIN_STATUS: the status reported, to see how a game handles each one.
            if (const char *forced = portablekit::env("NP_SIGNIN_STATUS"))
                status = static_cast<std::uint32_t>(std::strtoul(forced, nullptr, 0));
            memory.store32(net().np_signin_params + kNpSigninStatusOffset, status);
        }
        return reported;
    };
    hle.add("sceUtility", "sceUtilityNpSigninUpdate", [np_signin_poll](Runtime &rt, AllegrexContext &ctx) {
        (void)np_signin_poll(rt.memory());
        kernel().finish(ctx, 0u);
    });
    hle.add("sceUtility", "sceUtilityNpSigninGetStatus", [np_signin_poll](Runtime &rt, AllegrexContext &ctx) {
        kernel().finish(ctx, np_signin_poll(rt.memory()));
    });
    hle.add("sceUtility", "sceUtilityNpSigninShutdownStart", [](Runtime &, AllegrexContext &ctx) {
        (void)net().np_signin.shutdown();
        kernel().finish(ctx, 0u);
    });
    hle.add("sceUtility", "sceUtilityHtmlViewerInitStart", [](Runtime &rt, AllegrexContext &ctx) {
        first_call("sceUtilityHtmlViewerInitStart");
        if (net().html_viewer.active()) {
            kernel().finish(ctx, kErrorUtilityInvalidStatus);
            return;
        }
        if (arg(ctx, 0) != 0u) rt.memory().store32(arg(ctx, 0) + dialog_common::kResultOffset, 0u);
        net().html_viewer.start();
        kernel().finish(ctx, 0u);
    });
    hle.add("sceUtility", "sceUtilityHtmlViewerUpdate", [](Runtime &, AllegrexContext &ctx) {
        (void)net().html_viewer.poll();
        kernel().finish(ctx, 0u);
    });
    hle.add("sceUtility", "sceUtilityHtmlViewerGetStatus", [](Runtime &, AllegrexContext &ctx) {
        kernel().finish(ctx, net().html_viewer.poll());
    });
    hle.add("sceUtility", "sceUtilityHtmlViewerShutdownStart", [](Runtime &, AllegrexContext &ctx) {
        (void)net().html_viewer.shutdown();
        kernel().finish(ctx, 0u);
    });
}

} // namespace portablekit
