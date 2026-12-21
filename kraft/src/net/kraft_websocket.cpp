#include <net/kraft_websocket.h>
#include <net/kraft_connection.h>
#include <net/kraft_http.h>
#include <platform/kraft_platform.h>

#include <core/kraft_core_includes.h>

namespace kraft::net {

#define KRAFT_WEB_SOCKET_MAX_HEAD KRAFT_SIZE_KB(64)
#define KRAFT_WEB_SOCKET_MAX_REFUSAL KRAFT_SIZE_MB(1)

static u64 WebSocketMaxMessage(WebSocket* socket) {
    return socket->max_message ? socket->max_message : KRAFT_WEB_SOCKET_MAX_MESSAGE;
}

// Sizes a buffer that has an arena of its own, made the first time it is needed, to size bytes; it never moves
static bool WebSocketResize(ArenaAllocator** arena, u8** data, u64* capacity, u64 size, u64 most) {
    if (!*arena) {
        *arena = CreateArena({.ChunkSize = most, .Alignment = KRAFT_SIZE_KB(64)});
    }

    u8* start = (u8*)ArenaArrayResize(*arena, size);
    if (!start) {
        return false;
    }

    *data = start;
    *capacity = size;
    return true;
}

// What arrives is at most a frame, a message's worth, and what came with it
static bool WebSocketIncomingResize(WebSocket* socket, u64 size) {
    return WebSocketResize(&socket->incoming_arena, &socket->incoming, &socket->incoming_capacity, size, WebSocketMaxMessage(socket) + KRAFT_SIZE_MB(4));
}

// Moves what is not read yet to the front first, which is at most the part of one frame that has arrived
static bool WebSocketTakeIn(WebSocket* socket, const u8* data, u64 count) {
    if (socket->incoming_start > 0) {
        u64 unread = socket->incoming_count - socket->incoming_start;
        MemMove(socket->incoming, socket->incoming + socket->incoming_start, unread);
        socket->incoming_count = unread;
        socket->incoming_start = 0;
    }

    if (!WebSocketIncomingResize(socket, socket->incoming_count + count)) {
        ConnectionFail(socket->connection, "more arrived at once than a message may be");
        return false;
    }

    MemCpy(socket->incoming + socket->incoming_count, data, count);
    socket->incoming_count += count;
    return true;
}

static f64 WebSocketReceiveDeadline(Connection* connection) {
    return Platform::GetAbsoluteTime() + (connection->timeout_ms ? connection->timeout_ms : 30000) / 1000.0;
}

bool WebSocketParseAddress(ArenaAllocator* arena, String8 url, WebSocketAddress* out_address) {
    *out_address = {};
    url = StringTrim(url);
    struct {
        const char* scheme;
        bool tls;
        u16 port;
    } schemes[] = {{"ws://", false, 80}, {"wss://", true, 443}, {"http://", false, 80}, {"https://", true, 443}};

    String8 rest = {};
    bool known = false;
    for (u32 index = 0; index < KRAFT_C_ARRAY_SIZE(schemes) && !known; index++) {
        String8 scheme = String8FromCString(schemes[index].scheme);
        if (StringStartsWithIgnoringCase(url, scheme)) {
            rest = String8FromPtrAndLength(url.ptr + scheme.count, url.count - scheme.count);
            out_address->tls = schemes[index].tls;
            out_address->port = schemes[index].port;
            known = true;
        }
    }

    if (!known) {
        return false;
    }

    u64 fragment = StringIndexOf(rest, S("#"));
    if (fragment < rest.count) {
        rest.count = fragment;
    }

    u64 authority_end = 0;
    while (authority_end < rest.count && rest.ptr[authority_end] != '/' && rest.ptr[authority_end] != '?') {
        authority_end++;
    }

    String8 authority = String8FromPtrAndLength(rest.ptr, authority_end);
    String8 target = String8FromPtrAndLength(rest.ptr + authority_end, rest.count - authority_end);
    for (u64 index = authority.count; index > 0; index--) {
        if (authority.ptr[index - 1] == '@') {
            authority = String8FromPtrAndLength(authority.ptr + index, authority.count - index);
            break;
        }
    }

    String8 host = authority;
    String8 port_text = {};
    if (host.count > 0 && host.ptr[0] == '[') {
        u64 close = StringIndexOf(host, S("]"));
        if (close >= host.count) {
            return false;
        }

        String8 after = String8FromPtrAndLength(host.ptr + close + 1, host.count - close - 1);
        host = String8FromPtrAndLength(host.ptr + 1, close - 1);
        if (after.count > 0) {
            if (after.ptr[0] != ':') {
                return false;
            }

            port_text = String8FromPtrAndLength(after.ptr + 1, after.count - 1);
        }
    } else {
        String8 before = {};
        String8 after = {};
        if (StringCut(host, S(":"), &before, &after)) {
            host = before;
            port_text = after;
        }
    }

    if (host.count == 0) {
        return false;
    }

    if (port_text.count > 0) {
        u32 port = 0;
        if (!StringParseU32(port_text, &port) || port == 0 || port > 65535) {
            return false;
        }

        out_address->port = (u16)port;
    }

    out_address->host = StringCopy(arena, host);
    out_address->authority = StringCopy(arena, authority);
    if (target.count == 0) {
        out_address->target = S("/");
    } else if (target.ptr[0] == '?') {
        out_address->target = StringFormat(arena, "/%S", target);
    } else {
        out_address->target = StringCopy(arena, target);
    }

    return true;
}

static bool WebSocketHeaderIsOwn(String8 key) {
    const char* own[] = {"host", "upgrade", "connection", "sec-websocket-key", "sec-websocket-version", "content-length", "transfer-encoding"};
    for (u32 index = 0; index < KRAFT_C_ARRAY_SIZE(own); index++) {
        if (StringEqualIgnoringCase(key, String8FromCString(own[index]))) {
            return true;
        }
    }

    return false;
}

static String8 WebSocketFindHeader(WebSocketHandshake* handshake, const char* name) {
    for (u32 index = 0; index < handshake->header_count; index++) {
        if (StringEqualIgnoringCase(handshake->headers[index].key, String8FromCString(name))) {
            return handshake->headers[index].value;
        }
    }

    return String8{};
}

// Reads a chunked body, in `arena`
// Returns true once it has all of it, its last chunk included
static bool WebSocketDechunk(ArenaAllocator* arena, String8 data, String8* out_body) {
    u8* body = ArenaPushArrayNoZero(arena, u8, data.count + 1);
    u64 body_count = 0;
    u64 at = 0;
    for (;;) {
        u64 line_end = StringIndexOf(data, S("\r\n"), at);
        if (line_end >= data.count) {
            break;
        }

        u64 size = 0;
        u64 digit = at;
        while (digit < line_end && CharIsHexDigit(data.ptr[digit])) {
            size = size * 16 + (u64)CharHexValue(data.ptr[digit]);
            digit++;
        }
        at = line_end + 2;

        if (size == 0) {
            *out_body = String8FromPtrAndLength(body, body_count);
            return true;
        }

        if (at + size + 2 > data.count) {
            break;
        }

        MemCpy(body + body_count, data.ptr + at, size);
        body_count += size;
        at += size + 2;
    }

    *out_body = String8FromPtrAndLength(body, body_count);
    return false;
}

// Reads what a server that turned the handshake down sent after its headers, as far as it will
static void WebSocketReadRefusal(WebSocket* socket, WebSocketHandshake* handshake) {
    Connection* connection = socket->connection;
    String8 length_text = WebSocketFindHeader(handshake, "content-length");
    bool chunked = StringContainsIgnoringCase(WebSocketFindHeader(handshake, "transfer-encoding"), S("chunked"));
    u64 wanted = KRAFT_WEB_SOCKET_MAX_REFUSAL;
    if (length_text.count > 0) {
        u64 length = 0;
        if (StringParseU64(StringTrim(length_text), &length)) {
            wanted = math::Min(length, (u64)KRAFT_WEB_SOCKET_MAX_REFUSAL);
        }
    } else if (handshake->status < 200 || handshake->status == 204 || handshake->status == 304) {
        wanted = 0;
    }

    connection->phase = "reading the server's answer";
    for (;;) {
        String8 unread = String8FromPtrAndLength(socket->incoming + socket->incoming_start, socket->incoming_count - socket->incoming_start);
        if (chunked) {
            String8 body = {};
            if (WebSocketDechunk(connection->arena, unread, &body) || unread.count >= KRAFT_WEB_SOCKET_MAX_REFUSAL) {
                handshake->body = body;
                break;
            }
        } else if (unread.count >= wanted) {
            handshake->body = StringCopy(connection->arena, String8FromPtrAndLength(unread.ptr, wanted));
            break;
        }

        const u8* data = nullptr;
        i64 received = ConnectionReceive(connection, &data);
        if (received <= 0) {
            if (chunked) {
                WebSocketDechunk(connection->arena, unread, &handshake->body);
            } else {
                handshake->body = StringCopy(connection->arena, unread);
            }
            break;
        }

        if (!WebSocketTakeIn(socket, data, (u64)received)) {
            break;
        }
    }

    // What the answer said matters more than how its body ended
    connection->error = String8{};
}

bool WebSocketOpen(Connection* connection, WebSocketAddress* address, HttpHeader* headers, u32 header_count, WebSocket* out_socket, WebSocketHandshake* out_handshake) {
    *out_socket = {};
    *out_handshake = {};
    out_socket->connection = connection;
    ArenaAllocator* arena = connection->arena;

    u8 key_bytes[16] = {};
    Platform::RandomBytes(key_bytes, sizeof(key_bytes));
    String8 key = Base64Encode(arena, String8FromPtrAndLength(key_bytes, sizeof(key_bytes)));

    TempArena scratch = ScratchBegin(&arena, 1);
    String8 request = StringFormat(
        scratch.arena, "GET %S HTTP/1.1\r\nHost: %S\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %S\r\nSec-WebSocket-Version: 13\r\n", address->target, address->authority, key
    );
    for (u32 index = 0; index < header_count; index++) {
        if (headers[index].key.count == 0 || WebSocketHeaderIsOwn(headers[index].key)) {
            continue;
        }

        request = StringFormat(scratch.arena, "%S%S: %S\r\n", request, headers[index].key, headers[index].value);
    }
    out_handshake->request = StringFormat(arena, "%S\r\n", request);
    ScratchEnd(scratch);

    f64 start = Platform::GetAbsoluteTime();
    connection->phase = "sending the handshake";
    if (!ConnectionSend(connection, out_handshake->request.ptr, out_handshake->request.count)) {
        return false;
    }

    f64 sent = Platform::GetAbsoluteTime();
    out_handshake->send_micros = sent > start ? (u64)((sent - start) * 1000000.0) : 0;

    connection->phase = "waiting for the server to answer the handshake";
    u64 head_end = 0;
    for (;;) {
        String8 received_so_far = String8FromPtrAndLength(out_socket->incoming, out_socket->incoming_count);
        head_end = StringIndexOf(received_so_far, S("\r\n\r\n"));
        if (head_end < received_so_far.count) {
            break;
        }

        if (out_socket->incoming_count > KRAFT_WEB_SOCKET_MAX_HEAD) {
            ConnectionFail(connection, "the server's answer to the handshake has more than %u KB of headers", KRAFT_WEB_SOCKET_MAX_HEAD / 1024);
            return false;
        }

        const u8* data = nullptr;
        i64 received = ConnectionReceive(connection, &data);
        if (received < 0) {
            return false;
        }

        if (received == 0) {
            ConnectionFail(
                connection,
                out_socket->incoming_count == 0 ? "the server closed the connection without answering the handshake" : "the server closed the connection partway through its answer to the handshake"
            );
            return false;
        }

        if (!WebSocketTakeIn(out_socket, data, (u64)received)) {
            return false;
        }
    }

    f64 answered = Platform::GetAbsoluteTime();
    out_handshake->wait_micros = answered > sent ? (u64)((answered - sent) * 1000000.0) : 0;

    String8 head = String8FromPtrAndLength(out_socket->incoming, head_end);
    out_socket->incoming_start = head_end + 4;

    String8 status_line = {};
    String8 header_lines = {};
    if (!StringCut(head, S("\r\n"), &status_line, &header_lines)) {
        status_line = head;
    }

    String8 version = {};
    String8 after_version = {};
    String8 status_text = {};
    String8 code_text = {};
    u32 status = 0;
    StringCut(status_line, S(" "), &version, &after_version);
    if (!StringCut(after_version, S(" "), &code_text, &status_text)) {
        code_text = after_version;
    }

    if (!StringStartsWith(version, S("HTTP/")) || !StringParseU32(code_text, &status)) {
        ConnectionFail(connection, "the server did not answer the handshake in HTTP");
        return false;
    }

    out_handshake->status = (i32)status;
    out_handshake->status_text = StringCopy(arena, StringTrim(status_text));

    u32 line_count = 0;
    for (u64 index = 0; index + 1 < header_lines.count; index++) {
        line_count += header_lines.ptr[index] == '\r' && header_lines.ptr[index + 1] == '\n';
    }

    out_handshake->headers = ArenaPushArray(arena, HttpHeader, line_count + 1);
    String8 lines = header_lines;
    while (lines.count > 0) {
        String8 line = {};
        String8 others = {};
        if (!StringCut(lines, S("\r\n"), &line, &others)) {
            line = lines;
            others = String8{};
        }

        lines = others;
        String8 name = {};
        String8 value = {};
        if (StringCut(line, S(":"), &name, &value) && out_handshake->header_count <= line_count) {
            out_handshake->headers[out_handshake->header_count++] = HttpHeader{StringCopy(arena, StringTrim(name)), StringCopy(arena, StringTrim(value))};
        }
    }

    if (status != 101) {
        WebSocketReadRefusal(out_socket, out_handshake);
        return false;
    }

    if (!StringEqualIgnoringCase(WebSocketFindHeader(out_handshake, "upgrade"), S("websocket"))) {
        ConnectionFail(connection, "the server answered 101 without Upgrade: websocket");
        return false;
    }

    u8 digest[20] = {};
    String8 accepted = StringFormat(arena, "%S258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    Sha1(accepted.ptr, accepted.count, digest);
    String8 expected = Base64Encode(arena, String8FromPtrAndLength(digest, sizeof(digest)));
    if (!StringEqual(WebSocketFindHeader(out_handshake, "sec-websocket-accept"), expected)) {
        ConnectionFail(connection, "the server's Sec-WebSocket-Accept does not answer the Sec-WebSocket-Key sent");
        return false;
    }

    return true;
}

// Reads the frame at the front of what has arrived
// Returns 1 for a whole message or a control frame, 0 when more must arrive first, -1 when the frame breaks the protocol
static i32 WebSocketReadFrame(WebSocket* socket, WebSocketMessage* out_message) {
    Connection* connection = socket->connection;
    u8* frame = socket->incoming + socket->incoming_start;
    u64 available = socket->incoming_count - socket->incoming_start;
    if (available < 2) {
        return 0;
    }

    bool final = (frame[0] & 0x80) != 0;
    u8 reserved = frame[0] & 0x70;
    u8 opcode = frame[0] & 0x0F;
    bool masked = (frame[1] & 0x80) != 0;
    u64 length = frame[1] & 0x7F;
    u64 header = 2;
    if (length == 126) {
        if (available < 4) {
            return 0;
        }

        length = ((u64)frame[2] << 8) | frame[3];
        header = 4;
    } else if (length == 127) {
        if (available < 10) {
            return 0;
        }

        length = 0;
        for (u32 index = 0; index < 8; index++) {
            length = (length << 8) | frame[2 + index];
        }
        header = 10;
    }

    u64 max_message = WebSocketMaxMessage(socket);
    if (length > max_message) {
        ConnectionFail(connection, "the server sent a frame of %llu bytes, more than the %llu MB a message may be", (unsigned long long)length, (unsigned long long)(max_message / KRAFT_SIZE_MB(1)));
        return -1;
    }

    u8 mask[4] = {};
    if (masked) {
        if (available < header + 4) {
            return 0;
        }

        MemCpy(mask, frame + header, 4);
        header += 4;
    }

    if (available < header + length) {
        if (socket->incoming_count + header + length - available > socket->incoming_capacity && !WebSocketIncomingResize(socket, socket->incoming_count + header + length - available)) {
            ConnectionFail(connection, "the server sent a frame of %llu bytes, more than there is room for", (unsigned long long)length);
            return -1;
        }
        return 0;
    }

    u8* payload = frame + header;
    if (masked) {
        for (u64 index = 0; index < length; index++) {
            payload[index] ^= mask[index & 3];
        }
    }
    socket->incoming_start += header + length;
    String8 data = String8FromPtrAndLength(payload, length);

    if (reserved != 0) {
        ConnectionFail(connection, "the server set a frame's reserved bits, for an extension that was not agreed");
        return -1;
    }

    if (opcode >= WEB_SOCKET_OPCODE_CLOSE) {
        if (opcode != WEB_SOCKET_OPCODE_CLOSE && opcode != WEB_SOCKET_OPCODE_PING && opcode != WEB_SOCKET_OPCODE_PONG) {
            ConnectionFail(connection, "the server sent a frame of unknown type %u", opcode);
            return -1;
        }

        if (!final || length > 125) {
            ConnectionFail(connection, "the server split a control frame or made one longer than 125 bytes");
            return -1;
        }

        out_message->opcode = (WebSocketOpcode)opcode;
        out_message->data = data;
        if (opcode == WEB_SOCKET_OPCODE_CLOSE) {
            out_message->close_status = KRAFT_WEB_SOCKET_CLOSE_NO_STATUS;
            if (length >= 2) {
                out_message->close_status = (u16)(((u16)payload[0] << 8) | payload[1]);
                out_message->close_reason = String8FromPtrAndLength(payload + 2, length - 2);
            }
        }

        return 1;
    }

    if (opcode == WEB_SOCKET_OPCODE_CONTINUATION) {
        if (!socket->in_message) {
            ConnectionFail(connection, "the server continued a message it had not started");
            return -1;
        }

        if (socket->message_count + length > max_message) {
            ConnectionFail(connection, "the server sent a message larger than %llu MB", (unsigned long long)(max_message / KRAFT_SIZE_MB(1)));
            return -1;
        }

        if (!WebSocketResize(&socket->message_arena, &socket->message, &socket->message_capacity, socket->message_count + length, max_message)) {
            ConnectionFail(connection, "the server sent a message larger than %llu MB", (unsigned long long)(max_message / KRAFT_SIZE_MB(1)));
            return -1;
        }
        MemCpy(socket->message + socket->message_count, payload, length);
        socket->message_count += length;
        if (!final) {
            return 0;
        }

        socket->in_message = false;
        out_message->opcode = socket->message_opcode;
        out_message->data = String8FromPtrAndLength(socket->message, socket->message_count);
        return 1;
    }

    if (opcode != WEB_SOCKET_OPCODE_TEXT && opcode != WEB_SOCKET_OPCODE_BINARY) {
        ConnectionFail(connection, "the server sent a frame of unknown type %u", opcode);
        return -1;
    }

    if (socket->in_message) {
        ConnectionFail(connection, "the server started a message before it had finished the one before");
        return -1;
    }

    if (final) {
        out_message->opcode = (WebSocketOpcode)opcode;
        out_message->data = data;
        return 1;
    }

    socket->in_message = true;
    socket->message_opcode = (WebSocketOpcode)opcode;
    socket->message_count = 0;
    if (!WebSocketResize(&socket->message_arena, &socket->message, &socket->message_capacity, length, max_message)) {
        ConnectionFail(connection, "the server sent a message larger than %llu MB", (unsigned long long)(max_message / KRAFT_SIZE_MB(1)));
        return -1;
    }

    MemCpy(socket->message, payload, length);
    socket->message_count = length;
    return 0;
}

i32 WebSocketReceive(WebSocket* socket, u64 micros, WebSocketMessage* out_message) {
    *out_message = {};
    Connection* connection = socket->connection;
    f64 give_up = Platform::GetAbsoluteTime() + micros / 1000000.0;
    for (;;) {
        i32 read = WebSocketReadFrame(socket, out_message);
        if (read != 0) {
            return read;
        }

        // The rest of a frame that is partly here is not waited for past the time asked
        f64 now = Platform::GetAbsoluteTime();
        u64 left = give_up > now ? (u64)((give_up - now) * 1000000.0) : 0;
        i32 readable = ConnectionReadableWithin(connection, left);
        if (readable <= 0) {
            return readable;
        }

        connection->phase = "receiving";
        connection->deadline = WebSocketReceiveDeadline(connection);
        const u8* data = nullptr;
        i64 received = ConnectionReceive(connection, &data);
        if (received < 0) {
            return -1;
        }

        if (received == 0) {
            ConnectionFail(connection, "the server closed the connection without a close frame");
            return -1;
        }

        if (!WebSocketTakeIn(socket, data, (u64)received)) {
            return -1;
        }
    }
}

bool WebSocketSend(WebSocket* socket, WebSocketOpcode opcode, String8 data) {
    Connection* connection = socket->connection;
    TempArena scratch = ScratchBegin(nullptr, 0);
    u64 length_bytes = data.count > 65535 ? 8 : (data.count > 125 ? 2 : 0);
    u8* frame = ArenaPushArrayNoZero(scratch.arena, u8, 2 + length_bytes + 4 + data.count);
    u64 at = 0;
    frame[at++] = (u8)(0x80 | opcode);
    if (length_bytes == 0) {
        frame[at++] = (u8)(0x80 | data.count);
    } else if (length_bytes == 2) {
        frame[at++] = 0x80 | 126;
        frame[at++] = (u8)(data.count >> 8);
        frame[at++] = (u8)(data.count & 0xFF);
    } else {
        frame[at++] = 0x80 | 127;
        for (i32 index = 7; index >= 0; index--) {
            frame[at++] = (u8)((data.count >> (index * 8)) & 0xFF);
        }
    }

    u8 mask[4] = {};
    Platform::RandomBytes(mask, sizeof(mask));
    MemCpy(frame + at, mask, sizeof(mask));
    at += sizeof(mask);
    for (u64 index = 0; index < data.count; index++) {
        frame[at + index] = data.ptr[index] ^ mask[index & 3];
    }

    connection->phase = "sending a message";
    connection->deadline = WebSocketReceiveDeadline(connection);
    bool sent = ConnectionSend(connection, frame, at + data.count);
    ScratchEnd(scratch);

    return sent;
}

bool WebSocketSendClose(WebSocket* socket, u16 status, String8 reason) {
    if (status == KRAFT_WEB_SOCKET_CLOSE_NO_STATUS) {
        return WebSocketSend(socket, WEB_SOCKET_OPCODE_CLOSE, String8{});
    }

    u8 body[125] = {};
    body[0] = (u8)(status >> 8);
    body[1] = (u8)(status & 0xFF);
    u64 reason_count = math::Min(reason.count, (u64)(sizeof(body) - 2));
    MemCpy(body + 2, reason.ptr, reason_count);

    return WebSocketSend(socket, WEB_SOCKET_OPCODE_CLOSE, String8FromPtrAndLength(body, 2 + reason_count));
}

void WebSocketFree(WebSocket* socket) {
    if (socket->incoming_arena) {
        DestroyArena(socket->incoming_arena);
    }

    if (socket->message_arena) {
        DestroyArena(socket->message_arena);
    }

    socket->incoming_arena = nullptr;
    socket->message_arena = nullptr;
    socket->incoming = nullptr;
    socket->message = nullptr;
    socket->incoming_count = 0;
    socket->incoming_capacity = 0;
    socket->incoming_start = 0;
    socket->message_count = 0;
    socket->message_capacity = 0;
    socket->in_message = false;
}

} // namespace kraft::net
