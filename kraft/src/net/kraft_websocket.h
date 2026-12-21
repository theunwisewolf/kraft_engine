#pragma once

#include <core/kraft_core.h>

namespace kraft {
struct ArenaAllocator;

namespace net {

struct Connection;
struct HttpHeader;

enum WebSocketOpcode : u8 {
    WEB_SOCKET_OPCODE_CONTINUATION = 0x0,
    WEB_SOCKET_OPCODE_TEXT = 0x1,
    WEB_SOCKET_OPCODE_BINARY = 0x2,
    WEB_SOCKET_OPCODE_CLOSE = 0x8,
    WEB_SOCKET_OPCODE_PING = 0x9,
    WEB_SOCKET_OPCODE_PONG = 0xA,
};

// The status a close frame without one is reported with
#define KRAFT_WEB_SOCKET_CLOSE_NO_STATUS 1005

// the largest message a socket takes when its max_message is 0
#define KRAFT_WEB_SOCKET_MAX_MESSAGE KRAFT_SIZE_MB(64)

struct WebSocketAddress {
    bool tls;

    // an IPv6 address without its brackets
    String8 host;
    u16 port;

    // what the Host header says: the host, and the port unless it is the scheme's own
    String8 authority;

    // the path and query, "/" at least
    String8 target;
};

// Parses a ws://, wss://, http:// or https:// address
// Returns false when the host or the port is bad
KRAFT_API bool WebSocketParseAddress(ArenaAllocator* arena, String8 url, WebSocketAddress* out_address);

struct WebSocketHandshake {
    String8 request;
    i32 status;
    String8 status_text;
    HttpHeader* headers;
    u32 header_count;
    String8 body;
    u64 send_micros;

    // from the request sent to the answer's headers read
    u64 wait_micros;
};

struct WebSocket {
    Connection* connection;

    // a message that grows past it fails the connection; 64MB if not specified (0)
    u64 max_message;

    // For the raw receive buffer off the socket
    // The bytes before incoming_start are already read
    ArenaAllocator* incoming_arena;
    u8* incoming;
    u64 incoming_count;
    u64 incoming_capacity;
    u64 incoming_start;

    // For the incoming messages that are split and not yet reframed
    ArenaAllocator* message_arena;
    u8* message;
    u64 message_count;
    u64 message_capacity;

    WebSocketOpcode message_opcode;
    bool in_message;
};

struct WebSocketMessage {
    // text, binary, close, ping or pong, never a continuation
    WebSocketOpcode opcode;

    // a fragmented message put back together; a close frame's whole body
    String8 data;

    // a close frame's, KRAFT_WEB_SOCKET_CLOSE_NO_STATUS when it has none
    u16 close_status;

    String8 close_reason;
};

// Opens a new websocket connection
// `out_handshake->status` holds the answer from the server
KRAFT_API bool WebSocketOpen(Connection* connection, WebSocketAddress* address, HttpHeader* headers, u32 header_count, WebSocket* out_socket, WebSocketHandshake* out_handshake);

// Waits up to `micros` for a whole message or a control frame
// Returns 1 with `out_message` set, valid until the next call; 0 when none came in time; -1 when the connection
// failed or the server closed it without a close frame, with the connection's error set
KRAFT_API i32 WebSocketReceive(WebSocket* socket, u64 micros, WebSocketMessage* out_message);

// Sends `data` as one frame, masked as a client's must be
KRAFT_API bool WebSocketSend(WebSocket* socket, WebSocketOpcode opcode, String8 data);

// Sends a close frame with `status` and `reason`, or with no body when `status` is KRAFT_WEB_SOCKET_CLOSE_NO_STATUS
KRAFT_API bool WebSocketSendClose(WebSocket* socket, u16 status, String8 reason);

// Frees whatever resources a socket holds
// The connection stays open for the caller to close
KRAFT_API void WebSocketFree(WebSocket* socket);

} // namespace net

} // namespace kraft
