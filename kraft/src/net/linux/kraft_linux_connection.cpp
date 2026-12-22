#include <net/kraft_connection.h>
#include <platform/kraft_platform.h>
#include <platform/kraft_threading.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include <core/kraft_core_includes.h>

namespace kraft::net {

struct ConnectionPlatform {
    // -1 when there is none
    int socket;
    // the address ConnectionOpen reached
    sockaddr_storage peer;
    ConnectionBuffer plaintext;
};

// A socket error in words, with its errno after them
static String8 LinuxSocketErrorText(ArenaAllocator* arena, int code) {
    const char* known = nullptr;
    switch (code) {
    case ECONNREFUSED:  known = "connection refused: nothing is listening on that port"; break;
    case ETIMEDOUT:     known = "timed out"; break;
    case ECONNRESET:    known = "the connection was reset by the peer"; break;
    case ECONNABORTED:  known = "the connection was aborted"; break;
    case EPIPE:         known = "the connection was closed by the peer"; break;
    case EHOSTUNREACH:  known = "no route to that host"; break;
    case ENETUNREACH:   known = "the network is unreachable"; break;
    case ENETDOWN:      known = "the network is down"; break;
    case ENETRESET:     known = "the connection was reset when the network dropped"; break;
    case EADDRNOTAVAIL: known = "that address is not available on this machine"; break;
    case EADDRINUSE:    known = "that address is already in use"; break;
    case ENOTCONN:      known = "the socket is not connected"; break;
    case ESHUTDOWN:     known = "the socket has already been shut down"; break;
    case EACCES:        known = "permission denied"; break;
    case EINTR:         known = "interrupted"; break;
    case EINVAL:        known = "invalid argument"; break;
    case EMFILE:        known = "no socket handles left"; break;
    case ENOBUFS:       known = "no buffer space left"; break;
    case EWOULDBLOCK:   known = "the operation would block"; break;
    case EMSGSIZE:      known = "the message was too large for the buffer"; break;
    case ENOTSOCK:      known = "the handle is not a socket"; break;
    case ECANCELED:     known = "cancelled"; break;
    default:            break;
    }

    if (known) {
        return StringFormat(arena, "%s (errno %d)", known, code);
    }

    char text[128];
    if (strerror_r(code, text, sizeof(text)) != 0) {
        return StringFormat(arena, "errno %d", code);
    }

    return StringFormat(arena, "%s (errno %d)", text, code);
}

// Why getaddrinfo could not look a host name up
static const char* LinuxResolveErrorText(int code) {
    switch (code) {
    case EAI_NONAME: return "no such host";
    case EAI_AGAIN:  return "the name server is temporarily unavailable, try again";
    case EAI_FAIL:   return "the name server reported a non-recoverable error";
    default:         return gai_strerror(code);
    }
}

static void LinuxFailTimedOut(Connection* connection) {
    ConnectionFail(
        connection,
        "timed out after %u s while %s (%llu bytes received)",
        connection->timeout_ms / 1000,
        connection->phase ? connection->phase : "waiting",
        (unsigned long long)connection->bytes_received
    );
}

// Waits until the socket can do `events`, in short steps so a cancel is noticed, giving up at the deadline
// Returns false, with the connection's error set, when cancelled, past the deadline, or when the wait fails
static bool LinuxSocketWaitFor(Connection* connection, short events) {
    int socket = connection->platform->socket;
    for (;;) {
        if (ConnectionCancelled(connection)) {
            ConnectionFail(connection, "cancelled");
            return false;
        }

        f64 now = Platform::GetAbsoluteTime();
        if (now >= connection->deadline) {
            LinuxFailTimedOut(connection);
            return false;
        }

        f64 remaining = connection->deadline - now;
        int wait_ms = remaining > 0.2 ? 200 : (int)(remaining * 1000.0) + 1;
        struct pollfd poll_entry = {socket, events, 0};
        int ready = poll(&poll_entry, 1, wait_ms);
        if (ready < 0 && errno != EINTR) {
            ConnectionFail(connection, "waiting on the socket failed: %S", LinuxSocketErrorText(connection->arena, errno));
            return false;
        }

        // An error or a hang-up shows in the send or receive that follows
        if (ready > 0) {
            return true;
        }
    }
}

// Sends all of `data`, at most 1 MB at a time, waiting whenever the socket is full
// Returns false, with the connection's error set, when a send fails or the wait gives up
static bool LinuxSocketSendAll(Connection* connection, const u8* data, u64 count) {
    while (count > 0) {
        if (!LinuxSocketWaitFor(connection, POLLOUT)) {
            return false;
        }

        ssize_t sent = send(connection->platform->socket, data, (size_t)(count > (1 << 20) ? (1 << 20) : count), MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EWOULDBLOCK || errno == EINTR) {
                continue;
            }

            ConnectionFail(connection, "send failed: %S", LinuxSocketErrorText(connection->arena, errno));
            return false;
        }

        data += sent;
        count -= (u64)sent;
    }

    return true;
}

// Waits for data and appends what has arrived to `buffer`
// Returns the bytes received, 0 when the peer has closed the connection, or -1 with the connection's error set
static i64 LinuxSocketReceiveSome(Connection* connection, ConnectionBuffer* buffer) {
    for (;;) {
        if (!LinuxSocketWaitFor(connection, POLLIN)) {
            return -1;
        }

        ConnectionBufferReserve(buffer, 65536);
        ssize_t received = recv(connection->platform->socket, buffer->data + buffer->count, (size_t)(buffer->capacity - buffer->count), 0);
        if (received < 0) {
            if (errno == EWOULDBLOCK || errno == EINTR) {
                continue;
            }

            ConnectionFail(connection, "receive failed: %S", LinuxSocketErrorText(connection->arena, errno));
            return -1;
        }

        buffer->count += (u64)received;
        connection->bytes_received += (u64)received;

        return received;
    }
}

// Gives the connection its platform part the first time it is used, with no socket yet
static void LinuxConnectionPrepare(Connection* connection) {
    if (!connection->platform) {
        connection->platform = ArenaPush(connection->arena, ConnectionPlatform);
        connection->platform->socket = -1;
        connection->platform->plaintext.arena = connection->arena;
    }
}

// Makes the socket non-blocking, and closed in any child process the program starts
// There is no socket option against SIGPIPE, which would end the program when the peer has gone, so each send asks
// for MSG_NOSIGNAL instead
static void LinuxSocketSetUp(int socket) {
    fcntl(socket, F_SETFL, fcntl(socket, F_GETFL, 0) | O_NONBLOCK);
    fcntl(socket, F_SETFD, FD_CLOEXEC);
}

// Copies `host` into `out_text` with a zero after it, without the brackets of an IPv6 address like [::1]
// A host longer than `capacity` allows is cut short
static void LinuxHostText(String8 host, char* out_text, u64 capacity) {
    u64 host_length = host.count < capacity - 1 ? host.count : capacity - 1;
    MemCpy(out_text, host.ptr, host_length);
    out_text[host_length] = 0;
    if (host_length > 2 && out_text[0] == '[' && out_text[host_length - 1] == ']') {
        MemMove(out_text, out_text + 1, host_length - 2);
        out_text[host_length - 2] = 0;
    }
}

#define KRAFT_LINUX_CONNECT_MAX_SOCKETS 64

bool ConnectionOpen(Connection* connection, String8 host, u16 port, u64* out_dns_micros) {
    LinuxConnectionPrepare(connection);

    char host_text[512];
    LinuxHostText(host, host_text, sizeof(host_text));
    char port_text[8];
    kraft_snprintf(port_text, sizeof(port_text), "%u", (u32)port);

    addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* results = nullptr;
    f64 resolve_start = Platform::GetAbsoluteTime();
    int resolve_status = getaddrinfo(host_text, port_text, &hints, &results);
    *out_dns_micros = (u64)((Platform::GetAbsoluteTime() - resolve_start) * 1000000.0);
    if (resolve_status != 0 || !results) {
        ConnectionFail(connection, "could not resolve %s: %s (gai %d)", host_text, LinuxResolveErrorText(resolve_status), resolve_status);
        return false;
    }

    // IPv4 first, then IPv6 200 ms later or as soon as every IPv4 attempt has failed; the first to connect is kept
    // localhost often has both, and a proxy (Docker, a VM) may accept on one family without forwarding anywhere
    int pending[KRAFT_LINUX_CONNECT_MAX_SOCKETS];
    addrinfo* pending_address[KRAFT_LINUX_CONNECT_MAX_SOCKETS];
    u32 pending_count = 0;
    bool has_ipv4 = false;
    for (addrinfo* candidate = results; candidate; candidate = candidate->ai_next) {
        has_ipv4 = has_ipv4 || candidate->ai_family == AF_INET;
    }

    bool ipv6_started = !has_ipv4;
    f64 ipv6_start = Platform::GetAbsoluteTime() + 0.2;
    int last_connect_error = 0;
    auto start_family = [&](int family) {
        for (addrinfo* candidate = results; candidate && pending_count < KRAFT_LINUX_CONNECT_MAX_SOCKETS; candidate = candidate->ai_next) {
            if (candidate->ai_family != family) {
                continue;
            }

            int candidate_socket = ::socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
            if (candidate_socket < 0) {
                continue;
            }

            LinuxSocketSetUp(candidate_socket);
            if (connect(candidate_socket, candidate->ai_addr, candidate->ai_addrlen) != 0 && errno != EINPROGRESS) {
                last_connect_error = errno;
                close(candidate_socket);
                continue;
            }

            pending[pending_count] = candidate_socket;
            pending_address[pending_count] = candidate;
            pending_count++;
        }
    };

    start_family(AF_INET);
    if (ipv6_started) {
        start_family(AF_INET6);
    }

    int connected_socket = -1;
    while ((pending_count > 0 || !ipv6_started) && connected_socket < 0) {
        if (ConnectionCancelled(connection)) {
            ConnectionFail(connection, "cancelled");
            break;
        }

        f64 now = Platform::GetAbsoluteTime();
        if (!ipv6_started && (pending_count == 0 || now >= ipv6_start)) {
            ipv6_started = true;
            start_family(AF_INET6);
            if (pending_count == 0) {
                break;
            }
        }

        if (now >= connection->deadline) {
            ConnectionFail(connection, "timed out after %u s connecting to %s:%u", connection->timeout_ms / 1000, host_text, port);
            break;
        }

        f64 remaining_seconds = connection->deadline - now;
        if (!ipv6_started && ipv6_start - now < remaining_seconds) {
            remaining_seconds = ipv6_start - now;
        }

        int wait_ms = remaining_seconds > 0.2 ? 200 : (int)(remaining_seconds * 1000.0) + 1;
        struct pollfd poll_entries[KRAFT_LINUX_CONNECT_MAX_SOCKETS];
        for (u32 index = 0; index < pending_count; index++) {
            poll_entries[index] = {pending[index], POLLOUT, 0};
        }

        int ready = poll(poll_entries, pending_count, wait_ms);
        if (ready < 0 && errno != EINTR) {
            ConnectionFail(connection, "waiting on the socket failed: %S", LinuxSocketErrorText(connection->arena, errno));
            break;
        }

        for (u32 index = 0; index < pending_count && ready > 0;) {
            if (poll_entries[index].revents == 0) {
                index++;
                continue;
            }

            int candidate_socket = pending[index];
            int socket_error = 0;
            socklen_t error_length = sizeof(socket_error);
            getsockopt(candidate_socket, SOL_SOCKET, SO_ERROR, &socket_error, &error_length);
            if (socket_error == 0 && (poll_entries[index].revents & POLLOUT) && connected_socket < 0) {
                connected_socket = candidate_socket;
                MemCpy(&connection->platform->peer, pending_address[index]->ai_addr, pending_address[index]->ai_addrlen);
            } else {
                if (socket_error != 0) {
                    last_connect_error = socket_error;
                }

                close(candidate_socket);
            }

            pending_count--;
            pending[index] = pending[pending_count];
            pending_address[index] = pending_address[pending_count];
            poll_entries[index] = poll_entries[pending_count];
        }
    }

    for (u32 index = 0; index < pending_count; index++) {
        close(pending[index]);
    }

    freeaddrinfo(results);

    if (connected_socket < 0) {
        if (connection->error.count == 0 && last_connect_error != 0) {
            ConnectionFail(connection, "could not connect to %s:%u: %S", host_text, port, LinuxSocketErrorText(connection->arena, last_connect_error));
        } else if (connection->error.count == 0) {
            ConnectionFail(connection, "could not connect to %s:%u", host_text, port);
        }
        return false;
    }

    int no_delay = 1;
    setsockopt(connected_socket, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof(no_delay));
    connection->platform->socket = connected_socket;

    return true;
}

//
// TLS is not built for Linux yet: the system has no TLS library of its own, and none is vendored
// A connection that asks for it fails and says so
//

bool ConnectionStartTls(Connection* connection, String8 host, String8 alpn, bool skip_verify) {
    ConnectionFail(connection, "TLS is not built for Linux yet");

    return false;
}

bool ConnectionSend(Connection* connection, const u8* data, u64 count) {
    return LinuxSocketSendAll(connection, data, count);
}

i64 ConnectionReceive(Connection* connection, const u8** out_data) {
    ConnectionPlatform* platform = connection->platform;
    platform->plaintext.count = 0;
    i64 received = LinuxSocketReceiveSome(connection, &platform->plaintext);
    *out_data = platform->plaintext.data;

    return received;
}

i32 ConnectionReadableWithin(Connection* connection, u64 micros) {
    ConnectionPlatform* platform = connection->platform;
    struct pollfd poll_entry = {platform->socket, POLLIN, 0};
    int ready = poll(&poll_entry, 1, (int)((micros + 999) / 1000));
    if (ready < 0 && errno != EINTR) {
        ConnectionFail(connection, "waiting on the socket failed: %S", LinuxSocketErrorText(connection->arena, errno));
        return -1;
    }

    return ready > 0 ? 1 : 0;
}

bool ConnectionIsOpen(Connection* connection) {
    return connection->platform && connection->platform->socket >= 0;
}

void ConnectionClose(Connection* connection) {
    ConnectionPlatform* platform = connection->platform;
    if (!platform) {
        return;
    }

    if (platform->socket >= 0) {
        close(platform->socket);
    }

    platform->socket = -1;
}

//
// Listener
//

#define KRAFT_LISTENER_MAX_SOCKETS 8

struct Listener {
    ArenaAllocator* arena;
    int sockets[KRAFT_LISTENER_MAX_SOCKETS];
    u32 socket_count;
    u16 port;
};

// Binds a listening socket to `address` at `port`, 0 for any free one
// Returns the socket, or -1 with the errno in `out_error`
static int LinuxListenOn(addrinfo* address, u16 port, int* out_error) {
    sockaddr_storage bound_address = {};
    MemCpy(&bound_address, address->ai_addr, address->ai_addrlen);
    if (address->ai_family == AF_INET) {
        ((sockaddr_in*)&bound_address)->sin_port = htons(port);
    } else {
        ((sockaddr_in6*)&bound_address)->sin6_port = htons(port);
    }

    int listening = ::socket(address->ai_family, SOCK_STREAM, IPPROTO_TCP);
    if (listening < 0) {
        *out_error = errno;
        return -1;
    }

    // SO_REUSEADDR never takes a port from a program that is listening on it; it lets a port be bound while closed
    // connections still linger on it
    // Those connections keep the setting the listener had, so it has to be on from the start, or a program started
    // again is refused its own port for a minute
    int on = 1;
    setsockopt(listening, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    // An IPv6 socket takes only IPv6, as IPv4 gets a socket of its own
    if (address->ai_family == AF_INET6) {
        setsockopt(listening, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on));
    }

    if (bind(listening, (sockaddr*)&bound_address, address->ai_addrlen) == 0 && listen(listening, SOMAXCONN) == 0) {
        LinuxSocketSetUp(listening);
        return listening;
    }

    *out_error = errno;
    close(listening);

    return -1;
}

Listener* ListenerStart(String8 host, u16 port, ListenerStartStatus* out_status) {
    ListenerStartStatus ignored_status;
    if (!out_status) {
        out_status = &ignored_status;
    }

    *out_status = LISTENER_START_STATUS_FAILED;

    char host_text[512];
    LinuxHostText(host, host_text, sizeof(host_text));
    addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* results = nullptr;
    if (getaddrinfo(host.count > 0 ? host_text : nullptr, "0", &hints, &results) != 0 || !results) {
        return nullptr;
    }

    ArenaAllocator* arena = ArenaAlloc();
    Listener* listener = ArenaPush(arena, Listener);
    listener->arena = arena;
    listener->port = port;

    // IPv4 first, so a free port is picked there and IPv6 takes the same one
    int families[] = {AF_INET, AF_INET6};
    int last_error = 0;
    for (u32 family_index = 0; family_index < KRAFT_C_ARRAY_SIZE(families); family_index++) {
        for (addrinfo* address = results; address && listener->socket_count < KRAFT_LISTENER_MAX_SOCKETS; address = address->ai_next) {
            if (address->ai_family != families[family_index]) {
                continue;
            }

            int listening = LinuxListenOn(address, listener->port, &last_error);
            if (listening < 0) {
                continue;
            }

            if (listener->port == 0) {
                sockaddr_storage bound_address = {};
                socklen_t size = sizeof(bound_address);
                getsockname(listening, (sockaddr*)&bound_address, &size);
                listener->port = ntohs(bound_address.ss_family == AF_INET ? ((sockaddr_in*)&bound_address)->sin_port : ((sockaddr_in6*)&bound_address)->sin6_port);
            }

            listener->sockets[listener->socket_count++] = listening;
        }
    }

    freeaddrinfo(results);

    if (listener->socket_count == 0) {
        *out_status = last_error == EADDRINUSE || last_error == EACCES ? LISTENER_START_STATUS_PORT_TAKEN : LISTENER_START_STATUS_FAILED;
        DestroyArena(arena);
        return nullptr;
    }

    *out_status = LISTENER_START_STATUS_OK;

    return listener;
}

u16 ListenerPort(Listener* listener) {
    return listener->port;
}

i32 ListenerAccept(Listener* listener, u64 timeout_ms, Connection* out_connection) {
    struct pollfd poll_entries[KRAFT_LISTENER_MAX_SOCKETS];
    for (u32 index = 0; index < listener->socket_count; index++) {
        poll_entries[index] = {listener->sockets[index], POLLIN, 0};
    }

    int ready = poll(poll_entries, listener->socket_count, (int)timeout_ms);
    if (ready < 0) {
        return errno == EINTR ? 0 : -1;
    }

    for (u32 index = 0; index < listener->socket_count && ready > 0; index++) {
        if (!(poll_entries[index].revents & POLLIN)) {
            continue;
        }

        // Fails when the peer gave up between poll and accept; the other sockets are still tried
        int accepted = accept(listener->sockets[index], nullptr, nullptr);
        if (accepted < 0) {
            continue;
        }

        LinuxSocketSetUp(accepted);
        LinuxConnectionPrepare(out_connection);
        out_connection->platform->socket = accepted;

        return 1;
    }

    return 0;
}

void ListenerStop(Listener* listener) {
    if (!listener) {
        return;
    }

    for (u32 index = 0; index < listener->socket_count; index++) {
        close(listener->sockets[index]);
    }

    DestroyArena(listener->arena);
}

} // namespace kraft::net